import { act, fireEvent, render, renderHook } from '@testing-library/react';
import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import { CoreBridge } from '../bridge';
import type { Point } from '../chart-data';
import { MetricWorkspace } from '../MetricWorkspace';
import type { TimeRange } from '../workspace-model';
import { useTimeline } from './useTimeline';

vi.mock('../Chart', () => ({
  Chart: ({ points }: { points: Point[] }) => <output>{points.length}@{points[0]?.seconds}</output>,
}));

const metrics = Array.from({ length: 17 }, (_, i) => `m${i}`);
const range = (to_ms: number) => ({ from_ms: 0, to_ms });
type Query = TimeRange & { query_id: string; metric_ids: string[]; record_id: string; max_points: number };

function mockCore(delay = 450) {
  const core = new CoreBridge();
  const queries: Query[] = [];
  const cancelled: string[] = [];
  let active = 0, peak = 0;
  const reply = vi.fn(({ query_id, metric_ids, from_ms, to_ms }: Query) => ({
    query_id, actual_range: { from_ms, to_ms }, gaps: [query_id], labels: [{ id: 'old' }],
    series: Object.fromEntries(metric_ids.map(id => [id, [[to_ms / 1000, 1]]])),
  }));
  vi.spyOn(core, 'command').mockImplementation(async (name, payload) => {
    if (name === 'cancel_query') {
      // Cancellation is cooperative. Let even cancelled commands settle late.
      cancelled.push(payload!.query_id as string);
      return { cancelled: true };
    }
    if (name !== 'query_timeline') throw new Error(name);
    const query = payload as Query;
    queries.push(query);
    peak = Math.max(peak, ++active);
    await new Promise(resolve => setTimeout(resolve, delay));
    active--;
    return reply(query);
  });
  return { core, queries, cancelled, reply, peak: () => peak };
}

beforeEach(() => { vi.useFakeTimers(); });
afterEach(() => { vi.useRealTimers(); });
const advance = async (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });

function workspace(core: CoreBridge, durationMs: number) {
  return <MetricWorkspace core={core} recordId="r" durationMs={durationMs} metrics={metrics}
    live labels={{}} onSelection={vi.fn()} onError={vi.fn()} />;
}

it('publishes complete 16 + 1 projections while the workspace keeps ticking every second', async () => {
  const { core, queries, cancelled, peak } = mockCore();
  const ui = render(workspace(core, 10000), { reactStrictMode: true });
  const frames = [];
  const overrun = 180 + 2 * 450 - 1000;
  await advance(1000);
  for (let tick = 1; tick <= 4; tick++) {
    ui.rerender(workspace(core, 10000 + tick * 1000));
    await advance(overrun);
    frames.push(ui.getByRole('status').textContent);
    if (tick < 4) await advance(1000 - overrun);
  }
  expect({ frames, cancellations: cancelled.length }).toEqual({
    frames: ['17@10', '17@11', '17@12', '17@13'], cancellations: 0,
  });
  expect(queries).toHaveLength(8);
  expect(queries.slice(0, 2).map(q => q.metric_ids)).toEqual([metrics.slice(0, 16), metrics.slice(16)]);
  expect(peak()).toBe(1);
});

it('pins both ends of a sliding window across batches and coalesces three ticks into one refresh', async () => {
  const { core, queries, peak, cancelled } = mockCore(1600);
  const live = (shift: number) => ({
    core, recordId: 'r', metrics, refresh: String(shift / 1000),
    range: { from_ms: shift, to_ms: 600000 + shift },
  });
  const { result, rerender } = renderHook(useTimeline, { initialProps: live(0) });
  for (const shift of [1000, 2000, 3000]) {
    await advance(1000);
    rerender(live(shift));
  }
  expect(result.current).toBeUndefined();
  await advance(380);
  expect(result.current?.actual_range).toEqual(live(0).range);
  expect(result.current?.gaps).toEqual(queries.slice(0, 2).map(q => q.query_id));
  await advance(10000);
  expect(queries.map(q => [q.from_ms, q.to_ms])).toEqual([
    [0, 600000], [0, 600000], [3000, 603000], [3000, 603000],
  ]);
  expect(result.current?.actual_range).toEqual(live(3000).range);
  expect(new Set(queries.map(q => q.query_id)).size).toBe(4);
  expect(peak()).toBe(1);
  expect(cancelled).toEqual([]);
});

it.each(['zoom', 'follow'])('invalidates the active batch on a %s change within the same second', async change => {
  const { core, queries, cancelled } = mockCore();
  const ui = render(workspace(core, 10000));
  await advance(630);
  if (change === 'zoom') fireEvent.change(ui.getByLabelText('查看范围起点'), { target: { value: '1000' } });
  else fireEvent.click(ui.getByRole('button', { name: '暂停跟随' }));
  expect(cancelled).toEqual([queries[1].query_id]);
  await advance(450);
  expect(ui.getByRole('status').textContent).toBe('0@');
  expect(queries[2].from_ms).toBe(change === 'zoom' ? 1000 : 0);
  await advance(900);
  expect(ui.getByRole('status').textContent).toBe('17@10');
});

it('discards superseded windows and late errors even when cancellation takes longer than debounce', async () => {
  const { core, queries, cancelled, peak, reply } = mockCore(1200);
  reply.mockImplementationOnce(() => { throw new Error('cancelled'); });
  const props = { core, recordId: 'a', metrics, range: range(10000), onError: vi.fn() };
  const { result, rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(180);
  rerender({ ...props, range: range(9000) });
  await advance(250);
  rerender({ ...props, recordId: 'b' });
  await advance(250);
  rerender({ ...props, recordId: 'c', metrics: ['fps'] });
  await advance(5000);
  expect(cancelled).toEqual([queries[0].query_id]);
  expect(queries.map(q => q.record_id)).toEqual(['a', 'c']);
  expect(peak()).toBe(1);
  expect(props.onError).not.toHaveBeenCalled();
  expect(Object.keys(result.current!.series)).toEqual(['fps']);
});

it('preserves a completed projection while zooming but hides it for another record or alignment', async () => {
  const { core } = mockCore();
  const props = { core, recordId: 'a', scope: 'left', metrics: ['fps'], range: range(10000) };
  const { result, rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(630);
  rerender({ ...props, range: range(8000) });
  expect(result.current?.actual_range).toEqual(range(10000));
  await advance(630);
  expect(result.current?.actual_range).toEqual(range(8000));
  rerender({ ...props, scope: 'right' });
  expect(result.current).toBeUndefined();
  rerender({ ...props, recordId: 'b' });
  expect(result.current).toBeUndefined();
});

it.each([
  { metrics: ['fps'] }, { metadataRevision: '2' }, { scope: 'other' }, { refresh: undefined },
])('drops a queued clock tick when the query context changes to %o', async change => {
  const { core, queries, cancelled } = mockCore(1400);
  const props: Parameters<typeof useTimeline>[0] = { core, recordId: 'r', metrics, range: range(10000), refresh: '10' };
  const { result, rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(1000);
  rerender({ ...props, refresh: '11', range: range(11000) });
  await advance(200);
  rerender({ ...props, ...change, range: range(12000) });
  await advance(380);
  expect(result.current).toBeUndefined();
  expect(cancelled).toEqual([queries[0].query_id]);
  await advance(5000);
  expect(queries.map(q => q.to_ms)).toEqual('metrics' in change ? [10000, 12000] : [10000, 12000, 12000]);
  expect(result.current?.actual_range).toEqual(range(12000));
});

it('keeps measured curves during a live label update without reusing old label metadata', async () => {
  const { core, queries } = mockCore();
  const props = { core, recordId: 'r', metrics: ['fps'], range: range(10000), refresh: '10', metadataRevision: '1' };
  const { result, rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(630);
  const series = result.current!.series;
  expect(result.current?.labels).toHaveLength(1);
  rerender({ ...props, metadataRevision: '2', range: range(11000), refresh: '11' });
  await advance(400);
  expect(result.current?.series).toBe(series);
  expect(result.current?.labels).toBeUndefined();
  await advance(230);
  expect(queries).toHaveLength(2);
  expect(result.current?.series.fps).toEqual([[11, 1]]);
});

it('preserves only overlapping live metrics while the replacement is pending', async () => {
  const { core } = mockCore();
  const props = { core, recordId: 'r', metrics: ['fps', 'app_cpu'], range: range(10000), refresh: '10' };
  const { result, rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(630);
  rerender({ ...props, metrics: ['app_cpu', 'app_rss'], range: range(11000), refresh: '11' });
  await advance(400);
  expect(result.current?.series).toEqual({ app_cpu: [[10, 1]] });
  await advance(230);
  expect(result.current?.series).toEqual({ app_cpu: [[11, 1]], app_rss: [[11, 1]] });
  rerender({ ...props, recordId: 'other' });
  expect(result.current).toBeUndefined();
});

it('reports a failed round once and still runs the pending refresh', async () => {
  const { core, reply, queries } = mockCore(1200);
  reply.mockImplementationOnce(() => { throw new Error('busy'); });
  const props = { core, recordId: 'r', metrics: ['fps'], range: range(10000), refresh: '10', onError: vi.fn() };
  const { result, rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(1000);
  rerender({ ...props, refresh: '11', range: range(11000) });
  await advance(3000);
  expect(props.onError).toHaveBeenCalledExactlyOnceWith('busy');
  expect(queries).toHaveLength(2);
  expect(result.current?.actual_range).toEqual(range(11000));
});

it.each(['disable', 'unmount'])('drops the active and queued work on %s', async action => {
  const { core, queries, cancelled } = mockCore(1600);
  const props: Parameters<typeof useTimeline>[0] = { core, recordId: 'r', metrics, range: range(10000), refresh: '10' };
  const { rerender, unmount } = renderHook(useTimeline, { initialProps: props });
  await advance(1000);
  rerender({ ...props, refresh: '11', range: range(11000) });
  await advance(200);
  if (action === 'disable') rerender({ ...props, range: range(0) });
  else unmount();
  await advance(10000);
  expect(cancelled).toEqual([queries[0].query_id]);
  expect(queries).toHaveLength(1);
});

it('keeps the overview debounce, ignores intra-tick snapshots and queries metadata for an empty selection', async () => {
  const { core, queries } = mockCore();
  const props = { core, recordId: 'r', metrics: [], range: range(10000), overview: true, refresh: '0' };
  const { rerender } = renderHook(useTimeline, { initialProps: props });
  await advance(499);
  expect(queries).toHaveLength(0);
  await advance(1);
  expect(queries[0]).toMatchObject({ max_points: 200, metric_ids: [] });
  expect(queries[0]).not.toHaveProperty('pixel_width');
  rerender({ ...props, range: range(10500) });
  await advance(2000);
  expect(queries).toHaveLength(1);
});

it.each([16, 33])('honours the batch and point budgets for %i metrics', async count => {
  const { core, queries } = mockCore();
  const ids = Array.from({ length: count }, (_, i) => `m${i}`);
  const { result } = renderHook(() => useTimeline({ core, recordId: 'r', range: range(10000), metrics: ids }));
  await advance(2500);
  expect(queries).toHaveLength(Math.ceil(count / 16));
  for (const q of queries) {
    expect(q.metric_ids.length).toBeLessThanOrEqual(16);
    expect(q).toMatchObject({ max_points: Math.floor(10000 / count), pixel_width: 1200 });
  }
  expect(Object.keys(result.current!.series)).toEqual(ids);
});

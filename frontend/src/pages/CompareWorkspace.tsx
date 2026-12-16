import { Icon } from '../ui/icons';
import { SegmentedControl } from '../ui/SegmentedControl';
import { SearchField } from '../ui/SearchField';
import { MicroBadge } from '../ui/controls';
import { comparisonNotes } from '../ui/controls';
import { statNames } from '../comparison-statistics';
import { fetchPage } from '../hooks/useHistoryRecords';
import type { ComparisonResult } from '../hooks/useCompareSlots';
import { useEffect, useRef, useState } from 'react';
import type { Dispatch, SetStateAction } from 'react';
import { errorText } from '../bridge';
import type { CoreBridge } from '../bridge';
import type { Comparison, RecordInfo } from '../protocol';
import { FloatingPanel } from '../FloatingPanel';
import { rangeText, savePreference } from '../workspace-model';
import { formatNumber, integrityNames, names } from '../constants';
import type { CompareSlotState, SlotRangeSource } from '../hooks/useCompareSlots';
import { recordDurationMs } from '../hooks/useCompareSlots';
import { formatCreatedDate, formatShortDuration, integrityTone } from './HistoryWorkspace';

function SlotPicker({
  core,
  connected,
  side,
  triggerLabel,
  otherPackage,
  autoOpen,
  onAutoOpened,
  onPick,
}: {
  core: CoreBridge;
  connected: boolean;
  side: 'a' | 'b';
  triggerLabel: string;
  otherPackage?: string;
  autoOpen: boolean;
  onAutoOpened: () => void;
  onPick: (record: RecordInfo) => void;
}) {
  const [open, setOpen] = useState(false);
  const [search, setSearch] = useState('');
  const [debouncedSearch, setDebouncedSearch] = useState('');
  const [showAllApps, setShowAllApps] = useState(false);
  const [items, setItems] = useState<RecordInfo[]>([]);
  const [total, setTotal] = useState(0);
  const [loading, setLoading] = useState(false);
  const [err, setErr] = useState('');
  const reqGen = useRef(0);

  useEffect(() => {
    if (autoOpen) {
      setOpen(true);
      onAutoOpened();
    }
  }, [autoOpen, onAutoOpened]);

  useEffect(() => {
    if (search === debouncedSearch) return;
    const timer = setTimeout(() => setDebouncedSearch(search), 250);
    return () => clearTimeout(timer);
  }, [search, debouncedSearch]);

  const loadList = async (append = false, currentLen = 0) => {
    if (!connected) return;
    const gen = ++reqGen.current;
    setLoading(true);
    setErr('');
    try {
      const r = await fetchPage(core, {
        offset: append ? currentLen : 0,
        limit: 100,
        query: debouncedSearch,
      });
      if (gen !== reqGen.current) return;
      setTotal(r.total);
      setItems(old => {
        if (!append) return r.records;
        const seen = new Set(old.map(x => x.id));
        return [...old, ...r.records.filter(x => !seen.has(x.id))];
      });
    } catch (e) {
      if (gen === reqGen.current) setErr(errorText(e));
    } finally {
      if (gen === reqGen.current) setLoading(false);
    }
  };

  useEffect(() => {
    if (!open || !connected) return;
    void loadList(false, 0);
    return () => {++reqGen.current;};
  }, [open, connected, debouncedSearch]);

  const endedItems = items.filter(r => r.lifecycle === undefined || r.lifecycle === 'ended');
  const visibleItems =
    otherPackage && !showAllApps
      ? endedItems.filter(r => r.target?.package === otherPackage)
      : endedItems;

  return (
    <FloatingPanel
      label={side === 'a' ? '选择基线记录 A' : '选择待评估记录 B'}
      trigger={triggerLabel}
      className="slot-picker-panel"
      open={open}
      onOpenChange={setOpen}
      disabled={!connected}
    >
      <div className="slot-picker-body">
        <SearchField
          aria-label={side === 'a' ? '搜索基线记录 A' : '搜索待评估记录 B'}
          placeholder="搜索记录名称、机型或包名"
          value={search}
          onValue={setSearch}
        />
        {otherPackage && (
          <label className="inline-choice compact-check">
            <input
              type="checkbox"
              checked={showAllApps}
              onChange={e => setShowAllApps(e.target.checked)}
            />
            显示全部应用（默认仅同包名 {otherPackage}）
          </label>
        )}
        {err && <p role="alert">{err}</p>}
        {loading && !items.length ? (
          <p className="subtle">正在加载记录…</p>
        ) : !visibleItems.length ? (
          <p className="subtle">
            {otherPackage && !showAllApps
              ? '当前没有同包名的其他记录，可勾选“显示全部应用”查看。'
              : '没有符合条件的记录。'}
          </p>
        ) : (
          <div className="slot-picker-list">
            {visibleItems.map(r => {
              const durMs = recordDurationMs(r);
              return (
                <button
                  type="button"
                  key={r.id}
                  className="slot-picker-item"
                  onClick={() => {
                    onPick(r);
                    setOpen(false);
                  }}
                >
                  <b className="ellipsis-text" title={r.name}>
                    {r.name}
                  </b>
                  <span className="ellipsis-text" title={r.target?.package}>
                    {r.target?.model || '未知机型'} · {r.target?.package || '未知应用'} · v
                    {r.target?.version_name || '未知'}
                  </span>
                  <small>
                    时长 {formatShortDuration(durMs)} · {formatCreatedDate(r.created_at_utc)} ·{' '}
                    {integrityNames[r.integrity] || '待确认'}
                  </small>
                </button>
              );
            })}
          </div>
        )}
        {items.length < total && (
          <button
            type="button"
          aria-busy={loading} disabled={loading}
            onClick={() => void loadList(true, items.length)}
          >
            {loading ? '正在加载…' : `加载更多（已显示 ${items.length} / ${total} 条）`}
          </button>
        )}
      </div>
    </FloatingPanel>
  );
}

function SlotCard({
  core,
  connected,
  side,
  slot,
  otherSlot,
  autoOpen,
  onAutoOpened,
  onPick,
  onClear,
  onOpenInHistory,
  onRangeMode,
  onSelectLabel,
  onCustomBounds,
}: {
  core: CoreBridge;
  connected: boolean;
  side: 'a' | 'b';
  slot?: CompareSlotState;
  otherSlot?: CompareSlotState;
  autoOpen: boolean;
  onAutoOpened: () => void;
  onPick: (record: RecordInfo) => void;
  onClear: () => void;
  onOpenInHistory: (recordId: string) => void;
  onRangeMode: (mode: SlotRangeSource) => void;
  onSelectLabel: (labelId: string) => void;
  onCustomBounds: (from: string, to: string) => void;
}) {
  const title = side === 'a' ? 'A · 基线记录' : 'B · 待评估记录';
  const rec = slot?.detail?.record ?? slot?.info;
  const otherPkg = otherSlot?.detail?.record?.target?.package ?? otherSlot?.info?.target?.package;
  const myPkg = rec?.target?.package;
  const diffPkg = !!myPkg && !!otherPkg && myPkg !== otherPkg;
  const sameRecord = !!slot && !!otherSlot && slot.recordId === otherSlot.recordId;
  const durMs = recordDurationMs(rec);
  const sceneMarkers = (slot?.detail?.markers ?? []).filter(
    m => (m.kind ?? 'scene') === 'scene' && m.interval && m.interval.to_ms > m.interval.from_ms,
  );

  return (
    <section data-side={side} className={`compare-slot-card ${slot ? 'filled' : 'empty'}`} aria-label={title}>
      <header className="compare-slot-header">
        <strong><span className="semantic-dot" />{title}</strong>
        {slot && (
          <div className="slot-card-actions">
            <SlotPicker
              core={core}
              connected={connected}
              side={side}
              triggerLabel="更换"
              otherPackage={otherPkg}
              autoOpen={autoOpen}
              onAutoOpened={onAutoOpened}
              onPick={onPick}
            />
            <button type="button" className="text-button" onClick={onClear}>
              清空
            </button>
            <button
              type="button"
              className="text-button"
              onClick={() => onOpenInHistory(slot.recordId)}
            >
              在测试记录中打开
            </button>
          </div>
        )}
      </header>
      {!slot ? (
        <div className="compare-slot-empty">
          <p>{side === 'a' ? '选择作为比较基准的测试记录。' : '选择要评估的记录，差值按 B − A 计算。'}</p>
          <SlotPicker
            core={core}
            connected={connected}
            side={side}
            triggerLabel={side === 'a' ? '选择基线记录 A' : '选择待评估记录 B'}
            otherPackage={otherPkg}
            autoOpen={autoOpen}
            onAutoOpened={onAutoOpened}
            onPick={onPick}
          />
        </div>
      ) : (
        <div className="compare-slot-body">
          <b className="ellipsis-text" title={rec?.name}>
            {rec?.name ?? slot.recordId}
          </b>
          <div className="slot-meta-row">
            <span>{rec?.target?.model || '未知机型'}</span>
            <span className="ellipsis-text" title={myPkg}>
              {myPkg || '未知应用'}
            </span>
            <span>v{rec?.target?.version_name || '未知'}</span>
            <span>时长 {formatShortDuration(durMs)}</span>
            <MicroBadge tone={integrityTone(rec?.integrity)}>
              {integrityNames[rec?.integrity ?? ''] || '待确认'}
            </MicroBadge>
          </div>
          {diffPkg && <MicroBadge tone="warning">不同应用，仅支持并排查看</MicroBadge>}
          {sameRecord && <MicroBadge tone="info">同一记录不同区间对比</MicroBadge>}
          {slot.loading ? <p role="status">正在读取记录…</p> : !slot.detail ? (
            <p role="alert">读取失败，请重新选择记录。</p>
          ) : <div className="slot-range-row">
            <label>
              分析区间
              <select
                aria-label={`${side.toUpperCase()} 分析区间方式`}
                value={slot.rangeSource === 'chart' ? 'custom' : slot.rangeSource}
                onChange={e => onRangeMode(e.target.value as SlotRangeSource)}
              >
                <option value="whole">全程</option>
                <option value="label" disabled={!sceneMarkers.length}>
                  按场景分段 (Label){sceneMarkers.length ? ` (${sceneMarkers.length})` : '（无）'}
                </option>
                <option value="custom">自定义秒数</option>
              </select>
            </label>
            {slot.rangeSource === 'label' && (
              <label>
                选择场景分段
                <select
                  aria-label={`${side.toUpperCase()} 选择场景分段`}
                  value={slot.labelId ?? ''}
                  onChange={e => onSelectLabel(e.target.value)}
                >
                  {sceneMarkers.map((m, i) => {
                    const id = (m.id ?? m.marker_id ?? String(i))!;
                    return (
                      <option key={id} value={id}>
                        {m.name} ({rangeText(m.interval)})
                      </option>
                    );
                  })}
                </select>
              </label>
            )}
            {(slot.rangeSource === 'custom' || slot.rangeSource === 'chart') && (
              <div className="slot-custom-range">
                <label>
                  {side.toUpperCase()} 起点（秒）
                  <input
                    type="number"
                    min={0}
                    step={0.1}
                    value={slot.customFrom}
                    onChange={e => onCustomBounds(e.target.value, slot.customTo)}
                  />
                </label>
                <label>
                  {side.toUpperCase()} 终点（秒）
                  <input
                    type="number"
                    min={0}
                    step={0.1}
                    value={slot.customTo}
                    onChange={e => onCustomBounds(slot.customFrom, e.target.value)}
                  />
                </label>
                {slot.range && !slot.rangeError && (
                  <span className="subtle">
                    时长 {((slot.range.to_ms - slot.range.from_ms) / 1000).toFixed(1)}s
                  </span>
                )}
              </div>
            )}
          </div>}
          {slot.rangeError && (
            <p role="alert" className="slot-range-error">
              {slot.rangeError}
            </p>
          )}
        </div>
      )}
    </section>
  );
}

export function CompareWorkspace({
  core,
  connected,
  slots,
  rangeWarning, dismissRangeWarning,
  autoOpenSlot,
  onAutoOpened,
  onPickSlot,
  onClearSlot,
  onSwap,
  onOpenInHistory,
  onRangeMode,
  onSelectLabel,
  onCustomBounds,
  compareStatistic,
  setCompareStatistic,
  regression,
  setRegression,
  comparison,
  result,readyToCompare,
  setComparison,
  compareBusy,
  onRunCompare,
  onExportComparison,
  viewTab,
  setViewTab,
}: {
  core: CoreBridge;
  connected: boolean;
  slots: { a?: CompareSlotState; b?: CompareSlotState };
  rangeWarning?: string | null;
  dismissRangeWarning: () => void;
  autoOpenSlot: 'a' | 'b' | null;
  onAutoOpened: () => void;
  onPickSlot: (side: 'a' | 'b', record: RecordInfo) => void;
  onClearSlot: (side: 'a' | 'b') => void;
  onSwap: () => void;
  onOpenInHistory: (recordId: string) => void;
  onRangeMode: (side: 'a' | 'b', mode: SlotRangeSource) => void;
  onSelectLabel: (side: 'a' | 'b', labelId: string) => void;
  onCustomBounds: (side: 'a' | 'b', from: string, to: string) => void;
  compareStatistic: string;
  setCompareStatistic: Dispatch<SetStateAction<string>>;
  regression: number;
  setRegression: Dispatch<SetStateAction<number>>;
  comparison: Comparison[] | null;
  setComparison:(value:null)=>void;
  result?:ComparisonResult;
  readyToCompare:boolean;
  compareBusy: string | null;
  onRunCompare: () => void;
  onExportComparison: () => void;
  viewTab: 'table' | 'chart';
  setViewTab: Dispatch<SetStateAction<'table' | 'chart'>>;
}) {
  const notes = comparisonNotes(comparison ?? []);
  const [short, setShort] = useState(() => window.innerHeight <= 820);
  const [fold, setFold] = useState<boolean>();
  useEffect(() => {
    const resize = () => setShort(window.innerHeight <= 820);
    window.addEventListener('resize', resize);
    return () => window.removeEventListener('resize', resize);
  }, []);
  const collapsible = viewTab === 'chart' && !!slots.a?.detail && !!slots.b?.detail
    && !slots.a.loading && !slots.b.loading && !slots.a.rangeError && !slots.b.rangeError && !autoOpenSlot;
  const collapsed = collapsible && (fold ?? short);
  return (
    <div data-collapsed={collapsed} className={`surface-card top-lit-frame comparison-workspace ${viewTab === 'chart' && slots.a && slots.b ? 'with-chart' : ''}`}>
      {rangeWarning && slots.b && (
        <div className="range-warning" role="alert">
          <span>{rangeWarning}</span>
          <button type="button" onClick={dismissRangeWarning}>关闭提示</button>
        </div>
      )}
      {!collapsed && <div className="compare-setup">
      <div className="compare-slots-row">
        <SlotCard
          core={core}
          connected={connected}
          side="a"
          slot={slots.a}
          otherSlot={slots.b}
          autoOpen={autoOpenSlot === 'a'}
          onAutoOpened={onAutoOpened}
          onPick={r => onPickSlot('a', r)}
          onClear={() => onClearSlot('a')}
          onOpenInHistory={onOpenInHistory}
          onRangeMode={m => onRangeMode('a', m)}
          onSelectLabel={id => onSelectLabel('a', id)}
          onCustomBounds={(f, t) => onCustomBounds('a', f, t)}
        />
        <button
          type="button"
          className="swap-slots-btn"
          title="交换 A / B"
          disabled={(!slots.a && !slots.b) || slots.a?.loading || slots.b?.loading}
          onClick={onSwap}
        >
            <Icon name="swap" />交换 A/B
        </button>
        <SlotCard
          core={core}
          connected={connected}
          side="b"
          slot={slots.b}
          otherSlot={slots.a}
          autoOpen={autoOpenSlot === 'b'}
          onAutoOpened={onAutoOpened}
          onPick={r => onPickSlot('b', r)}
          onClear={() => onClearSlot('b')}
          onOpenInHistory={onOpenInHistory}
          onRangeMode={m => onRangeMode('b', m)}
          onSelectLabel={id => onSelectLabel('b', id)}
          onCustomBounds={(f, t) => onCustomBounds('b', f, t)}
        />
      </div>

      {(slots.a || slots.b) && (
        <section className="compare-controls" aria-label="比较配置与门限">
          <div className="compare-parameters">
          <label>
            FPS 最大相对回退（%）
            <input
              type="number"
              min={0}
              value={regression}
              onChange={e => {
                const v = Number(e.target.value);
                setRegression(v);
                savePreference('fps-regression', v);
                setComparison(null);
              }}
            />
          </label>
          <label>
            比较统计量
            <select
              value={compareStatistic}
              onChange={e => {
                setCompareStatistic(e.target.value);
                setComparison(null);
              }}
            >
              <option value="auto">按指标默认统计</option>
              <optgroup label="帧率">
                <option value="mean">均值</option>
                <option value="one_percent_low_fps">1% Low FPS</option>
                <option value="fps_median">FPS 中位数</option>
                <option value="fps_med_range">MedRange FPS</option>
                <option value="fps_stddev">FPS 标准差</option>
                <option value="fps_variance">FPS 方差</option>
                <option value="fps_below_threshold_ratio">低于 FPS 门限时间占比</option>
                <option value="fps_drop_per_hour">FPS Drop 每小时</option>
              </optgroup>
              <optgroup label="帧间隔">
                <option value="stddev_ms">帧间隔标准差</option>
                <option value="variance_ms2">帧间隔方差</option>
                <option value="p95_ms">P95</option>
                <option value="p99_ms">P99</option>
                <option value="slow_ratio">慢帧占比</option>
                <option value="long_ratio">长帧占比</option>
              </optgroup>
              <optgroup label="卡顿">
                <option value="stutter_time_ratio">卡顿时间占比（有效区间）</option>
                <option value="jank_ratio">系统 Jank 占比</option>
                <option value="event_ratio">工具 Jank 占比</option>
                <option value="event_rate_per_10min">工具 Jank 每 10 分钟率</option>
                <option value="small_jank_count">SmallJank 次数</option>
                <option value="delta_event_rate_per_hour">Delta 每小时</option>
              </optgroup>
              <optgroup label="CPU 与内存">
                <option value="max">峰值</option>
              </optgroup>
              <optgroup label="功耗">
                <option value="total">总量</option>
                <option value="per_10min">每 10 分钟率</option>
              </optgroup>
            </select>
          </label>
          </div>
        </section>
      )}
      </div>}

      {(slots.a || slots.b) && (
        <div className="compare-action-row">
          {collapsed && <div className="compare-summary" aria-label="对比配置摘要">
            {(['a', 'b'] as const).map(side => {
              const item = slots[side]!;
              const name = item.detail!.record.name;
              return <span key={side} data-side={side}>
                <strong>{side.toUpperCase()}</strong>
                <b className="ellipsis-text" title={name}>{name}</b>
                <small>{rangeText(item.range)}</small>
              </span>;
            })}
            <span>{statNames[compareStatistic] ?? '按指标默认统计'}</span>
          </div>}
          <SegmentedControl<'table' | 'chart'> tabs label="对比视图切换" value={viewTab}
            options={{table: '结论表' + (comparison ? ' (' + comparison.length + ')' : ''), chart: '叠加曲线'}}
            onChange={setViewTab} />
          {collapsible && <button type="button" aria-expanded={!collapsed}
            onClick={() => setFold(!collapsed)}>{collapsed ? '展开配置' : '收起配置'}</button>}
          {collapsed && <button type="button" onClick={onSwap} aria-label="交换 A/B"><Icon name="swap" />交换</button>}
          <span className="sr-only" id="compare-help">请先选择 A、B 两条记录，等待加载完成并确认区间有效。</span>
          <button
            type="button"
            className={comparison ? undefined : 'primary'}
            disabled={!readyToCompare || !!compareBusy}
            aria-describedby={!readyToCompare ? 'compare-help' : undefined}
            aria-busy={compareBusy === 'compare'}
            onClick={onRunCompare}
          >
            <Icon name="compare" />{compareBusy === 'compare' ? '正在比较…' : comparison ? '重新比较' : '比较这两条记录'}
          </button>
          <button
            type="button"
            disabled={!readyToCompare || !!compareBusy}
            aria-busy={compareBusy === 'export'} onClick={onExportComparison}
          >
            <Icon name="export" />导出比较报告
          </button>
        </div>
      )}

      {viewTab === 'table' && slots.a && slots.b && !comparison && (
        <p className="compare-next" role="status">
          {compareBusy === 'compare' ? '正在生成比较结果…'
            : readyToCompare ? '当前条件还没有结论，请点击「比较这两条记录」。'
            : '请等待记录加载完成，并检查两侧的分析区间。'}
        </p>
      )}
      {viewTab === 'table' && comparison && (
        <div className="table-wrap compare-result-table">
          <p>FPS 最大相对回退 {regression}%{result?.notice && ` · ${result.notice}`}</p>
          {result?.single_sided_metrics?.map(m=><p key={m.metric_id}>仅 {m.side.toUpperCase()} · {names[m.metric_id]??m.metric_id} · {m.reason}</p>)}
          {notes.shared && <p className="shared-conditions"><strong>共同限制</strong> {notes.shared}</p>}
          <table>
            <thead>
              <tr>
                <th>共同指标</th><th>统计量</th>
                <th>A</th>
                <th>B</th>
                <th>B − A</th>
                <th>相对差</th>
                <th>比较条件</th>
              </tr>
            </thead>
            <tbody>
              {comparison.map((c,index) => (
                <tr key={c.metric_id}>
                  <td>{names[c.metric_id] || c.name}</td>
                  <td>{statNames[c.statistic??compareStatistic]??c.statistic}</td>
                  <td>
                    {formatNumber(c.a)} {c.unit}
                  </td>
                  <td>
                    {formatNumber(c.b)} {c.unit}
                  </td>
                  <td>
                    {formatNumber(c.delta)} {c.delta === null ? '' : c.unit}
                  </td>
                  <td>
                    {formatNumber(c.relative_delta)} {c.relative_delta == null ? '' : '%'}
                  </td>
                  <td>
                  <MicroBadge tone={c.level === 'comparable' ? 'passed' : c.level === 'observation' ? 'observe' : 'failed'}>
                      {c.level === 'comparable'
                        ? '可比较'
                        : c.level === 'observation'
                          ? '仅供观察'
                          : '不可比较'}
                  </MicroBadge>
                    {notes.individual[index] && <small>{notes.individual[index]}</small>}
                  {c.threshold_result && <MicroBadge tone={c.threshold_result.status}>
                      {c.threshold_result.status === 'passed'
                        ? '回退门限通过'
                        : c.threshold_result?.status === 'failed'
                          ? '超过回退门限'
                          : '回退门限无法判定'}
                  </MicroBadge>}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
}

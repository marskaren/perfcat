import type { TimeRange } from './workspace-model';

// The shared comparison axis starts at zero. Core queries and statistics always
// use the original timestamps within the individual record.
export function recordWindow(side: TimeRange, view: TimeRange): TimeRange | undefined {
  const from_ms = side.from_ms + Math.max(0, view.from_ms);
  const to_ms = Math.min(side.to_ms, side.from_ms + view.to_ms);
  return from_ms < to_ms ? { from_ms, to_ms } : undefined;
}

export function zoomWindow(view: TimeRange, extent: number, position: number, delta: number): TimeRange {
  const span = view.to_ms - view.from_ms;
  const scale = Math.exp(Math.max(-1, Math.min(1, delta / 500)));
  const width = Math.min(extent, Math.max(1, span * scale));
  const fraction = Math.max(0, Math.min(1, position));
  const from_ms = Math.max(0, Math.min(extent - width, view.from_ms + (span - width) * fraction));
  return { from_ms, to_ms: Math.min(extent, from_ms + width) };
}

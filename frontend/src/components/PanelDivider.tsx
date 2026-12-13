import { useLayoutEffect, useRef, useState } from 'react';
import { preference, savePreference } from '../workspace-model';

const panels = {
  target: { key: 'target-width', label: '调整目标区宽度', initial: 370, min: 290, max: 480 },
  history: { key: 'history-height', label: '调整记录列表高度', initial: 240, min: 142, max: 420 },
};

// Size the grid track, not its scrolling contents. Temporary window constraints
// must not overwrite the user's preferred size on a larger display.
export function PanelDivider({ panel, controls }: { panel: keyof typeof panels; controls: string }) {
  const { key, label, initial, min: minimum, max } = panels[panel];
  const vertical = panel === 'target';
  const ref = useRef<HTMLDivElement>(null);
  const drag = useRef<{ id: number; start: number; size: number } | null>(null);
  const [preferred, setPreferred] = useState(() => {
    const value = preference(key, initial);
    return Number.isFinite(value) ? value : initial;
  });
  const [limit, setLimit] = useState<number>(max);
  // Keep a usable first row, including when the history toolbar switches to compact mode.
  const min = vertical ? minimum : Math.max(minimum, Math.min(160, limit - 20));
  const [draft, setDraft] = useState<number | null>(null);
  const clamp = (n: number) => Math.max(min, Math.min(limit, Math.round(n)));
  const size = clamp(draft ?? preferred);

  useLayoutEffect(() => {
    const grid = ref.current!.parentElement!;
    if (typeof ResizeObserver === 'undefined') return;
    const observer = new ResizeObserver(([{ contentRect: { width, height } }]) => {
      // Leave the replay toolbar, one complete plot, timeline and attachment tabs visible.
      const available = vertical ? width * .34 : Math.min(height * .38, height - 398);
      setLimit(Math.max(minimum, Math.min(max, Math.floor(available))));
    });
    observer.observe(grid);
    return () => observer.disconnect();
  }, [vertical, minimum, max]);

  useLayoutEffect(() => {
    const grid = ref.current!.parentElement!;
    const variable = vertical ? '--target-width' : '--list-height';
    grid.style.setProperty(variable, size + 'px');
    return () => { grid.style.removeProperty(variable); };
  }, [size, vertical]);

  const commit = (value: number) => {
    setPreferred(value);
    savePreference(key, value);
  };
  const cancel = () => {
    drag.current = null;
    setDraft(null);
  };
  const decrease = vertical ? 'ArrowLeft' : 'ArrowUp';
  const increase = vertical ? 'ArrowRight' : 'ArrowDown';
  return (
    <div
      ref={ref}
      className={'panel-divider ' + (vertical ? 'target-divider' : 'history-divider')}
      role="separator"
      aria-label={label}
      aria-controls={controls}
      aria-orientation={vertical ? 'vertical' : 'horizontal'}
      aria-valuemin={min}
      aria-valuemax={limit}
      aria-valuenow={size}
      aria-valuetext={size + ' 像素'}
      title={label + ' · 拖动或用方向键调整，双击或按 Enter 恢复默认'}
      tabIndex={0}
      data-dragging={draft !== null}
      hidden={limit === min}
      onDoubleClick={() => commit(initial)}
      onKeyDown={event => {
        if (event.key === 'Escape' && drag.current) {
          cancel();
          return;
        }
        if (drag.current) return;
        const step = event.shiftKey ? 1 : 10;
        if (event.key === 'Enter') commit(initial);
        else if (event.key === decrease) commit(clamp(size - step));
        else if (event.key === increase) commit(clamp(size + step));
        else if (event.key === 'Home') commit(min);
        else if (event.key === 'End') commit(limit);
        else return;
        event.preventDefault();
      }}
      onPointerDown={event => {
        if (event.button !== 0 || !event.isPrimary) return;
        event.currentTarget.setPointerCapture(event.pointerId);
        drag.current = { id: event.pointerId, start: vertical ? event.clientX : event.clientY, size };
      }}
      onPointerMove={event => {
        const start = drag.current;
        if (start?.id !== event.pointerId) return;
        setDraft(clamp(start.size + (vertical ? event.clientX : event.clientY) - start.start));
      }}
      onPointerUp={event => {
        const start = drag.current;
        if (start?.id !== event.pointerId) return;
        const next = clamp(start.size + (vertical ? event.clientX : event.clientY) - start.start);
        if (next !== start.size) commit(next);
        cancel();
      }}
      onPointerCancel={cancel}
      onLostPointerCapture={cancel}
    />
  );
}

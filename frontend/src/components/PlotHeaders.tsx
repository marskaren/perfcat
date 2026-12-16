import { Icon } from '../ui/icons';
import { useEffect, useRef, useState } from 'react';
import { formatAxisName, metricUnits } from '../workspace-model';
import { chartPalette } from '../ui/chart-theme';

export interface PlotGroup {
  key: string;
  ids: string[];
}

export function groupPlots(ids: string[]): PlotGroup[] {
  const groups = new Map<string, PlotGroup>();
  for (const id of ids) {
    const key = id === 'tool_jank' || id === 'tool_big_jank' ? 'tool-events'
      : id === 'app_cpu_normalized' || id === 'system_cpu' ? 'cpu-capacity' : id;
    if (!groups.has(key)) groups.set(key, { key, ids: [] });
    groups.get(key)!.ids.push(id);
  }
  return Array.from(groups.values());
}

interface HeaderProps {
  plots: PlotGroup[];
  metrics: string[];
  labels: Record<string, string>;
  cell: number;
  enlarged: boolean;
  onToggle: (key: string) => void;
  onMove: (from: number, to: number) => void;
}

export function PlotHeaders({ plots, metrics, labels, cell, enlarged, onToggle, onMove }: HeaderProps) {
  const drag = useRef<{ id: number; y: number; frame?: number } | null>(null);
  const [drop, setDrop] = useState<number>();
  const cancel = () => {
    if (drag.current?.frame !== undefined) cancelAnimationFrame(drag.current.frame);
    drag.current = null;
    setDrop(undefined);
  };
  const order = plots.map(plot => plot.key).join('|');
  const destination = (box: Element, y: number) =>
    Math.max(0, Math.min(plots.length - 1, Math.floor((y - box.getBoundingClientRect().top) / cell)));
  useEffect(() => {
    setDrop(undefined);
    return () => {
      if (drag.current?.frame !== undefined) cancelAnimationFrame(drag.current.frame);
      drag.current = null;
    };
  }, [order, cell]);

  return plots.map(({ key, ids }, index) => {
    const title = formatAxisName(ids, labels, metricUnits);
    const movable = !enlarged && plots.length > 1;
    const action = enlarged ? '恢复多图' : '放大';
    return (
      <div className="plot-header" key={key} style={{ top: index * cell, height: 28 }}
        data-drop={drop === index} data-plot={key}>
        <div className="plot-title" data-movable={movable}
          title={title + (movable ? ' · 拖动排序' : '') + ' · 双击' + action}
          onDoubleClick={() => onToggle(key)}
          onPointerDown={event => {
            if (!movable || event.button !== 0 || !event.isPrimary) return;
            event.currentTarget.setPointerCapture(event.pointerId);
            drag.current = { id: event.pointerId, y: event.clientY };
          }}
          onPointerMove={event => {
            const current = drag.current;
            if (!current || current.id !== event.pointerId) return;
            if (current.frame === undefined && Math.abs(current.y - event.clientY) < 4) return;
            current.y = event.clientY;
            if (current.frame !== undefined) return;
            const box = event.currentTarget.closest('.curve-container')!;
            const scroller = box.closest('.chart-scroller');
            const update = () => {
              if (drag.current !== current) return;
              if (scroller) {
                const { top, bottom } = scroller.getBoundingClientRect();
                const tools = scroller.querySelector('.chart-display-tools');
                const edge = tools?.getBoundingClientRect().bottom ?? top;
                if (current.y < edge + 18) scroller.scrollTop -= 8;
                else if (current.y > bottom - 18) scroller.scrollTop += 8;
              }
              setDrop(destination(box, current.y));
              current.frame = requestAnimationFrame(update);
            };
            update();
          }}
          onPointerUp={event => {
            const current = drag.current;
            if (!current || current.id !== event.pointerId) return;
            if (current.frame !== undefined) {
              const box = event.currentTarget.closest('.curve-container')!;
              onMove(index, destination(box, event.clientY));
            }
            cancel();
          }}
          onPointerCancel={cancel} onLostPointerCapture={cancel}
        >
          {movable && <Icon name="grip" className="drag-dots" />}
          <span className="ellipsis-text">{title}</span>
          {ids.length > 1 && <span className="subplot-legend" aria-label="同轴曲线图例">
            {ids.map(id => (
              <span key={id} className="subplot-legend-item">
                <i className="legend-swatch" style={{ background: chartPalette[metrics.indexOf(id) % chartPalette.length] }} />
                {labels[id] ?? id}
              </span>
            ))}
          </span>}
        </div>
        <button type="button" aria-label={action + ' ' + title} onClick={() => onToggle(key)}>{action}</button>
      </div>
    );
  });
}

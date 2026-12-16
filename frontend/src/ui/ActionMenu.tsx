import { useLayoutEffect, useRef, useState } from 'react';
import { Icon } from './icons';

export function ActionMenu<T extends string>({ label, items, onSelect }: {
  label: string; items: Record<T, string>; onSelect: (id: T) => void;
}) {
  const [open, setOpen] = useState(false);
  const trigger = useRef<HTMLButtonElement>(null);
  const menu = useRef<HTMLDivElement>(null);
  const initialIndex = useRef(0);
  const ids = Object.keys(items) as T[];
  const focus = (index: number) => menu.current?.querySelectorAll('button')[index]?.focus();
  const dismiss = () => {
    setOpen(false);
    trigger.current?.focus();
  };

  useLayoutEffect(() => {
    const panel = menu.current;
    const anchor = trigger.current;
    if (!panel || !anchor || !open) return;
    panel.showPopover?.();
    const place = () => {
      const rect = anchor.getBoundingClientRect();
      panel.style.left = Math.max(8, Math.min(rect.right - panel.offsetWidth, innerWidth - panel.offsetWidth - 8)) + 'px';
      const top = rect.bottom + 6 + panel.offsetHeight <= innerHeight
        ? rect.bottom + 6 : rect.top - panel.offsetHeight - 6;
      panel.style.top = Math.max(8, top) + 'px';
    };
    const outside = (event: PointerEvent) => {
      const node = event.target as Node;
      if (!panel.contains(node) && !anchor.contains(node)) setOpen(false);
    };
    place();
    focus(initialIndex.current);
    window.addEventListener('resize', place);
    document.addEventListener('scroll', place, true);
    document.addEventListener('pointerdown', outside);
    return () => {
      window.removeEventListener('resize', place);
      document.removeEventListener('scroll', place, true);
      document.removeEventListener('pointerdown', outside);
    };
  }, [open]);

  return <>
    <button type="button" ref={trigger} aria-haspopup="menu" aria-expanded={open}
      onClick={() => {
        initialIndex.current = 0;
        setOpen(!open);
      }}
      onKeyDown={e => {
        if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
          e.preventDefault();
          initialIndex.current = e.key === 'ArrowUp' ? ids.length - 1 : 0;
          setOpen(true);
        }
      }}>{label}<Icon name="chevron" /></button>
    {open && <div role="menu" aria-label={label} ref={menu} popover={typeof HTMLElement.prototype.showPopover === 'function' ? 'manual' : undefined}
      className="action-menu top-lit-frame"
      onBlur={e => {
        if (e.relatedTarget !== trigger.current && !e.currentTarget.contains(e.relatedTarget)) setOpen(false);
      }}
      onKeyDown={e => {
        const index = [...e.currentTarget.querySelectorAll('button')].indexOf(document.activeElement as HTMLButtonElement);
        switch (e.key) {
          case 'Home': focus(0); break;
          case 'End': focus(ids.length - 1); break;
          case 'ArrowDown': focus((index + 1) % ids.length); break;
          case 'ArrowUp': focus((index + ids.length - 1) % ids.length); break;
          case 'Escape': dismiss(); break;
          case 'Tab': dismiss(); return;
          default: return;
        }
        e.preventDefault();
      }}>
      {ids.map(id => <button key={id} type="button" role="menuitem" tabIndex={-1}
        onClick={() => { dismiss(); onSelect(id); }}>{items[id]}</button>)}
    </div>}
  </>;
}

import { useRef } from 'react';

export function SegmentedControl<T extends string>({ value, options, label, onChange, tabs = false }: {
  value?: T; options: Record<T, string>; label: string; onChange: (id: T) => void; tabs?: boolean;
}) {
  const keys = Object.keys(options) as T[];
  const group = useRef<HTMLDivElement>(null);
  return <div className="segmented" ref={group} role={tabs ? 'tablist' : 'group'} aria-label={label}>
    {keys.map((key, index) => <button type="button" key={key} onClick={() => onChange(key)}
      role={tabs ? 'tab' : undefined} aria-selected={tabs ? key === value : undefined}
      aria-pressed={tabs ? undefined : key === value} tabIndex={tabs && key !== (value ?? keys[0]) ? -1 : 0}
      onKeyDown={e => {
        if (!tabs) return;
        const targets: Record<string, number> = {
          Home: 0, End: keys.length - 1, ArrowLeft: (index + keys.length - 1) % keys.length,
          ArrowRight: (index + 1) % keys.length,
        };
        const next = targets[e.key];
        if (next === undefined) return;
        e.preventDefault();
        group.current?.querySelectorAll('button')[next]?.focus();
        onChange(keys[next]);
      }}>{options[key]}</button>)}
  </div>;
}

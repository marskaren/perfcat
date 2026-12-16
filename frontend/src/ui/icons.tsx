const paths = {
  pulse: 'M1 10h4l2.5-7 4.5 14 3-10 1.5 3H19',
  history: 'M2 4v5h5 M2.5 9a7.5 7.5 0 1 1 2 6M10 6v4l3 2',
  compare: 'M3 16V8h5v8zM12 16V4h5v12z',
  settings: 'M2 6h3m4 0h9M2 14h9m4 0h3M5 6a2 2 0 1 0 4 0 2 2 0 1 0-4 0M11 14a2 2 0 1 0 4 0 2 2 0 1 0-4 0',
  folder: 'M2 16V4h6l2 2h8v10zM2 9h16',
  edit: 'M3 17l1-4L14 3q1-1 2 0l1 1q1 1 0 2L7 16zM12 5l3 3',
  swap: 'M2 6h15l-4-4M18 14H3l4 4',
  up: 'M10 17V3M4 9l6-6 6 6', down: 'M10 3v14M4 11l6 6 6-6',
  chevron: 'M5 8l5 5 5-5', close: 'M5 5l10 10M5 15L15 5', check: 'M3 10l5 5 9-10',
  help: 'M7 7a3 3 0 1 1 4 3q-1 .5-1 2M10 15h.01',
  plus: 'M10 3v14M3 10h14', search: 'M14 8a6 6 0 1 1-12 0 6 6 0 1 1 12 0M12.5 12.5L18 18',
  grip: 'M7 5h.1M13 5h.1M7 10h.1M13 10h.1M7 15h.1M13 15h.1',
  play: 'M5 3l12 7-12 7z', stop: 'M4 4h12v12H4z', flag: 'M4 18V3h12l-3 4 3 4H4',
  export: 'M3 12v5h14v-5M10 13V2M6 6l4-4 4 4',
  trash: 'M3 5h14M8 5V2h4v3M5 5l1 12h8l1-12M8 8v6m4-6v6',
  warning: 'M10 2l8 15H2zM10 8v3m0 3h.01',
  gaps: 'M7 3a7.6 7.6 0 0 0 0 14M13 3a7.6 7.6 0 0 1 0 14M7 10h6',
  corrupt: 'M10 2a8 8 0 1 0 .01 0M7 7l6 6m0-6-6 6',
  info: 'M10 2a8 8 0 1 0 .01 0M10 9v5M10 6h.01',
};
export type IconName = keyof typeof paths;

export function Icon({ name, size = 16, className = '' }: {
  name: IconName; size?: 16 | 18; className?: string;
}) {
  return <svg className={`ui-icon ${className}`} width={size} height={size} viewBox="0 0 20 20"
    fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round"
    strokeLinejoin="round" aria-hidden="true"><path d={paths[name]} /></svg>;
}

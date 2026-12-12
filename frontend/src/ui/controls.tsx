import type { ReactNode } from 'react';

export function StatusBadge({tone,icon,title,children}:{
  tone:string;icon:string;title?:string;children:ReactNode;
}) {
  return <span className={`badge badge-${tone}`} title={title}>
    <span className="badge-icon" aria-hidden="true">{icon}</span>
    {children}
  </span>;
}

export { comparisonNotes } from '../comparison-notes';

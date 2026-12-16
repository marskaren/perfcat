import { Icon } from './icons';
import type { ReactNode } from 'react';

export { comparisonNotes } from '../comparison-notes';

export function MicroBadge({ tone, children }: { tone: string; children: ReactNode }) {
  const icon = tone === 'complete' ? 'check' : tone === 'corrupt' ? 'corrupt'
    : tone === 'gaps' ? 'gaps' : tone === 'uncertain' || tone === 'unknown' ? 'warning' : null;
  return <span className="micro-badge" data-tone={tone}>
    <span className="semantic-dot" aria-hidden="true" />
    {icon && <Icon name={icon} />}{children}
  </span>;
}

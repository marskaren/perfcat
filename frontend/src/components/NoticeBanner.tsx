import { Icon } from '../ui/icons';
import type { ReactNode } from 'react';

export function NoticeBanner({
  children,
  tone = 'info',
}: {
  children: ReactNode;
  tone?: 'info' | 'warning' | 'danger';
}) {
  return (
    <div className={`notice ${tone}`} role={tone === 'danger' ? 'alert' : 'status'}>
      <Icon name={tone === 'danger' ? 'corrupt' : tone} className="notice-icon" size={18} />
      <div className="notice-content">{children}</div>
    </div>
  );
}

export function SectionTitle({
  tag,
  title,
  children,
  headingRef,
}: {
  tag: string;
  title: string;
  children?: ReactNode;
  headingRef?: React.RefObject<HTMLHeadingElement | null>;
}) {
  return (
    <div className="section-title">
      <div>
        <span className="eyebrow">{tag}</span>
        <h2 ref={headingRef} tabIndex={-1}>
          {title}
        </h2>
      </div>
      {children}
    </div>
  );
}

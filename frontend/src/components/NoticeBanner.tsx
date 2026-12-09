import type { ReactNode } from 'react';

function NoticeIcon({ tone }: { tone: 'info' | 'warning' | 'danger' }) {
  if (tone === 'danger') {
    return (
      <svg className="notice-icon" viewBox="0 0 20 20" fill="none" aria-hidden="true">
        <circle cx="10" cy="10" r="8.5" stroke="currentColor" strokeWidth="1.6" />
        <path d="M7 7l6 6M13 7l-6 6" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
      </svg>
    );
  }
  if (tone === 'warning') {
    return (
      <svg className="notice-icon" viewBox="0 0 20 20" fill="none" aria-hidden="true">
        <path
          d="M10 2.5L18 16.5H2L10 2.5Z"
          stroke="currentColor"
          strokeWidth="1.5"
          strokeLinejoin="round"
        />
        <path d="M10 7.5v4.2" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
        <circle cx="10" cy="14.2" r="0.9" fill="currentColor" />
      </svg>
    );
  }
  return (
    <svg className="notice-icon" viewBox="0 0 20 20" fill="none" aria-hidden="true">
      <circle cx="10" cy="10" r="8.5" stroke="currentColor" strokeWidth="1.6" />
      <path d="M10 8.8v5" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
      <circle cx="10" cy="6.2" r="0.9" fill="currentColor" />
    </svg>
  );
}

export function NoticeBanner({
  children,
  tone = 'info',
}: {
  children: ReactNode;
  tone?: 'info' | 'warning' | 'danger';
}) {
  return (
    <div className={`notice ${tone}`} role={tone === 'danger' ? 'alert' : 'status'}>
      <NoticeIcon tone={tone} />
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

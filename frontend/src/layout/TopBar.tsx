import { Icon } from '../ui/icons';
import type { PageId } from '../constants';
import { formatDuration } from '../constants';

export function TopBar({
  page,
  onNavigate,
  running,
  lifecycleText,
  currentElapsedMs,
}: {
  page: PageId;
  onNavigate: (page: PageId) => void;
  running: boolean;
  lifecycleText: string;
  currentElapsedMs: number;
}) {
  return (
    <header className="workstation-topbar top-lit-frame">
      <a className="workstation-brand" href="#main">
        <i className="brand-mark"><Icon name="pulse" size={18} /></i><span>PerfCat</span>
      </a>
      <nav aria-label="主导航">
        <button type="button"
          className={page === 'prepare' ? 'selected' : ''}
          aria-current={page === 'prepare' ? 'page' : undefined}
          onClick={() => onNavigate('prepare')}
        >
          <Icon name="pulse" size={18} /><span>当前测试</span>
        </button>
        <button type="button"
          aria-label="测试记录"
          className={page === 'history' ? 'selected' : ''}
          aria-current={page === 'history' ? 'page' : undefined}
          onClick={() => onNavigate('history')}
        >
          <Icon name="history" size={18} /><span>测试记录</span>
        </button>
        <button type="button"
          className={page === 'compare' ? 'selected' : ''}
          aria-current={page === 'compare' ? 'page' : undefined}
          onClick={() => onNavigate('compare')}
        >
          <Icon name="compare" size={18} /><span>对比分析</span>
        </button>
      </nav>
      <span className="global-session">
        {running ? `${lifecycleText} · ${formatDuration(currentElapsedMs)}` : ''}
      </span>
      {running && page !== 'prepare' && (
        <button type="button" onClick={() => onNavigate('prepare')}>返回当前测试</button>
      )}
      <button type="button"
        className={`diag-nav ${page === 'diagnostics' ? 'selected' : ''}`}
        aria-current={page === 'diagnostics' ? 'page' : undefined}
        onClick={() => onNavigate('diagnostics')}
      >
        <Icon name="settings" size={18} /><span>设置与诊断</span>
      </button>
    </header>
  );
}

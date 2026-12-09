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
    <header className="workstation-topbar">
      <a className="workstation-brand" href="#main">
        P<span>PerfCat</span>
      </a>
      <nav aria-label="主导航">
        <button
          className={page === 'prepare' ? 'selected' : ''}
          aria-current={page === 'prepare' ? 'page' : undefined}
          onClick={() => onNavigate('prepare')}
        >
          当前测试
        </button>
        <button
          className={page === 'history' ? 'selected' : ''}
          aria-current={page === 'history' ? 'page' : undefined}
          onClick={() => onNavigate('history')}
        >
          本地测试记录
        </button>
        <button
          className={page === 'compare' ? 'selected' : ''}
          aria-current={page === 'compare' ? 'page' : undefined}
          onClick={() => onNavigate('compare')}
        >
          对比分析
        </button>
      </nav>
      <span className="global-session">
        {running ? `${lifecycleText} · ${formatDuration(currentElapsedMs)}` : '所有数据保存本地'}
      </span>
      {running && page !== 'prepare' && (
        <button onClick={() => onNavigate('prepare')}>返回当前测试</button>
      )}
      <button
        className={`diag-nav ${page === 'diagnostics' ? 'selected' : ''}`}
        aria-current={page === 'diagnostics' ? 'page' : undefined}
        onClick={() => onNavigate('diagnostics')}
      >
        设置与诊断
      </button>
    </header>
  );
}

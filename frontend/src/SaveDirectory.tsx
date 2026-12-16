import { useEffect, useState } from 'react';
import type { CoreBridge } from './bridge';
import { errorText } from './bridge';

export function SaveDirectory({
  core,
  disabled,
  current,
}: {
  core: CoreBridge;
  disabled: boolean;
  current?: string;
}) {
  const [path, setPath] = useState(current ?? '');
  const [error, setError] = useState('');
  const [message, setMessage] = useState('');
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (current) setPath(current);
  }, [current]);

  async function applyPath(targetPath: string) {
    const trimmed = targetPath.trim();
    if (!trimmed) return;
    setBusy(true);
    setError('');
    setMessage('');
    try {
      await core.command('set_save_directory', { path: trimmed });
      setMessage('校验通过：新测试将保存到此目录；已有记录保持原位置。');
    } catch (e) {
      setError(errorText(e));
    } finally {
      setBusy(false);
    }
  }

  async function browseAndValidate() {
    setError('');
    setMessage('');
    try {
      const picked = await core.chooseDirectory();
      if (picked) {
        setPath(picked);
        await applyPath(picked);
      }
    } catch (e) {
      setError(errorText(e));
    }
  }

  async function openFolder() {
    setError('');
    try {
      await core.openSaveDirectory();
    } catch (e) {
      setError(errorText(e));
    }
  }

  async function resetDefault() {
    setBusy(true);
    setError('');
    setMessage('');
    try {
      const res = await core.command<{ save_directory?: string }>('set_save_directory', {
        reset_default: true,
      });
      if (res?.save_directory) setPath(res.save_directory);
      setMessage('已恢复默认本地保存路径；已有记录保持原位置。');
    } catch (e) {
      setError(errorText(e));
    } finally {
      setBusy(false);
    }
  }

  return (
    <form className="panel" onSubmit={e => {
      e.preventDefault();
      if (!disabled && !busy && path.trim()) void applyPath(path);
    }}>
      <h3>数据保存</h3>
      {current && path !== current && <p className="data-path" title={current}>当前目录 · {current}</p>}
      <p className="subtle">已有记录保持原位，可在结果页迁移。新目录须可写且至少有 2 GiB 可用空间。</p>
      <div className="save-dir-row">
        <label className="save-dir-input">
          本地目录
          <input
            value={path}
            onChange={e => setPath(e.target.value)}
            placeholder="输入或选择本地保存目录"
            title={path}
          />
        </label>
        <div className="save-dir-inline-actions">
          <button type="button" aria-busy={busy} disabled={disabled || busy} onClick={() => void browseAndValidate()}>
            {busy ? '校验中…' : '浏览目录'}
          </button>
          <button
            type="button"
            disabled={!current}
            onClick={() => void openFolder()}
            title={current ? `打开目录：${current}` : '当前尚未确定本地数据目录'}
          >
            打开文件夹
          </button>
        </div>
      </div>
      <div className="actions">
        <button
          type="submit" aria-busy={busy}
          disabled={disabled || busy || !path.trim()}
        >
          {busy ? '校验中…' : '校验并用于新测试'}
        </button>
        <button type="button" aria-busy={busy} disabled={disabled || busy} onClick={() => void resetDefault()}>
          恢复默认路径
        </button>
      </div>
      {error && <p role="alert">{error}</p>}
      {message && <p role="status">{message}</p>}
    </form>
  );
}

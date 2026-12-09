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
    <section className="panel">
      <h3>新测试保存位置</h3>
      <p className="data-path ellipsis-text" title={current || '使用默认本地数据目录'}>
        {current || '使用默认本地数据目录'}
      </p>
      <p className="subtle">已有记录可在结果页单独迁移。选择新目录后会自动校验写入权限与至少 2 GiB 可用空间。</p>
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
          <button type="button" disabled={disabled || busy} onClick={() => void browseAndValidate()}>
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
          type="button"
          disabled={disabled || busy || !path.trim()}
          onClick={() => void applyPath(path)}
        >
          {busy ? '校验中…' : '校验并用于新测试'}
        </button>
        <button type="button" disabled={disabled || busy} onClick={() => void resetDefault()}>
          恢复默认路径
        </button>
      </div>
      {error && <p role="alert">{error}</p>}
      {message && <p role="status">{message}</p>}
    </section>
  );
}

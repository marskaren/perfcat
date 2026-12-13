import { useEffect, useId, useRef, useState } from 'react';
import type { AppInfo } from '../protocol';

interface AppPickerProps {
  apps: AppInfo[];
  packageName: string;
  foreground: string[];
  online: boolean;
  disabled: boolean;
  onSelect: (pkg: string) => void;
}

export function AppPicker({ apps, packageName, foreground, online, disabled, onSelect }: AppPickerProps) {
  const listId = useId();
  const input = useRef<HTMLInputElement>(null);
  // null displays the committed choice. Even an empty search is only a draft.
  const [search, setSearch] = useState<string | null>(null);
  const [highlight, setHighlight] = useState<string>();
  const open = search !== null && !disabled;
  const current = apps.find(app => app.package === packageName);
  const label = (pkg: string, name?: string) => [
    name !== pkg && name, pkg,
    !online ? '上次使用（离线）' : foreground.includes(pkg) && '前台',
  ].filter(Boolean).join(' · ');
  const selected = packageName ? label(packageName, current?.name) : '';
  const query = search?.trim().toLowerCase() ?? '';
  const choices = open ? apps.filter(app =>
    `${app.name ?? ''} ${app.package}`.toLowerCase().includes(query),
  ).map(app => ({ pkg: app.package, text: label(app.package, app.name) })) : [];
  if (open && !query && packageName) choices.push({ pkg: '', text: '取消选择应用' });
  const index = choices.findIndex(item => item.pkg === highlight);
  const active = index < 0 && query && choices.length > 0 ? 0 : index;
  const activeId = active < 0 ? undefined : listId + '-' + active;

  useEffect(() => {
    if (disabled) setSearch(null);
  }, [disabled]);
  useEffect(() => {
    if (activeId) document.getElementById(activeId)?.scrollIntoView?.({ block: 'nearest' });
  }, [activeId, query]);

  const show = () => {
    setSearch('');
    setHighlight(packageName || undefined);
  };
  const choose = (pkg: string) => {
    setSearch(null);
    onSelect(pkg);
  };

  return (
    <div className="app-picker">
      <input
        ref={input}
        role="combobox"
        aria-label="被测应用"
        aria-expanded={open}
        aria-controls={open ? listId : undefined}
        aria-activedescendant={activeId}
        aria-autocomplete="list"
        autoComplete="off"
        spellCheck={false}
        disabled={disabled}
        value={open ? search : selected}
        title={selected || undefined}
        placeholder={open ? '输入应用名称或包名搜索' : '选择正在运行的应用'}
        onFocus={show}
        onClick={() => { if (!open) show(); }}
        onBlur={() => setSearch(null)}
        onChange={event => {
          setSearch(event.target.value);
          setHighlight(undefined);
        }}
        onKeyDown={event => {
          if (event.nativeEvent.isComposing) return;
          if (!open && (event.key.length === 1 || event.key === 'Backspace' || event.key === 'Delete')) {
            // Escape and Enter keep focus here. Typing again starts a fresh search.
            event.currentTarget.select();
            return;
          }
          if (event.key === 'Escape' && open) {
            event.stopPropagation();
            setSearch(null);
          } else if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
            if (!open) show();
            else if (choices.length) {
              const next = event.key === 'ArrowDown' ? active + 1 : active - 1;
              setHighlight(choices[Math.min(choices.length - 1, Math.max(0, next))].pkg);
            }
          } else if (event.key === 'Enter') {
            if (!open) show();
            else if (active >= 0) choose(choices[active].pkg);
          } else return;
          event.preventDefault();
        }}
      />
      <button
        type="button" tabIndex={-1} disabled={disabled}
        aria-label={open ? '收起应用列表' : '展开应用列表'}
        onMouseDown={event => event.preventDefault()}
        onClick={() => {
          if (open) setSearch(null);
          else { input.current?.focus(); show(); }
        }}
      >
        <svg width="14" height="14" viewBox="0 0 16 16" aria-hidden="true">
          <path d="m3 6 5 5 5-5" stroke="currentColor" strokeWidth="1.6" fill="none" />
        </svg>
      </button>
      {open && (
        <div className="app-options" onMouseDown={event => event.preventDefault()}>
          <div role="status">
            {!choices.length && '未找到匹配应用。'}
            {packageName ? (choices.length ? '当前目标：' : '目标未变：') + packageName : '尚未选择应用'}
          </div>
          <div role="listbox" id={listId} aria-label="运行中的应用">
            {choices.map(({ pkg, text }, i) => (
              <div key={pkg} id={listId + '-' + i} role="option" aria-selected={pkg === packageName}
                className={active === i ? 'highlight' : undefined}
                onClick={() => choose(pkg)}>
                {text}
              </div>
            ))}
          </div>
        </div>
      )}
    </div>
  );
}

import { useState } from 'react';
import type { ReactNode } from 'react';
import { interfaceMetric, interfaceName, networkDetail, networkLinks } from './network-display';

export function NetworkChoices({available, shown, active, choice}: {
  available: string[];
  shown: string[];
  active: string[];
  choice: (id: string) => ReactNode;
}) {
  const [all, setAll] = useState(false);
  const [query, setQuery] = useState('');
  const links = networkLinks.filter(id => available.includes(id));
  const raw = available.filter(interfaceMetric);
  if (!links.length && !raw.length) return null;
  const interfaces = new Set(raw.map(interfaceName));
  const busy = new Set(active.filter(interfaceMetric).map(interfaceName));
  const pinned = new Set(shown.filter(interfaceMetric).map(interfaceName));
  const search = query.trim().toLowerCase();
  const visible = raw.filter(id => {
    const name = interfaceName(id);
    return all ? name.toLowerCase().includes(search) : busy.has(name) || pinned.has(name);
  });
  const count = shown.filter(networkDetail).length;
  return (
    <details className="network-choices">
      <summary>网络明细{count > 0 && ` · 已选 ${count} 项`}</summary>
      <p>整机收发仅汇总可识别的 Wi-Fi、移动网络和以太网。虚拟接口可单独查看。</p>
      {links.map(choice)}
      {!!raw.length && <>
        <div className="network-interface-head">
          <span>有流量的接口 · {[...interfaces].filter(name => busy.has(name)).length}/{interfaces.size}</span>
          <button type="button" aria-expanded={all} onClick={() => setAll(!all)}>
            {all ? '收起全部' : '全部接口'}
          </button>
        </div>
        {all && <input type="search" placeholder="搜索接口，含零流量接口" aria-label="搜索网络接口"
          value={query} onChange={e => setQuery(e.target.value)} />}
        {visible.map(choice)}
        {!visible.length && <p>{all ? '没有匹配的接口' : '暂无流量，可在全部接口中选择。'}</p>}
      </>}
    </details>
  );
}

import { SearchField } from '../ui/SearchField';
import { Icon } from '../ui/icons';
import { MicroBadge } from '../ui/controls';
import { useEffect, useState } from 'react';
import type { Dispatch, SetStateAction } from 'react';
import type { CoreBridge } from '../bridge';
import { relativeMilliseconds } from '../protocol';
import type { RecordInfo } from '../protocol';
import type { AuxJob } from '../HistoryActions';
import { RecoverRecord } from '../SceneActions';
import { integrityNames } from '../constants';

export function integrityTone(integrity: string | undefined): string {
  if (integrity === 'complete') return 'complete';
  if (integrity === 'with_gaps' || integrity === 'gaps' || integrity === 'missing') return 'gaps';
  if (integrity === 'uncertain') return 'uncertain';
  if (integrity === 'partial_corruption') return 'corrupt';
  return 'unknown';
}

export function formatShortDuration(ms: number): string {
  const totalSec = Math.max(0, Math.floor(ms / 1000));
  const h = Math.floor(totalSec / 3600);
  const m = Math.floor((totalSec % 3600) / 60);
  const s = totalSec % 60;
  if (h > 0) return `${String(h).padStart(2, '0')}:${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
  return `${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
}

export function formatCreatedDate(utc?: string): string {
  if (!utc) return '日期未知';
  const d = new Date(utc);
  if (Number.isNaN(d.getTime())) return '日期未知';
  const pad = (n: number) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

export function HistorySidebar({
  core,
  records,
  selectedRecordId,
  historyFilter,
  setHistoryFilter,
  historyFrom,
  setHistoryFrom,
  historyTo,
  setHistoryTo,
  historyTag,
  setHistoryTag,
  historyIntegrity,
  setHistoryIntegrity,
  setComposing,
  historyTotal,
  historyLoading,
  historyLoadedOnce,
  historyError,
  hasActiveFilters,
  onClearFilters,
  onLoadMore,
  registerJob,
  refreshHistory,
  onSelectRecord,
  onReturnToLive,
  onCompareTwo,
}: {
  core: CoreBridge;
  records: RecordInfo[];
  selectedRecordId?: string;
  historyFilter: string;
  setHistoryFilter: Dispatch<SetStateAction<string>>;
  historyFrom: string;
  setHistoryFrom: Dispatch<SetStateAction<string>>;
  historyTo: string;
  setHistoryTo: Dispatch<SetStateAction<string>>;
  historyTag: string;
  setHistoryTag: Dispatch<SetStateAction<string>>;
  historyIntegrity: string;
  setHistoryIntegrity: Dispatch<SetStateAction<string>>;
  setComposing: Dispatch<SetStateAction<boolean>>;
  historyTotal: number;
  historyLoading: boolean;
  historyLoadedOnce: boolean;
  historyError?: string | null;
  hasActiveFilters: boolean;
  onClearFilters: () => void;
  onLoadMore: () => void;
  registerJob: (id: string, type: AuxJob['type']) => Promise<void>;
  refreshHistory: () => Promise<void>;
  onSelectRecord: (id: string) => void;
  onReturnToLive: () => void;
  onCompareTwo: (a: RecordInfo, b: RecordInfo) => void;
}) {
  const [expanded, setExpanded] = useState(false);
  const filters = [
    { label: '创建日期起', value: historyFrom, clear: setHistoryFrom },
    { label: '创建日期止', value: historyTo, clear: setHistoryTo },
    { label: '标签', value: historyTag, clear: setHistoryTag },
    { label: '完整性', value: integrityNames[historyIntegrity] || historyIntegrity, clear: setHistoryIntegrity },
  ].filter(filter => filter.value);
  const [pickedIds, setPickedIds] = useState<string[]>([]);

  useEffect(() => {
    setPickedIds(old => old.every(id => records.some(r => r.id === id))
      ? old : old.filter(id => records.some(r => r.id === id)));
  }, [records]);

  const togglePick = (id: string) => {
    setPickedIds(old => {
      if (old.includes(id)) return old.filter(v => v !== id);
      if (old.length >= 2) return old;
      return [...old, id];
    });
  };

  const selectedPair = () => {
    if (pickedIds.length !== 2) return;
    const first = records.find(r => r.id === pickedIds[0]);
    const second = records.find(r => r.id === pickedIds[1]);
    if (!first || !second) return;
    let a = first;
    let b = second;
    if (first.created_at_utc && second.created_at_utc) {
      const t1 = Date.parse(first.created_at_utc);
      const t2 = Date.parse(second.created_at_utc);
      if (Number.isFinite(t1) && Number.isFinite(t2) && t1 > t2) {
        a = second;
        b = first;
      }
    }
    return {a, b};
  };
  const pair = selectedPair();
  const commitCompareTwo = () => {
    if (!pair || historyLoading || historyError) return;
    setPickedIds([]);
    onCompareTwo(pair.a, pair.b);
  };

  const failedRecords = records.filter(r => r.persistence === 'failed');
  const normalRecords = records.filter(r => r.persistence !== 'failed');

  return (
    <>
      <div className="history-toolbar">
        <div className="history-search-row">
          <SearchField
            aria-label="搜索测试记录"
            placeholder="名称、设备、应用、版本或记录标签"
            value={historyFilter}
            onCompositionStart={() => setComposing(true)}
            onCompositionEnd={() => setComposing(false)}
            onValue={setHistoryFilter}
          />
        </div>
      </div>
      <button type="button" className="filter-toggle" aria-expanded={expanded}
        onClick={() => setExpanded(!expanded)}>
        <Icon name="settings" />筛选{filters.length > 0 && ' · ' + filters.length}
      </button>
      {expanded ? (
      <div className="history-filters" role="group" aria-label="日期、标签与完整性">
        <label>
          创建日期起
          <input
            type="date"
            value={historyFrom}
            onChange={e => setHistoryFrom(e.target.value)}
          />
        </label>
        <label>
          创建日期止
          <input
            type="date"
            value={historyTo}
            onChange={e => setHistoryTo(e.target.value)}
          />
        </label>
        <label>
          标签筛选
          <input
            value={historyTag}
            onCompositionStart={() => setComposing(true)}
            onCompositionEnd={() => setComposing(false)}
            onChange={e => setHistoryTag(e.target.value)}
          />
        </label>
        <label>
          完整性
          <select
            value={historyIntegrity}
            onChange={e => setHistoryIntegrity(e.target.value)}
          >
            <option value="">全部</option>
            <option value="complete">完整</option>
            <option value="with_gaps">含缺失区间</option>
            <option value="uncertain">异常待确认</option>
            <option value="partial_corruption">部分损坏</option>
          </select>
        </label>
        {hasActiveFilters && records.length > 0 && <button type="button" onClick={onClearFilters}>清空筛选</button>}
      </div>
      ) : filters.length > 0 && <div className="filter-chips">
        {filters.map(({ label, value, clear }) => (
          <button type="button" key={label} aria-label={'移除' + label + '筛选'} onClick={() => clear('')}>
            {label}：{value}<Icon name="close" />
          </button>
        ))}
        {records.length > 0 && <button type="button" onClick={onClearFilters}>清空筛选</button>}
      </div>}
      {failedRecords.length > 0 && (
        <section className="recovery-group" aria-label="需要处理">
          <h4 className="recovery-group-title">需要处理（{failedRecords.length}）</h4>
          {failedRecords.map(r => (
            <RecoverRecord
              key={r.id}
              core={core}
              record={r}
              onJob={id => registerJob(id, 'maintenance')}
              onPreserved={refreshHistory}
            />
          ))}
        </section>
      )}

      {historyError ? (
        <p role="status">记录列表未能加载</p>
      ) : !historyLoadedOnce ? (
        <section className="panel history-skeleton" role="status" aria-live="polite">
          <p className="subtle">正在加载测试记录…</p>
          <div className="skeleton-row" />
          <div className="skeleton-row" />
          <div className="skeleton-row" />
        </section>
      ) : !records.length ? (
        hasActiveFilters ? (
          <section className="panel empty-state">
            <h3>未找到符合筛选条件的记录</h3>
            <button type="button" onClick={onClearFilters}>
              清空筛选
            </button>
          </section>
        ) : (
          <p className="subtle list-count">暂无测试记录</p>
        )
      ) : (
        <div
          className="record-list"
          onScroll={e => {
            const el = e.currentTarget;
            if (
              records.length < historyTotal &&
              !historyLoading &&
              el.scrollHeight - el.scrollTop - el.clientHeight < 60
            ) {
              onLoadMore();
            }
          }}
        >
          <div className="record-columns" aria-hidden="true">
            <span>记录名称</span><span/><span>设备 / 应用</span><span>版本</span><span>时长</span>
            <span>指标</span><span>测试时间</span><span>完整性</span>
          </div>
          {normalRecords.map(r => {
            const isEnded = r.lifecycle === undefined || r.lifecycle === 'ended';
            const durMs = Math.max(
              0,
              relativeMilliseconds(r.end_host_ns, r.actual_start_host_ns ?? '0') ?? 0,
            );
            const tone = integrityTone(r.integrity);
            const checked = pickedIds.includes(r.id);
            if (!isEnded) {
              return (
                <div key={r.id} className="record-row record-row-active">
                  <div>
                    <b className="ellipsis-text" title={r.name}>
                      {r.name}
                    </b>
                    <span className="ellipsis-text" title={r.target?.package}>
                      {r.target?.model} · {r.target?.package}
                    </span>
                    <small>进行中</small>
                  </div>
                  <button type="button" className="text-button" onClick={onReturnToLive}>
                    返回当前测试
                  </button>
                </div>
              );
            }
            return (
              <div key={r.id} className={'record-line' + (selectedRecordId === r.id ? ' chosen' : '')}>
                <input type="checkbox" checked={checked}
                  disabled={!checked && pickedIds.length >= 2}
                  aria-label={'选择对比 ' + r.name} onChange={() => togglePick(r.id)} />
                <button type="button" className="record-row" title={r.name} aria-pressed={selectedRecordId === r.id}
                  onClick={() => onSelectRecord(r.id)}>
                  <b className="ellipsis-text">{r.name}</b>
                  <span className="slot-tag">{pair?.a.id === r.id ? 'A' : pair?.b.id === r.id ? 'B' : ''}</span>
                  <span className="ellipsis-text" title={r.target?.package}>{r.target?.model} · {r.target?.package}</span>
                  <span className="ellipsis-text">v{r.target?.version_name || '未知'}</span>
                  <span>{formatShortDuration(durMs)}</span>
                  <span>{r.selected_metrics?.length || 0} 项</span>
                  <span>{formatCreatedDate(r.created_at_utc)}</span>
              <MicroBadge tone={tone}>{integrityNames[r.integrity] || '待确认'}</MicroBadge>
                </button>
              </div>
            );
          })}
        </div>
      )}

        <div className="compare-pick-bar">
          <span id="pick-help" className="sr-only">请勾选两条已结束的测试记录，等待列表加载完成。</span>
          <button type="button" className={pair ? 'primary' : ''} disabled={!pair || historyLoading || !!historyError}
            aria-describedby={!pair || historyLoading ? 'pick-help' : undefined}
            onClick={commitCompareTwo}><Icon name="compare" />比较所选 {pickedIds.length}/2</button>
        </div>

      {records.length < historyTotal ? (
        <div className="load-more-bar">
          <button type="button" aria-busy={historyLoading} disabled={historyLoading} onClick={onLoadMore}>
            {historyLoading
              ? '正在加载…'
              : `加载更多（已显示 ${records.length} / ${historyTotal} 条）`}
          </button>
        </div>
      ) : (
        historyTotal > 0 && <p className="subtle list-count">共 {historyTotal} 条记录</p>
      )}
    </>
  );
}

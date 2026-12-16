import { ModalDialog } from './ui/ModalDialog';
import { SearchField } from './ui/SearchField';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { CoreBridge } from './bridge';
import { errorText } from './bridge';
import type { TimeRange } from './workspace-model';

interface Attachment {
  id: string;
  kind: string;
  path: string;
  bytes: string;
  capture_start_host_ns?: string;
  capture_end_host_ns?: string;
}
interface Listing {
  enabled: boolean;
  config?: { screenshots: string; logs: string };
  files: Attachment[];
  events: { code: string; reason: string }[];
  total: number;
  next_offset: number;
}
interface LogRow {
  id: number;
  at_ms: number;
  level: string;
  tag: string;
  message: string;
  device_time: string;
  pid: string;
}

export function AttachmentPanel({
  core,
  recordId,
  tab,
  live,
  origin,
  range,
  onRange,
  onError,
}: {
  core: CoreBridge;
  recordId?: string;
  tab: 'shots' | 'logs';
  live: boolean;
  origin: string;
  range?: TimeRange;
  onRange: (v: TimeRange) => void;
  onError: (e: string) => void;
}) {
  const [listing, setListing] = useState<Listing | null>(null);
  const [offset, setOffset] = useState(0);
  const [preview, setPreview] = useState<{ index: number; src: string } | null>(null);
  const [previewLoading, setPreviewLoading] = useState(false);
  const [logs, setLogs] = useState<LogRow[]>([]);
  const [query, setQuery] = useState('');
  const [tag, setTag] = useState('');
  const [level, setLevel] = useState('');
  const [cursor, setCursor] = useState(0);
  const [next, setNext] = useState(0);
  const [more, setMore] = useState(false);
  const [pending, setPending] = useState(false);
  const errorRef = useRef(onError);
  errorRef.current = onError;
  const requestId = useRef(0);
  const previewIndex = useRef<HTMLSpanElement>(null);
  const [logsLoaded, setLogsLoaded] = useState(false);
  const triggerRef = useRef<HTMLButtonElement | null>(null);

  const screenshots = useMemo(
    () => listing?.files?.filter(f => f.kind === 'screenshot') ?? [],
    [listing],
  );

  useEffect(() => {
    setOffset(0);
    setCursor(0);
    setPreview(null);
    setListing(null);
    requestId.current++;
    setPreviewLoading(false);
    setMore(false);
    setLogsLoaded(false);
    setLogs([]);
  }, [recordId, tab]);

  useEffect(() => {
    if (!recordId) return;
    let alive = true;
    let loading = false;
    const load = async () => {
      if (loading) return;
      loading = true;
      try {
        const result = await core.command<Listing>('list_attachments', {
          record_id: recordId,
          offset,
          limit: 50,
          kind: tab === 'shots' ? 'screenshot' : 'device_log',
        });
        if (alive) setListing(result);
      } catch (e) {
        if (alive) errorRef.current(errorText(e));
      } finally {
        loading = false;
      }
    };
    void load();
    const timer = live ? setInterval(() => void load(), 3000) : undefined;
    return () => {
      alive = false;
      if (timer) clearInterval(timer);
    };
  }, [core, recordId, offset, live, tab]);

  useEffect(() => {
    if (tab !== 'logs' || !recordId) return;
    let alive = true;
    const timer = setTimeout(() => {
      setPending(true);
      void core
        .command<{ rows: LogRow[]; next_cursor: number; has_more: boolean }>('query_device_logs', {
          record_id: recordId,
          cursor,
          query,
          tag,
          level,
          ...range,
        })
        .then(r => {
          if (alive) {
            setLogsLoaded(true);
            setLogs(r.rows);
            setNext(r.next_cursor);
            setMore(r.has_more);
          }
        })
        .catch(e => {
          if (alive) errorRef.current(errorText(e));
        })
        .finally(() => {
          if (alive) setPending(false);
        });
    }, 200);
    return () => {
      alive = false;
      clearTimeout(timer);
    };
  }, [core, recordId, tab, cursor, query, tag, level, range?.from_ms, range?.to_ms]);

  const openPreviewAt = useCallback(
    async (index: number) => {
      if (!recordId || index < 0 || index >= screenshots.length) return;
      const request = ++requestId.current;
      setPreviewLoading(true);
      try {
        const src = await core.readScreenshot(recordId, screenshots[index].id);
        if (requestId.current === request) setPreview({ index, src });
      } catch (e) {
        errorRef.current(errorText(e));
      } finally {
        if (requestId.current === request) setPreviewLoading(false);
      }
    },
    [core, recordId, screenshots],
  );

  const closePreview = useCallback(() => {
    setPreview(null);
    requestId.current++;
    setPreviewLoading(false);
  }, []);

  useEffect(() => {
    if (!preview || previewLoading) return;
    // At the first/last image the paging button that had focus becomes disabled.
    if (document.activeElement === document.body || document.activeElement?.matches(':disabled'))
      previewIndex.current?.focus();
    const handleArrow = (e: KeyboardEvent) => {
      if (e.key === 'ArrowLeft') void openPreviewAt(preview.index - 1);
      if (e.key === 'ArrowRight') void openPreviewAt(preview.index + 1);
    };
    window.addEventListener('keydown', handleArrow);
    return () => window.removeEventListener('keydown', handleArrow);
  }, [preview, previewLoading, openPreviewAt]);

  const locating = (f: Attachment) => {
    if (!f.capture_start_host_ns) return;
    const a = Number((BigInt(f.capture_start_host_ns) - BigInt(origin)) / 1000n) / 1000;
    const b =
      Number((BigInt(f.capture_end_host_ns ?? f.capture_start_host_ns) - BigInt(origin)) / 1000n) /
      1000;
    onRange({ from_ms: Math.max(0, a), to_ms: Math.max(a + 1, b) });
  };

  return (
    <div className="attachment-panel">
      {!recordId ? (
        <p>选择一条记录或开始测试后查看附件。</p>
      ) : (
        <>
          {listing?.enabled === false && <p>本次未启用截图／设备日志，没有附件采集。</p>}
          {listing?.events
            ?.filter(e => (tab === 'shots' ? e.code.startsWith('screenshot') : e.code.startsWith('log')))
            .slice(-5)
            .map((e, i) => (
              <p className="subtle" key={i}>
                {e.reason || e.code}
              </p>
            ))}
          {tab === 'shots' ? (
            <>
              <div className="actions">
                <button type="button"
                  title="手动截图（快捷键 Shift+S）"
                  disabled={!live || !listing?.enabled || listing?.config?.screenshots === 'off'}
                  onClick={() =>
                    void core
                      .command('capture_screenshot', {}, { sessionId: recordId })
                      .catch(e => onError(errorText(e)))
                  }
                >
                  手动截图
                </button>
                <span className="subtle">截图仅近似定位到捕获时间区间。</span>
              </div>
              {listing?.total === 0 && (
                <p className="subtle">
                  {live ? '尚无截图，可手动捕获当前画面。' : '此记录没有截图。'}
                </p>
              )}
              <div className="screenshot-list">
                {screenshots.map((f, idx) => (
                  <div key={f.id}>
                    <b className="ellipsis-text" title={f.path}>
                      {f.capture_start_host_ns
                        ? `第 ${(Number((BigInt(f.capture_start_host_ns) - BigInt(origin)) / 1000000n) / 1000).toFixed(2)} 秒`
                        : '截图时间未知'}
                    </b>
                    <span>{(Number(f.bytes) / 1024 / 1024).toFixed(2)} MiB</span>
                    <button type="button" onClick={() => locating(f)}>定位曲线</button>
                    <button type="button"
                      aria-busy={previewLoading}
                      onClick={e => {
                        triggerRef.current = e.currentTarget;
                        void openPreviewAt(idx);
                      }}
                    >
                      查看截图
                    </button>
                  </div>
                ))}
              </div>
              {(listing?.total ?? 0) > 50 && (
                <div className="pagination">
                  <button type="button"
                    disabled={!offset}
                    onClick={() => setOffset(Math.max(0, offset - 50))}
                  >
                    上一页附件
                  </button>
                  <span>共 {listing?.total ?? 0} 个附件</span>
                  <button type="button"
                    disabled={!listing || listing.next_offset >= listing.total}
                    onClick={() => setOffset(listing!.next_offset)}
                  >
                    下一页附件
                  </button>
                </div>
              )}
              {preview && (
                <ModalDialog open label="截图预览" className="screenshot-dialog" anchorRef={triggerRef}
                  onOpenChange={closePreview}
                  heading={<span ref={previewIndex} tabIndex={-1} aria-live="polite">{preview.index + 1} / {screenshots.length}</span>}
                  tools={<>
                      <button
                        type="button"
                        aria-busy={previewLoading}
                        disabled={previewLoading || preview.index <= 0}
                        onClick={() => void openPreviewAt(preview.index - 1)}
                      >
                        上一张
                      </button>
                      <button
                        type="button"
                        aria-busy={previewLoading}
                        disabled={previewLoading || preview.index >= screenshots.length - 1}
                        onClick={() => void openPreviewAt(preview.index + 1)}
                      >
                        下一张
                      </button>
                  </>}>
                  <img src={preview.src} alt="本地真实设备截图" />
                </ModalDialog>
              )}
            </>
          ) : (
            <>
              <div className="log-filters">
                <label>
                  等级
                  <select
                    value={level}
                    onChange={e => {
                      setLevel(e.target.value);
                      setCursor(0);
                    }}
                  >
                    <option value="">全部</option>
                    {['V', 'D', 'I', 'W', 'E', 'F'].map(v => (
                      <option key={v}>{v}</option>
                    ))}
                  </select>
                </label>
                <label>
                  Tag
                  <input
                    value={tag}
                    onChange={e => {
                      setTag(e.target.value);
                      setCursor(0);
                    }}
                  />
                </label>
                <div>关键词
                  <SearchField aria-label="关键词" value={query} onValue={value => {
                    setQuery(value);
                    setCursor(0);
                  }} />
                </div>
              </div>
              <p className="subtle">日志随曲线选区筛选，时间位置仅供参考。</p>
              {pending && <p role="status">查询日志中…</p>}
              {!pending && logs.length === 0 && logsLoaded && <p className="subtle">
                {query || tag || level || range || cursor ? '当前筛选条件下没有匹配日志' : '此记录没有设备日志'}
              </p>}
              <div className="log-rows">
                {logs?.map(row => (
                  <button type="button"
                    key={row.id}
                    title={`设备时间 ${row.device_time} · PID ${row.pid}`}
                    onClick={() =>
                      onRange({ from_ms: Math.max(0, row.at_ms - 500), to_ms: row.at_ms + 500 })
                    }
                  >
                    <time>{(row.at_ms / 1000).toFixed(3)}s</time>
                    <b>
                      {row.level} {row.tag}
                    </b>
                    <span>{row.message}</span>
                  </button>
                ))}
              </div>
              {(cursor > 0 || more) && <div className="pagination">
                <button type="button" disabled={!cursor} onClick={() => setCursor(0)}>
                  返回日志起点
                </button>
                <button type="button" aria-busy={pending} disabled={!more || pending} onClick={() => setCursor(next)}>
                  后 200 条日志
                </button>
              </div>}
            </>
          )}
        </>
      )}
    </div>
  );
}

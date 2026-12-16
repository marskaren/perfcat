import { useEffect, useRef, useState } from 'react';
import type { CoreBridge } from './bridge';
import { errorText } from './bridge';

interface WirelessService {
  source?: 'mdns' | 'connected' | 'usb';
  name: string;
  endpoint: string;
  pairing: boolean;
  serial?: string;
  usb_serial?: string;
}

interface WirelessResult {
  message?: string;
  serial?: string;
  services?: WirelessService[];
  mdns_status?: 'available' | 'empty' | 'unavailable' | 'unknown';
}

function serviceAction(service: WirelessService) {
  if (service.source === 'connected') return '已连接 · 选用';
  if (service.source === 'usb') return '从 USB 切换';
  return service.pairing ? '配对' : '连接';
}

export function WirelessConnection({
  core,
  serial,
  usbOnline = false,
  disabled,
  onConnected,
  open,
  onOpenChange,
  hideSummary = false,
}: {
  core: CoreBridge;
  serial: string;
  usbOnline?: boolean;
  disabled: boolean;
  onConnected: (serial: string, usbSerial?: string) => void;
  open?: boolean;
  onOpenChange?: (next: boolean) => void;
  hideSummary?: boolean;
}) {
  const [mode, setMode] = useState('connect');
  const [endpoint, setEndpoint] = useState('');
  const [pairEndpoint, setPairEndpoint] = useState('');
  const [code, setCode] = useState('');
  const [operation, setOperation] = useState('');
  const [message, setMessage] = useState('');
  const [failed, setFailed] = useState(false);
  const [services, setServices] = useState<WirelessService[]>([]);
  const selection = useRef(0);
  const cancelled = useRef('');

  useEffect(() => {
    setServices([]);
    setMessage('');
    setCode('');
    setEndpoint(serial.includes(':') ? serial : '');
    setPairEndpoint('');
    return () => { ++selection.current; };
  }, [serial]);

  async function run(name: string, payload: Record<string, unknown> = {}) {
    const requestedSelection = selection.current;
    const operation_id = crypto.randomUUID();
    setOperation(operation_id);
    setFailed(false);
    setMessage(payload.usb_serial ? '正在核对 USB 设备并连接 Wi-Fi…' : '正在处理…');
    if (name === 'discover_wireless_devices') setServices([]);
    try {
      const r = await core.command<WirelessResult>(name, { ...payload, operation_id });
      if (requestedSelection !== selection.current || cancelled.current === operation_id) return;
      if (r.services) {
        setServices(r.services);
        const hint = r.services.length ? '请选择设备或服务地址' : '未发现设备，可手动输入手机显示的地址和端口';
        const notice = r.mdns_status === 'unavailable' ? 'ADB 的 mDNS 不可用。'
          : r.mdns_status === 'unknown' ? '无法确认 mDNS 状态。' : '';
        setMessage(notice + hint);
      } else setMessage(r.message ?? '操作完成');
      if (name === 'disconnect_device') setServices([]);
      if (name === 'connect_device' && r.serial) {
        setEndpoint(r.serial.includes(':') ? r.serial : '');
        setServices([]);
        onConnected(r.serial, typeof payload.usb_serial === 'string' ? payload.usb_serial : undefined);
      }
    } catch (e) {
      if (requestedSelection !== selection.current || cancelled.current === operation_id) return;
      setFailed(true);
      setMessage(errorText(e));
      if (payload.usb_serial) onOpenChange?.(true);
    } finally {
      setOperation('');
      if (name === 'pair_device') setCode('');
    }
  }

  function choose(service: WirelessService) {
    if (service.source === 'connected' && service.serial) {
      void run('connect_device', { connected_serial: service.serial });
    } else if (service.source === 'usb' && service.usb_serial) {
      void run('connect_device', { usb_serial: service.usb_serial });
    } else if (service.pairing) {
      setMode('pair');
      setCode('');
      setPairEndpoint(service.endpoint);
    } else {
      setMode('connect');
      setEndpoint(service.endpoint);
    }
  }

  const panel = (
    <details
      className={`wireless-connection ${hideSummary ? 'headless' : ''}`}
      open={open}
      onToggle={e => {
        if (onOpenChange) onOpenChange(e.currentTarget.open);
      }}
    >
      <summary>Wi-Fi 连接</summary>
      <p className="subtle">
        Android 11+ 请开启无线调试。首次连接如需配对，请使用手机上的六位配对码。
      </p>
      <fieldset disabled={disabled || !!operation}>
        <label>
          连接方式
          <select value={mode} onChange={e => setMode(e.target.value)}>
            <option value="connect">连接已配对 / 已授权设备</option>
            <option value="pair">Android 11+ 配对码</option>
            <option value="usb">通过 USB 开启 TCP</option>
          </select>
        </label>
        <button type="button" onClick={() => void run('discover_wireless_devices')}>
          发现无线设备
        </button>
        {services.map(s => (
          <button
            type="button"
            className="wireless-service"
            key={String(s.pairing) + (s.serial || s.endpoint)}
            onClick={() => choose(s)}
          >
            <strong>{serviceAction(s)}</strong>
            {' · '}{s.name || 'Android 设备'}
            <span>{s.endpoint || s.serial}</span>
          </button>
        ))}
        {mode === 'pair' && (
          <>
            <label>
              配对地址与端口
              <input
                value={pairEndpoint}
                onChange={e => setPairEndpoint(e.target.value)}
                placeholder="手机配对码页面的 IP:端口"
                autoComplete="off"
              />
            </label>
            <label>
              六位配对码
              <input
                type="password"
                inputMode="numeric"
                maxLength={6}
                autoComplete="off"
                value={code}
                onChange={e => setCode(e.target.value)}
              />
            </label>
            <button
              type="button"
              disabled={!pairEndpoint || code.length !== 6}
              onClick={() => void run('pair_device', { endpoint: pairEndpoint, pairing_code: code })}
            >
              配对
            </button>
            <p className="subtle">配对后，请使用无线调试主页面的连接端口；两个端口通常不同。</p>
          </>
        )}
        {mode === 'usb' && (
          <>
            <p className="subtle">先在上方选择已授权的 USB 设备，再开启 TCP 调试。</p>
            <button
              type="button"
              disabled={!usbOnline}
              onClick={() => void run('enable_wireless_tcp', { serial, port: 5555 })}
            >
              为所选 USB 设备开启 TCP
            </button>
          </>
        )}
        <label>
          连接地址与端口
          <input
            value={endpoint}
            onChange={e => setEndpoint(e.target.value)}
            placeholder="例如 192.168.1.10:5555"
            autoComplete="off"
          />
        </label>
        <div className="actions">
          <button
            type="button"
            disabled={!endpoint}
            onClick={() => void run('connect_device', { endpoint })}
          >
            连接 Wi-Fi
          </button>
          <button
            type="button"
            disabled={!endpoint}
            onClick={() => void run('disconnect_device', { endpoint })}
          >
            断开此连接
          </button>
        </div>
      </fieldset>
    </details>
  );

  return (
    <>
      {usbOnline && (
        <button
          className="usb-wifi-switch"
          type="button"
          disabled={disabled || !!operation}
          onClick={() => void run('connect_device', { usb_serial: serial })}
        >
          一键切换 Wi-Fi
        </button>
      )}
      {panel}
      {operation && (
        <button
          type="button"
          onClick={() => {
            cancelled.current = operation;
            setMessage('已请求取消无线操作');
            void core
              .command('cancel_wireless', { operation_id: operation })
              .catch(e => setMessage(errorText(e)));
          }}
        >
          取消无线操作
        </button>
      )}
      {message && <p className="wireless-feedback" role={failed ? 'alert' : 'status'}>{message}</p>}
    </>
  );
}

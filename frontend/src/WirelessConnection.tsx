import { useState } from 'react';
import type { CoreBridge } from './bridge';
import { errorText } from './bridge';

export function WirelessConnection({
  core,
  serial,
  disabled,
  onConnected,
  open,
  onOpenChange,
  hideSummary = false,
}: {
  core: CoreBridge;
  serial: string;
  disabled: boolean;
  onConnected: (serial: string) => void;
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
  const [services, setServices] = useState<{ name: string; endpoint: string; pairing: boolean }[]>([]);

  async function run(name: string, payload: Record<string, unknown> = {}) {
    const operation_id = crypto.randomUUID();
    setOperation(operation_id);
    setFailed(false);
    setMessage('正在处理…');
    try {
      const r = await core.command<{ message?: string; serial?: string; services?: typeof services }>(
        name,
        { ...payload, operation_id },
      );
      if (r.services) {
        setServices(r.services);
        setMessage(
          r.services.length ? '选择手机对应的服务地址' : '未发现服务，可输入手机显示的地址和端口',
        );
      } else setMessage(r.message ?? '操作完成');
      if (name === 'connect_device' && r.serial) onConnected(r.serial);
    } catch (e) {
      setFailed(true);
      setMessage(errorText(e));
    } finally {
      setOperation('');
      if (name === 'pair_device') setCode('');
    }
  }

  return (
    <details
      className={`wireless-connection ${hideSummary ? 'headless' : ''}`}
      open={open}
      onToggle={e => {
        if (onOpenChange) onOpenChange(e.currentTarget.open);
      }}
    >
      <summary>Wi-Fi 连接</summary>
      <p className="subtle">
        手机与电脑连接同一网络。Android 11+ 可使用无线调试配对；已连接 USB 时也可先开启 TCP 调试。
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
        {services.map((s, i) => (
          <button
            type="button"
            key={`${s.endpoint}-${i}`}
            onClick={() => (s.pairing ? setPairEndpoint(s.endpoint) : setEndpoint(s.endpoint))}
          >
            {s.pairing ? '配对' : '连接'} · {s.name} · {s.endpoint}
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
              disabled={!serial || serial.includes(':')}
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
      {operation && (
        <button
          type="button"
          onClick={() =>
            void core
              .command('cancel_wireless', { operation_id: operation })
              .catch(e => setMessage(errorText(e)))
          }
        >
          取消无线操作
        </button>
      )}
      {message && <p role={failed ? 'alert' : 'status'}>{message}</p>}
    </details>
  );
}

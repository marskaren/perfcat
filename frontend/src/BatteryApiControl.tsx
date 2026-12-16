import { useState } from 'react';
import { errorText, type CoreBridge } from './bridge';

export function BatteryApiControl({
  core,
  serial,
  disabled,
}: {
  core: CoreBridge;
  serial: string;
  disabled: boolean;
}) {
  const [pending, setPending] = useState(false);
  const [message, setMessage] = useState('');
  async function run(install: boolean) {
    setPending(true);
    try {
      const result = await core.command<{ message?: string }>(
        install ? 'install_battery_api' : 'battery_api_status',
        { serial, operation_id: crypto.randomUUID() },
      );
      setMessage(result.message ?? '检查完成');
    } catch (error) {
      setMessage(errorText(error));
    } finally {
      setPending(false);
    }
  }
  return (
    <fieldset id="battery-api-control" className="battery-api-control" disabled={disabled || pending}>
      <legend>可选电池辅助 APK</legend>
      <div className="actions">
        <button type="button" aria-busy={pending} onClick={() => void run(false)}>
          检查辅助 APK
        </button>
        <button type="button" aria-busy={pending} onClick={() => void run(true)}>
          安装 / 更新辅助 APK
        </button>
      </div>
      {message && <p role="status">{message}</p>}
    </fieldset>
  );
}

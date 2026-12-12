import { useCallback, useState, useEffect, useRef } from 'react';
import type { CoreBridge } from '../bridge';
import { UIStartTiming, type StartTiming } from '../start-timing';
export function useStartOperation(core: CoreBridge) {
  const s = core.getState().snapshot;
  const [pendingStart, setPendingStart] = useState<string | null>(null);
  const pendingStartRef = useRef<string | null>(null);

  const startTiming = useRef<UIStartTiming | null>(null);
  if (!startTiming.current) startTiming.current = new UIStartTiming();
  const logStartTiming = useCallback(
    (timing: StartTiming) => {
      void core.recordStartTiming(timing).catch(() => {});
    },
    [core],
  );
  useEffect(() => {
    for (const timing of startTiming.current!.observeAll(s)) logStartTiming(timing);
  }, [s, logStartTiming]);

  return { pendingStart, setPendingStart, pendingStartRef, startTiming, logStartTiming };
}

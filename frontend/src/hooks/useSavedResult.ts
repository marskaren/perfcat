import { useEffect, useState } from 'react';
import { errorText } from '../bridge';

export function useSavedResult(
  id: string | undefined,
  loadedId: string | undefined,
  connected: boolean,
  open: (id: string) => Promise<void>,
) {
  const [failure, setFailure] = useState<{ id: string; message: string }>();
  const [attempt, setAttempt] = useState(0);
  const waiting = !!id && id !== loadedId;
  useEffect(() => {
    if (!waiting || !id || !connected) return;
    let alive = true;
    setFailure(undefined);
    void open(id).catch(e => {
      if (alive) setFailure({ id, message: errorText(e) });
    });
    return () => { alive = false; };
  }, [id, waiting, connected, open, attempt]);
  return {
    waiting,
    error: failure && failure.id === id ? failure.message : undefined,
    retry: () => setAttempt(n => n + 1),
  };
}

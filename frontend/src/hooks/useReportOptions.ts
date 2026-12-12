import { useState, useRef } from 'react';
import type { ExportSelection } from '../ReportSelection';
export function useReportOptions() {
  const [includeShots, setIncludeShots] = useState(true);
  const [includeLogs, setIncludeLogs] = useState('full');
  const [exportSelection, setExportSelection] = useState<ExportSelection>({
    enabled: false,
    selectedOnly: false,
  });
  const [showExport, setShowExport] = useState(false);
  const [savedMessage, setSavedMessage] = useState('');
  const exportTriggerRef = useRef<HTMLElement | null>(null);
  const submitting = useRef(false);
  const [exportPending, setExportPending] = useState(false);
  const submitOnce = async (action: () => Promise<void>) => {
    if (submitting.current) return;
    submitting.current = true;
    setExportPending(true);
    setSavedMessage('');
    try {
      await action();
    } finally {
      submitting.current = false;
      setExportPending(false);
    }
  };
  return {
    submitOnce,
    exportPending,
    includeShots,
    setIncludeShots,
    includeLogs,
    setIncludeLogs,
    exportSelection,
    setExportSelection,
    showExport,
    setShowExport,
    savedMessage,
    setSavedMessage,
    exportTriggerRef,
  };
}

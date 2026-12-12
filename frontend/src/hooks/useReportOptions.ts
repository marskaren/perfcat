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
  return {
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

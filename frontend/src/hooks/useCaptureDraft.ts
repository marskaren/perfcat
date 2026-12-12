import { useCallback, useState } from 'react';
import { framePreset, names } from '../constants';
import { preference, savePreference } from '../workspace-model';
import { attachmentsOff, type AttachmentOptions } from '../AttachmentSettings';
import type { ThresholdRule } from '../ThresholdSettings';
import type { Conditions } from '../SceneActions';
export function useCaptureDraft() {
  const [selected, setSelectedState] = useState<string[]>(() => {
    const saved = preference<string[] | null>('selected-metrics', null);
    if (!Array.isArray(saved)) return framePreset;
    const valid = saved.filter((id) => typeof id === 'string' && Object.hasOwn(names, id));
    return valid.length > 0 ? valid : framePreset;
  });
  const setSelected: typeof setSelectedState = useCallback((next) => {
    setSelectedState((old) => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('selected-metrics', value);
      return value;
    });
  }, []);
  const [strictStart, setStrictStartState] = useState<boolean>(() => preference<boolean>('strict-start', false));
  const setStrictStart: typeof setStrictStartState = useCallback((next) => {
    setStrictStartState((old) => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('strict-start', value);
      return value;
    });
  }, []);
  const [attachmentOptions, setAttachmentOptionsState] = useState<AttachmentOptions>(() => {
    const saved = preference<AttachmentOptions | null>('attachment-options', null);
    if (
      saved &&
      ['off', 'manual', 'periodic'].includes(saved.screenshots) &&
      ['off', 'target', 'device'].includes(saved.logs)
    ) {
      return {
        screenshots: saved.screenshots,
        logs: saved.logs,
        screenshot_period_seconds: [2, 5, 10].includes(saved.screenshot_period_seconds)
          ? saved.screenshot_period_seconds
          : 5,
      };
    }
    return attachmentsOff;
  });
  const setAttachmentOptions: typeof setAttachmentOptionsState = useCallback((next) => {
    setAttachmentOptionsState((old) => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('attachment-options', value);
      return value;
    });
  }, []);

  const [testName, setTestName] = useState('');
  const [targetFps, setTargetFps] = useState('');
  const [expectation, setExpectation] = useState('unknown');
  const [changeConditions, setChangeConditions] = useState(false);
  const [nextConditions, setNextConditions] = useState<Conditions>({
    target_fps: null,
    update_expectation: 'unknown',
  });
  const [samplePeriod, setSamplePeriodState] = useState<number>(() => {
    const saved = preference<number>('sample-period-ms', 1000);
    return [500, 1000, 2000].includes(saved) ? saved : 1000;
  });
  const setSamplePeriod: typeof setSamplePeriodState = useCallback((next) => {
    setSamplePeriodState((old) => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('sample-period-ms', value);
      return value;
    });
  }, []);

  const [fpsLow, setFpsLow] = useState(() => preference('fps-low', 55));
  const [shortcutsEnabled, setShortcutsEnabledState] = useState(() =>
    preference('capture-shortcuts-enabled', true),
  );
  const setShortcutsEnabled = useCallback((enabled: boolean) => {
    setShortcutsEnabledState(enabled);
    savePreference('capture-shortcuts-enabled', enabled);
  }, []);
  const [thresholdRules, setThresholdRules] = useState<ThresholdRule[]>(() =>
    preference('absolute-thresholds', []),
  );
  const [templateName, setTemplateName] = useState('');
  const [templates, setTemplates] = useState<Record<string, string[]>>(() => preference('capture-templates', {}));

  return {
    selected,
    setSelected,
    strictStart,
    setStrictStart,
    attachmentOptions,
    setAttachmentOptions,
    testName,
    setTestName,
    targetFps,
    setTargetFps,
    expectation,
    setExpectation,
    changeConditions,
    setChangeConditions,
    nextConditions,
    setNextConditions,
    samplePeriod,
    setSamplePeriod,
    fpsLow,
    setFpsLow,
    shortcutsEnabled,
    setShortcutsEnabled,
    thresholdRules,
    setThresholdRules,
    templateName,
    setTemplateName,
    templates,
    setTemplates,
  };
}

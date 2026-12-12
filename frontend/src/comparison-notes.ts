export const conditionNames: Record<string,string> = {
  system_build:'系统版本', gpu_driver:'GPU 驱动', render_api:'渲染接口',
  quality:'画质', resolution:'分辨率', operation_path:'操作路径',
  scene_id:'场景身份', screen_on:'屏幕点亮', target_fps:'目标帧率', update_expectation:'画面更新预期',
  foreground:'前台状态', network:'网络', charging:'充电状态',
};

// Display only. Levels, thresholds and raw export reasons remain owned by Core.
export function comparisonNotes(rows: readonly {reason?:string}[]) {
  const reasons = rows.map(row => (row.reason ?? '').split('；').filter(Boolean));
  const shared = rows.length < 2 ? [] : reasons[0].filter(part => reasons.every(list => list.includes(part)));
  const display = (parts: string[]) => parts.map(part =>
    part.replace(/^([a-z_]+)未知$/, (text,key:string) => conditionNames[key] ? conditionNames[key]+'未知' : text)
  ).join('；');
  return { shared:display(shared), individual:reasons.map(list=>display(list.filter(part=>!shared.includes(part)))) };
}

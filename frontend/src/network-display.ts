// Values (including totals and radio breakdowns) are computed only by Core.
export const networkTotals = ['system_network.download', 'system_network.upload'];
export const networkLinks = [
  'system_network.wifi_download', 'system_network.wifi_upload',
  'system_network.mobile_download', 'system_network.mobile_upload',
];
export const networkDetail = (id: string) => id.startsWith('system_network.') && !networkTotals.includes(id);
export const interfaceMetric = (id: string) => networkDetail(id) && !networkLinks.includes(id);
export const interfaceName = (id: string) => id.slice('system_network.'.length).replace(/\.(rx|tx)$/, '');

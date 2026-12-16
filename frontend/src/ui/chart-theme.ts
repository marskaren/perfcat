// Canvas drawing cannot consume custom properties. Keep the order stable across view changes.
export const chartPalette = ['#5c94fa', '#ad8fff', '#52d1eb', '#4cdb90'];

export const chartTooltip = {
  backgroundColor: 'rgba(18, 23, 36, 0.94)',
  borderColor: '#30394F',
  textStyle: {color: '#F5F7FF'},
  extraCssText: 'border-radius:10px;box-shadow:0 12px 32px rgba(1,6,21,0.55);',
};

export function areaStyle(color: string) {
  return {opacity: 1, color: {
    type: 'linear', x: 0, y: 0, x2: 0, y2: 1,
    colorStops: [{offset: 0, color: color + '24'}, {offset: 1, color: color + '00'}],
  }};
}

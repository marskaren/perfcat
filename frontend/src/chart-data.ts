export type Point = { seconds: number; values: Record<string, number | null> };

// Collectors have different cadences. An absent metric belongs to another
// collector's batch; only an explicit null denotes a gap in this series.
export function metricSeries(points: Point[], id: string): [number, number | null][] {
  return points.filter(p => Object.hasOwn(p.values, id)).map(p => [p.seconds, p.values[id]]);
}

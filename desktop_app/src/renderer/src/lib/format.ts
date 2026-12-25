/** The text report prints two decimals and `N/A` for a zero denominator. */
export function percent(value: number | null | undefined): string {
  return value === null || value === undefined ? 'N/A' : `${value.toFixed(2)}%`
}

export function count(value: number): string {
  return value.toLocaleString('en-US')
}

export function seconds(value: number): string {
  return value < 0.01 ? '<0.01 s' : `${value.toFixed(2)} s`
}

export function basename(path: string): string {
  return path.split(/[\\/]/).pop() ?? path
}

/** Coverage bands used to colour the headline metrics. */
export function band(value: number | null | undefined): 'good' | 'warn' | 'bad' | '' {
  if (value === null || value === undefined) return ''
  if (value >= 99) return 'good'
  if (value >= 90) return 'warn'
  return 'bad'
}

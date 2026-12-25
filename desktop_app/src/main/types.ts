// Mirrors schema/fatag-report.schema.json. The JSON companion is checked
// against that schema and against the text report by scripts/check_report_json.py,
// so these shapes are a stable contract rather than a guess at the tool's output.

export interface Bucket {
  detected: number
  total: number
  percent: number | null
}

export interface ReportJson {
  circuit: {
    netlist: string
    date: string
    primary_inputs: number
    primary_outputs: number
    gates: number
    nets: number
    lines: number
    levels_max_depth: number
    gate_types: Record<string, number>
  }
  faults: {
    uncollapsed: number
    uncollapsed_sa0: number
    uncollapsed_sa1: number
    collapsed: number
    collapsed_sa0: number
    collapsed_sa1: number
    collapsing_method: string
    evaluated_list: string
  }
  atpg: {
    algorithm: string
    seed: number
    fault_order?: string
    backtrack_limit: number
    time_limit_seconds: number
    patterns_before_compaction: number
    patterns_after_compaction: number
    detected: number
    undetectable: number
    aborted: number
    cpu_seconds: number
    decisions?: number
    backtracks?: number
    budget_exhausted?: boolean
  }
  coverage: {
    fc: number | null
    tc: number | null
    ae: number | null
    sa0: number | null
    sa1: number | null
    by_driver_type: Record<string, Bucket>
    by_level: Record<string, Bucket>
  }
  detection_table: Array<{
    fault_id: string
    line: string
    type: 'SA0' | 'SA1'
    status: 'Detected' | 'Undetectable' | 'Aborted'
    detecting_vectors: string[]
    search?: {
      attempted: boolean
      status: string
      decisions: number
      backtracks: number
      sat_conflicts?: number
      termination_reason: string
    }
  }>
  vectors: Array<{ id: string; bits: string }>
}

export interface RunConfig {
  mode: 'atpg' | 'faultsim'
  algorithm: 'podem' | 'fan' | 'd' | 'sat'
  collapse: 'equiv' | 'none' | 'dominance' | 'both'
  fill: 'random' | 'zero'
  seed: number
  backtrackLimit: number
  timeLimitSeconds: number
  noDrop: boolean
  satFallback: boolean
  simAlgorithm: 'sppf' | 'ppsf' | 'serial'
}

/** A parser diagnostic, decomposed from the tool's single stderr line. */
export interface ToolError {
  code: string // E01..E10, or E00 for usage and I/O errors
  line: number
  message: string
  raw: string
  exitCode: number
}

export interface RunSuccess {
  ok: true
  report: ReportJson
  text: string
  command: string
  wallSeconds: number
  warnings: string[]
}

export interface RunFailure {
  ok: false
  error: ToolError
  command: string
}

export type RunResult = RunSuccess | RunFailure

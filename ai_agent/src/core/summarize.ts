import type { ReportEntry } from './workspace.js'
import type { ReportJson } from './types.js'

/**
 * Report JSON is far too large to hand to a model: c432 is ~49k tokens and
 * c7552 is ~704k. Every tool result therefore goes through this module, which
 * returns fixed-size summaries plus a handle. Bulk data stays on disk and is
 * reached through `query_report` or the `fatag://` resources, a slice at a time.
 */

export const DEFAULT_ROW_LIMIT = 50
export const MAX_ROW_LIMIT = 400

function pct(value: number | null): string {
  return value === null ? 'N/A' : `${value.toFixed(2)}%`
}

export function circuitSummary(report: ReportJson): Record<string, unknown> {
  return {
    primary_inputs: report.circuit.primary_inputs,
    primary_outputs: report.circuit.primary_outputs,
    gates: report.circuit.gates,
    nets: report.circuit.nets,
    lines: report.circuit.lines,
    max_depth: report.circuit.levels_max_depth,
    gate_types: report.circuit.gate_types
  }
}

/**
 * Observations the model should mention rather than discover by querying. The
 * advice differs by mode: fault simulation performs no search, so a fault it
 * fails to detect is simply not covered by the given patterns -- telling the
 * model to raise the backtrack limit there would be nonsense.
 */
function notes(entry: ReportEntry): string[] {
  const out: string[] = []
  const { atpg, coverage } = entry.report
  const grading = entry.config.mode === 'faultsim'

  if (atpg.aborted > 0)
    out.push(
      grading
        ? `${atpg.aborted} fault(s) were not detected by the supplied patterns. Fault simulation ` +
            'only grades a test set, so these are gaps in that set, not search failures: ' +
            'generate patterns for them with ATPG to close the gap.'
        : `${atpg.aborted} fault(s) aborted: the search gave up before proving them either way. ` +
            'Raising the backtrack limit or enabling the SAT fallback usually resolves these.'
    )
  if (atpg.budget_exhausted)
    out.push('The run hit its time limit, so the numbers are a lower bound on what is achievable.')
  if (atpg.undetectable > 0)
    out.push(
      `${atpg.undetectable} fault(s) were proven undetectable (redundant); they are excluded from ` +
        'test coverage but counted in fault coverage.'
    )
  if (!grading && coverage.tc !== null && coverage.tc < 100 && atpg.aborted === 0)
    out.push('Test coverage is below 100% with no aborts, so some faults were never attempted.')
  if (grading)
    out.push(
      'These figures grade an existing test set. Redundancy cannot be proven by simulation, so ' +
        'the undetectable count is zero here by construction.'
    )
  for (const warning of entry.warnings) out.push(warning.replace(/^WARNING:\s*/, 'Engine warning: '))
  return out
}

export function runSummary(entry: ReportEntry, vectorsPath?: string): Record<string, unknown> {
  const { report, config } = entry
  const preview = report.vectors.slice(0, 5).map((v) => v.bits)
  return {
    report_handle: entry.handle,
    netlist: report.circuit.netlist,
    mode: config.mode,
    algorithm:
      config.mode === 'faultsim'
        ? `fault simulation (${config.simAlgorithm.toUpperCase()})`
        : `${report.atpg.algorithm}${config.satFallback ? ' with SAT fallback' : ''}`,
    seed: report.atpg.seed,
    circuit: circuitSummary(report),
    faults: {
      uncollapsed: report.faults.uncollapsed,
      collapsed: report.faults.collapsed,
      collapsing_method: report.faults.collapsing_method
    },
    results: {
      detected: report.atpg.detected,
      undetectable: report.atpg.undetectable,
      aborted: report.atpg.aborted
    },
    coverage: {
      fault_coverage: pct(report.coverage.fc),
      test_coverage: pct(report.coverage.tc),
      atpg_effectiveness: pct(report.coverage.ae),
      sa0: pct(report.coverage.sa0),
      sa1: pct(report.coverage.sa1)
    },
    patterns: {
      before_compaction: report.atpg.patterns_before_compaction,
      after_compaction: report.atpg.patterns_after_compaction
    },
    cpu_seconds: report.atpg.cpu_seconds,
    wall_seconds: Number(entry.wallSeconds.toFixed(3)),
    search_effort:
      report.atpg.decisions === undefined
        ? undefined
        : { decisions: report.atpg.decisions, backtracks: report.atpg.backtracks },
    vectors_file: vectorsPath,
    vector_count: report.vectors.length,
    vector_preview: preview,
    notes: notes(entry),
    hint:
      'Bulk data was withheld. Use query_report with this report_handle to inspect the ' +
      'detection table, per-level coverage or the full text report.'
  }
}

/** A single row of the algorithm comparison table. */
export function compareRow(entry: ReportEntry): Record<string, unknown> {
  const { report } = entry
  return {
    algorithm: report.atpg.algorithm,
    detected: report.atpg.detected,
    undetectable: report.atpg.undetectable,
    aborted: report.atpg.aborted,
    fault_coverage: pct(report.coverage.fc),
    test_coverage: pct(report.coverage.tc),
    atpg_effectiveness: pct(report.coverage.ae),
    patterns: report.atpg.patterns_after_compaction,
    cpu_seconds: report.atpg.cpu_seconds,
    report_handle: entry.handle
  }
}

export type Section =
  | 'summary'
  | 'undetectable'
  | 'aborted'
  | 'detected'
  | 'fault'
  | 'levels'
  | 'drivers'
  | 'vectors'
  | 'text'

export interface QueryOptions {
  limit?: number
  offset?: number
  /** Required by the `fault` section: a fault id or a line name. */
  match?: string
}

interface Page<T> {
  section: Section
  total: number
  offset: number
  returned: number
  truncated: boolean
  rows: T[]
  more?: string
}

function page<T>(section: Section, all: T[], options: QueryOptions): Page<T> {
  const offset = Math.max(0, options.offset ?? 0)
  const limit = Math.min(MAX_ROW_LIMIT, Math.max(1, options.limit ?? DEFAULT_ROW_LIMIT))
  const rows = all.slice(offset, offset + limit)
  const truncated = offset + rows.length < all.length
  return {
    section,
    total: all.length,
    offset,
    returned: rows.length,
    truncated,
    rows,
    more: truncated
      ? `${all.length - offset - rows.length} more row(s); call again with offset ${offset + rows.length}`
      : undefined
  }
}

function faultRow(row: ReportJson['detection_table'][number]): Record<string, unknown> {
  return {
    fault_id: row.fault_id,
    line: row.line,
    type: row.type,
    status: row.status,
    detecting_vectors: row.detecting_vectors.slice(0, 3),
    termination_reason: row.search?.termination_reason
  }
}

export function querySection(
  entry: ReportEntry,
  section: Section,
  options: QueryOptions = {}
): object {
  const { report } = entry
  switch (section) {
    case 'summary':
      return runSummary(entry, entry.vectorsPath)

    case 'undetectable':
    case 'aborted':
    case 'detected': {
      const wanted =
        section === 'undetectable' ? 'Undetectable' : section === 'aborted' ? 'Aborted' : 'Detected'
      return page(section, report.detection_table.filter((r) => r.status === wanted).map(faultRow), options)
    }

    case 'fault': {
      const needle = (options.match ?? '').trim().toLowerCase()
      if (!needle) throw new Error("the 'fault' section needs a `match` value (a fault id or line name)")
      const hits = report.detection_table.filter(
        (r) => r.fault_id.toLowerCase() === needle || r.line.toLowerCase() === needle
      )
      // Full detail for an exact hit: this is the one place the whole row is useful.
      return { section, total: hits.length, rows: hits.slice(0, 20) }
    }

    case 'levels':
      return { section, rows: report.coverage.by_level }

    case 'drivers':
      return { section, rows: report.coverage.by_driver_type }

    case 'vectors':
      return page(section, report.vectors.map((v) => `${v.id}: ${v.bits}`), options)

    case 'text': {
      const lines = entry.text.split('\n')
      return page(section, lines, { ...options, limit: Math.min(options.limit ?? 120, 400) })
    }
  }
}

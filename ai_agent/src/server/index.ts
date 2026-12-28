#!/usr/bin/env node
import { McpServer } from '@modelcontextprotocol/sdk/server/mcp.js'
import { StdioServerTransport } from '@modelcontextprotocol/sdk/server/stdio.js'
import { readFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { z } from 'zod'

import { locateTool, runTool } from '../core/fatag.js'
import { DEFAULT_CONFIG, type Algorithm, type RunConfig } from '../core/types.js'
import { Workspace, type ReportEntry } from '../core/workspace.js'
import {
  DEFAULT_ROW_LIMIT,
  MAX_ROW_LIMIT,
  compareRow,
  querySection,
  runSummary,
  type Section
} from '../core/summarize.js'

/**
 * Caps on anything the model can turn into machine time. The engine's own
 * defaults are far lower, but a model asked to "be thorough" will happily
 * request a ten-minute run, so the ceiling is enforced here rather than trusted.
 */
const LIMITS = {
  timeLimitSeconds: 120,
  backtrackLimit: 100_000,
  algorithms: 4,
  /** Wall-clock kill switch, above the engine's own --time-limit. */
  killAfterSeconds: 180
}

const workspaceRoot =
  process.env.FATAG_WORKSPACE ?? join(tmpdir(), 'fatag-mcp-workspace')
const benchmarkRoots = (process.env.FATAG_BENCHMARKS ?? '')
  .split(':')
  .map((entry) => entry.trim())
  .filter(Boolean)

const workspace = new Workspace(workspaceRoot, benchmarkRoots)

function requireBinary(): string {
  const binary = locateTool({ override: process.env.FATAG_BINARY })
  if (!binary)
    throw new Error(
      'the fata-g executable could not be found. Set FATAG_BINARY to its full path, or build ' +
        'it with `cmake --build --preset linux-release`.'
    )
  return binary
}

/** Clamp model-supplied knobs into the permitted range. */
function configFrom(overrides: Partial<RunConfig>): RunConfig {
  const merged = { ...DEFAULT_CONFIG, ...overrides }
  return {
    ...merged,
    seed: Math.max(0, Math.trunc(merged.seed)),
    backtrackLimit: Math.min(LIMITS.backtrackLimit, Math.max(1, Math.trunc(merged.backtrackLimit))),
    timeLimitSeconds: Math.min(LIMITS.timeLimitSeconds, Math.max(1, merged.timeLimitSeconds))
  }
}

async function execute(
  netlistHandle: string,
  overrides: Partial<RunConfig>,
  signal?: AbortSignal,
  vectorsPath?: string
): Promise<ReportEntry> {
  const netlist = workspace.netlist(netlistHandle)
  const config = configFrom(overrides)
  const { handle, directory } = workspace.newRunDirectory()
  const result = await runTool({
    binary: requireBinary(),
    netlist: netlist.path,
    config,
    vectors: vectorsPath,
    scratchRoot: workspaceRoot,
    keepReportsIn: directory,
    killAfterSeconds: LIMITS.killAfterSeconds,
    signal
  })
  if (!result.ok) {
    const { code, line, message } = result.error
    throw new Error(`${code}${line > 0 ? ` at line ${line}` : ''}: ${message}`)
  }
  return workspace.remember({
    handle,
    netlist,
    report: result.report,
    text: result.text,
    config,
    command: result.command,
    wallSeconds: result.wallSeconds,
    warnings: result.warnings,
    directory
  })
}

function ok(payload: unknown): { content: [{ type: 'text'; text: string }] } {
  return { content: [{ type: 'text', text: JSON.stringify(payload, null, 2) }] }
}

function failed(error: unknown): {
  content: [{ type: 'text'; text: string }]
  isError: true
} {
  return { content: [{ type: 'text', text: `error: ${(error as Error).message}` }], isError: true }
}

const server = new McpServer(
  { name: 'fatag', version: '1.0.0' },
  {
    instructions:
      'FaTA-G performs stuck-at fault analysis and automatic test pattern generation on ' +
      'combinational ISCAS BENCH netlists. Load a netlist first to obtain a handle, then pass ' +
      'that handle to the other tools. Results are summaries: use query_report to drill in.'
  }
)

// ---------------------------------------------------------------- load_netlist

server.registerTool(
  'load_netlist',
  {
    title: 'Load a netlist',
    description:
      'Parse a combinational BENCH netlist and return a handle plus its circuit statistics. ' +
      'This parses only: it reports the size of the circuit and how many faults it has, and it ' +
      'reports NO results. There is no coverage, no detected count, no undetectable or ' +
      'redundant count and no aborted count in what it returns, because none of those exist ' +
      'until a search has run. Call generate_patterns for any of them. ' +
      'Supply exactly one of `benchmark` (a bundled circuit such as c432) or `content`. Use ' +
      '`content` only for netlist text the user typed or pasted into the conversation. Files ' +
      'attached to a message are NOT loaded here: the application has already loaded them and ' +
      'given you their handles, so calling this for an attachment would analyse a retyped copy ' +
      'instead of the file. Parse errors are reported here, before any generation is attempted.',
    inputSchema: {
      benchmark: z
        .string()
        .optional()
        .describe('Name of a bundled benchmark, e.g. "c432". Call list_benchmarks to see them.'),
      content: z
        .string()
        .optional()
        .describe('Netlist text the user typed or pasted. Never used for an attached file.'),
      name: z.string().optional().describe('A file name to store `content` under, e.g. "adder.bench".')
    }
  },
  async ({ benchmark, content, name }, extra) => {
    try {
      if (benchmark && content) throw new Error('supply either `benchmark` or `content`, not both')
      const entry = benchmark
        ? workspace.fromBenchmark(benchmark)
        : content
          ? workspace.fromContent(name ?? 'uploaded.bench', content)
          : (() => {
              throw new Error('supply `benchmark` or `content`')
            })()

      // A zero-effort ATPG run is the cheapest way to make the parser speak: it
      // validates the netlist and yields the circuit statistics in one go.
      const probe = await execute(entry.handle, {
        mode: 'atpg',
        algorithm: 'podem',
        backtrackLimit: 1,
        timeLimitSeconds: 5,
        satFallback: false
      }, extra?.signal)
      return ok({
        netlist_handle: entry.handle,
        name: entry.name,
        parsed: true,
        circuit: probe.report.circuit,
        faults: {
          uncollapsed: probe.report.faults.uncollapsed,
          collapsed: probe.report.faults.collapsed,
          collapsing_method: probe.report.faults.collapsing_method
        },
        next:
          'These are circuit statistics only. Coverage, and the counts of detected, ' +
          'undetectable (redundant) and aborted faults, come from generate_patterns; pass ' +
          'netlist_handle to it to obtain them.'
      })
    } catch (error) {
      return failed(error)
    }
  }
)

// ------------------------------------------------------------- list_benchmarks

server.registerTool(
  'list_benchmarks',
  {
    title: 'List bundled benchmarks',
    description: 'Names of the benchmark circuits available to load_netlist.',
    inputSchema: {}
  },
  async () => {
    try {
      return ok({ benchmarks: workspace.listBenchmarks() })
    } catch (error) {
      return failed(error)
    }
  }
)

// ----------------------------------------------------------- generate_patterns

server.registerTool(
  'generate_patterns',
  {
    title: 'Generate test patterns',
    description:
      'Run ATPG on a loaded netlist and return a coverage summary, a report handle and the ' +
      'path of a written vector file. Defaults (PODEM with SAT fallback, equivalence ' +
      'collapsing, random fill, seed 1) reach 100% test coverage on every ISCAS-85 circuit; ' +
      'change them only when the user asks or when comparing algorithms.',
    inputSchema: {
      netlist_handle: z.string().describe('From load_netlist.'),
      algorithm: z
        .enum(['podem', 'fan', 'd', 'sat'])
        .optional()
        .describe('Search algorithm. podem is the default and the best general choice.'),
      sat_fallback: z
        .boolean()
        .optional()
        .describe('Re-try aborted faults with the SAT engine. On by default; leave on.'),
      seed: z.number().int().min(0).optional().describe('Random fill seed (default 1).'),
      backtrack_limit: z
        .number()
        .int()
        .min(1)
        .max(LIMITS.backtrackLimit)
        .optional()
        .describe(`Per-fault backtrack budget (default 1000, max ${LIMITS.backtrackLimit}).`),
      time_limit_seconds: z
        .number()
        .min(1)
        .max(LIMITS.timeLimitSeconds)
        .optional()
        .describe(`Total time budget (default 60, max ${LIMITS.timeLimitSeconds}).`),
      collapse: z
        .enum(['equiv', 'none', 'dominance', 'both'])
        .optional()
        .describe('Fault collapsing mode (default equiv).'),
      fill: z.enum(['random', 'zero']).optional().describe('Unassigned-input fill (default random).')
    }
  },
  async (args, extra) => {
    try {
      const entry = await execute(args.netlist_handle, {
        mode: 'atpg',
        algorithm: args.algorithm ?? DEFAULT_CONFIG.algorithm,
        satFallback: args.sat_fallback ?? DEFAULT_CONFIG.satFallback,
        seed: args.seed ?? DEFAULT_CONFIG.seed,
        backtrackLimit: args.backtrack_limit ?? DEFAULT_CONFIG.backtrackLimit,
        timeLimitSeconds: args.time_limit_seconds ?? DEFAULT_CONFIG.timeLimitSeconds,
        collapse: args.collapse ?? DEFAULT_CONFIG.collapse,
        fill: args.fill ?? DEFAULT_CONFIG.fill
      }, extra?.signal)
      return ok(runSummary(entry, workspace.vectorFile(entry.handle)))
    } catch (error) {
      return failed(error)
    }
  }
)

// -------------------------------------------------------------- simulate_faults

server.registerTool(
  'simulate_faults',
  {
    title: 'Simulate faults against a vector set',
    description:
      'Grade an existing test set: run fault simulation on a netlist using patterns from a ' +
      'previous ATPG run (by report handle) or supplied inline, and report the coverage those ' +
      'patterns achieve.',
    inputSchema: {
      netlist_handle: z.string().describe('From load_netlist.'),
      vectors_from_report: z
        .string()
        .optional()
        .describe('A report handle whose generated patterns should be graded.'),
      vectors: z
        .array(z.string())
        .optional()
        .describe('Patterns as 0/1/x strings, one per primary input, in circuit input order.'),
      sim_algorithm: z
        .enum(['sppf', 'ppsf', 'serial'])
        .optional()
        .describe(
          'sppf packs faults (best when faults far outnumber patterns, the usual case); ' +
            'ppsf packs patterns; serial is the reference implementation. Default sppf.'
        )
    }
  },
  async (args, extra) => {
    try {
      let vectorsPath: string
      if (args.vectors_from_report) {
        vectorsPath = workspace.vectorFile(args.vectors_from_report)
      } else if (args.vectors?.length) {
        const netlist = workspace.netlist(args.netlist_handle)
        const { directory } = workspace.newRunDirectory()
        vectorsPath = join(directory, 'supplied.vec')
        const bits = args.vectors.map((v) => v.trim()).filter(Boolean)
        if (!bits.every((v) => /^[01xX]+$/.test(v)))
          throw new Error('vectors may contain only 0, 1 and x')
        const { writeFileSync } = await import('node:fs')
        writeFileSync(vectorsPath, bits.join('\n') + '\n')
        void netlist
      } else {
        throw new Error('supply either `vectors_from_report` or `vectors`')
      }

      const entry = await execute(
        args.netlist_handle,
        { mode: 'faultsim', simAlgorithm: args.sim_algorithm ?? DEFAULT_CONFIG.simAlgorithm },
        extra?.signal,
        vectorsPath
      )
      return ok({ ...runSummary(entry, vectorsPath), graded_vector_file: vectorsPath })
    } catch (error) {
      return failed(error)
    }
  }
)

// ----------------------------------------------------------- compare_algorithms

server.registerTool(
  'compare_algorithms',
  {
    title: 'Compare ATPG algorithms',
    description:
      'Run two or more search algorithms on the same netlist under identical settings and ' +
      'return one comparison row each. The D-algorithm is markedly slower on large circuits ' +
      '(it searches over internal lines rather than primary inputs), so keep the netlist small ' +
      'or the time limit tight when including it.',
    inputSchema: {
      netlist_handle: z.string().describe('From load_netlist.'),
      algorithms: z
        .array(z.enum(['podem', 'fan', 'd', 'sat']))
        .min(2)
        .max(LIMITS.algorithms)
        .describe('Which algorithms to run.'),
      sat_fallback: z
        .boolean()
        .optional()
        .describe('Off by default here, so each algorithm is measured on its own merits.'),
      time_limit_seconds: z.number().min(1).max(LIMITS.timeLimitSeconds).optional(),
      seed: z.number().int().min(0).optional()
    }
  },
  async (args, extra) => {
    try {
      const unique = [...new Set(args.algorithms)] as Algorithm[]
      const rows: Record<string, unknown>[] = []
      for (const algorithm of unique) {
        try {
          const entry = await execute(args.netlist_handle, {
            mode: 'atpg',
            algorithm,
            satFallback: args.sat_fallback ?? false,
            seed: args.seed ?? DEFAULT_CONFIG.seed,
            timeLimitSeconds: args.time_limit_seconds ?? DEFAULT_CONFIG.timeLimitSeconds
          }, extra?.signal)
          rows.push(compareRow(entry))
        } catch (error) {
          rows.push({ algorithm, failed: (error as Error).message })
        }
      }
      return ok({
        netlist: workspace.netlist(args.netlist_handle).name,
        sat_fallback: args.sat_fallback ?? false,
        rows
      })
    } catch (error) {
      return failed(error)
    }
  }
)

// ------------------------------------------------------------------ query_report

server.registerTool(
  'query_report',
  {
    title: 'Query a report',
    description:
      'Read one slice of a previous run. Results are paginated because the full detection ' +
      'table runs to thousands of rows. Sections: summary (the run overview), undetectable / ' +
      'aborted / detected (detection-table rows by status), fault (one fault in full, needs ' +
      '`match`), levels (coverage by logic depth), drivers (coverage by driving gate type), ' +
      'vectors (the patterns), text (the human-readable report, by line). ' +
      'In every fault row, `status` is the final answer for that fault: Detected, Undetectable ' +
      'or Aborted. `own_search_result` is only what that fault\'s own search concluded, and the ' +
      'two differ legitimately -- a fault whose own search aborted can still be detected by a ' +
      'pattern generated for another fault. Read `status`, never `own_search_result`.',
    inputSchema: {
      report_handle: z.string().describe('From generate_patterns or simulate_faults.'),
      section: z.enum([
        'summary',
        'undetectable',
        'aborted',
        'detected',
        'fault',
        'levels',
        'drivers',
        'vectors',
        'text'
      ]),
      match: z
        .string()
        .optional()
        .describe(
          'A fault id or line name. With section "fault" it returns that fault\'s full row; ' +
          'with "undetectable", "aborted" or "detected" it asks whether that fault is in that ' +
          'section, and says where it actually is when it is not.'
        ),
      limit: z
        .number()
        .int()
        .min(1)
        .max(MAX_ROW_LIMIT)
        .optional()
        .describe(`Rows to return (default ${DEFAULT_ROW_LIMIT}, max ${MAX_ROW_LIMIT}).`),
      offset: z.number().int().min(0).optional().describe('Rows to skip, for paging.')
    }
  },
  async ({ report_handle, section, match, limit, offset }) => {
    try {
      const entry = workspace.report(report_handle)
      return ok(querySection(entry, section as Section, { match, limit, offset }))
    } catch (error) {
      return failed(error)
    }
  }
)

// -------------------------------------------------------------------- resources

server.registerResource(
  'report-text',
  'fatag://report/text',
  {
    title: 'Text report',
    description: 'The full human-readable report for a run.',
    mimeType: 'text/plain'
  },
  async (uri) => {
    const handles = workspace.reportHandles()
    const latest = handles[handles.length - 1]
    if (!latest) return { contents: [{ uri: uri.href, text: 'no runs yet' }] }
    return { contents: [{ uri: uri.href, text: workspace.report(latest).text }] }
  }
)

server.registerResource(
  'vector-file',
  'fatag://report/vectors',
  {
    title: 'Test vectors',
    description: 'The generated pattern file for the most recent run.',
    mimeType: 'text/plain'
  },
  async (uri) => {
    const handles = workspace.reportHandles()
    const latest = handles[handles.length - 1]
    if (!latest) return { contents: [{ uri: uri.href, text: 'no runs yet' }] }
    return {
      contents: [{ uri: uri.href, text: readFileSync(workspace.vectorFile(latest), 'utf8') }]
    }
  }
)

// Compiled to CommonJS so the Electron main process can require the shared
// core directly, which rules out top-level await.
async function main(): Promise<void> {
  await server.connect(new StdioServerTransport())
}

main().catch((error: unknown) => {
  process.stderr.write(`fatag-mcp failed to start: ${(error as Error).message}\n`)
  process.exit(1)
})

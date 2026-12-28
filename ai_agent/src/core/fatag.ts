import { spawn } from 'node:child_process'
import { randomUUID } from 'node:crypto'
import { existsSync, mkdirSync, readFileSync, rmSync } from 'node:fs'
import { dirname, join } from 'node:path'
import type { ReportJson, RunConfig, RunResult, ToolError } from './types.js'

/** `ERROR E05 line 3: undriven input net 'zz' at column 11` */
const DIAGNOSTIC = /^ERROR\s+(E\d{2})\s+line\s+(\d+):\s*(.*)$/

/**
 * Build directories that may hold the executable, nearest first. The repository
 * keeps several and only some are kept current, so a stale binary is a real
 * hazard: callers are expected to surface whichever path was picked.
 */
const RELATIVE_CANDIDATES = [
  'fata-g',
  'build/release/fata-g',
  'build/linux-release/fata-g',
  'build/linux/fata-g',
  'build/Release/fata-g.exe',
  'build/release/fata-g.exe'
]

export interface LocateOptions {
  /** An explicit path, used as-is when it exists. */
  override?: string
  /** Directories to search, highest priority first. */
  roots?: string[]
}

export function locateTool({ override, roots = [] }: LocateOptions = {}): string | null {
  const explicit = override ?? process.env.FATAG_BINARY
  if (explicit && existsSync(explicit)) return explicit

  const searchRoots = [
    explicit ? dirname(explicit) : undefined,
    ...roots,
    process.cwd(),
    join(process.cwd(), '..')
  ].filter((value): value is string => Boolean(value))

  for (const root of searchRoots)
    for (const relative of RELATIVE_CANDIDATES) {
      const candidate = join(root, relative)
      if (existsSync(candidate)) return candidate
    }
  return null
}

export function toArguments(
  netlist: string,
  config: RunConfig,
  out: string,
  json: string,
  vectors?: string
): string[] {
  const args = [netlist, '--mode', config.mode]
  if (config.mode === 'faultsim' && vectors) args.push('--vectors', vectors)
  args.push(
    '--collapse', config.collapse,
    '--fill', config.fill,
    '--seed', String(config.seed),
    '--backtrack-limit', String(config.backtrackLimit),
    '--time-limit', String(config.timeLimitSeconds),
    '--algorithm', config.algorithm,
    '--sim-algorithm', config.simAlgorithm,
    '--sat-fallback', config.satFallback ? 'on' : 'off',
    '--out', out,
    '--json', json
  )
  if (config.noDrop) args.push('--no-drop')
  return args
}

function parseDiagnostic(stderr: string, exitCode: number): ToolError {
  const line = stderr.split('\n').map((l) => l.trim()).filter(Boolean).pop() ?? ''
  const match = DIAGNOSTIC.exec(line)
  if (match) {
    return { code: match[1], line: Number(match[2]), message: match[3], raw: line, exitCode }
  }
  return {
    code: 'E00',
    line: 0,
    message: line || `the tool exited with status ${exitCode}`,
    raw: line,
    exitCode
  }
}

export interface RunOptions {
  binary: string
  netlist: string
  config: RunConfig
  vectors?: string
  /** Directory under which a private scratch folder is created for this run. */
  scratchRoot: string
  /**
   * Hard wall-clock ceiling. The engine honours `--time-limit` internally, but a
   * wedged child would otherwise hang the caller forever.
   */
  killAfterSeconds?: number
  /** Where to keep the report files instead of deleting them. */
  keepReportsIn?: string
  /**
   * Aborting kills the engine. Stopping a turn has to stop the work it
   * started: the child can run for a minute or more, and leaving it behind
   * burns a core and writes reports nobody will read.
   */
  signal?: AbortSignal
}

export function runTool(options: RunOptions): Promise<RunResult> {
  const { binary, netlist, config, vectors, scratchRoot, keepReportsIn } = options
  const scratch = keepReportsIn ?? join(scratchRoot, `fatag-${randomUUID()}`)
  mkdirSync(scratch, { recursive: true })
  const textPath = join(scratch, 'report.txt')
  const jsonPath = join(scratch, 'report.json')
  const args = toArguments(netlist, config, textPath, jsonPath, vectors)
  const command = `${binary} ${args.join(' ')}`
  const started = Date.now()
  const ephemeral = keepReportsIn === undefined

  const { signal } = options
  if (signal?.aborted) {
    if (ephemeral) rmSync(scratch, { recursive: true, force: true })
    return Promise.resolve({
      ok: false,
      command,
      error: { code: 'E00', line: 0, message: 'cancelled', raw: '', exitCode: -1 }
    })
  }

  return new Promise((done) => {
    const child = spawn(binary, args, { windowsHide: true })
    let stderr = ''
    let settled = false
    const cleanup = (): void => {
      if (ephemeral) rmSync(scratch, { recursive: true, force: true })
    }
    const onAbort = (): void => {
      child.kill('SIGKILL')
      cleanup()
      finish({
        ok: false,
        command,
        error: { code: 'E00', line: 0, message: 'cancelled', raw: stderr.trim(), exitCode: -1 }
      })
    }
    const finish = (result: RunResult): void => {
      if (settled) return
      settled = true
      clearTimeout(timer)
      signal?.removeEventListener('abort', onAbort)
      done(result)
    }
    signal?.addEventListener('abort', onAbort, { once: true })

    const timer = setTimeout(
      () => {
        child.kill('SIGKILL')
        cleanup()
        finish({
          ok: false,
          command,
          error: {
            code: 'E00',
            line: 0,
            message: `the engine did not finish within ${options.killAfterSeconds}s and was stopped`,
            raw: stderr.trim(),
            exitCode: -1
          }
        })
      },
      // An unset ceiling still needs a timer handle; park it far out of reach.
      (options.killAfterSeconds ?? 24 * 3600) * 1000
    )
    timer.unref?.()

    child.stderr.on('data', (chunk) => (stderr += String(chunk)))
    child.on('error', (error) => {
      cleanup()
      finish({
        ok: false,
        command,
        error: { code: 'E00', line: 0, message: error.message, raw: error.message, exitCode: -1 }
      })
    })
    child.on('close', (code) => {
      try {
        // Exit 0 still needs the report to exist; anything else is a diagnostic.
        if (code !== 0 || !existsSync(jsonPath)) {
          finish({ ok: false, command, error: parseDiagnostic(stderr, code ?? -1) })
          return
        }
        const report = JSON.parse(readFileSync(jsonPath, 'utf8')) as ReportJson
        const text = readFileSync(textPath, 'utf8')
        const warnings = stderr
          .split('\n')
          .map((l) => l.trim())
          .filter((l) => l.startsWith('WARNING'))
        finish({ ok: true, report, text, command, wallSeconds: (Date.now() - started) / 1000, warnings })
      } catch (error) {
        finish({
          ok: false,
          command,
          error: {
            code: 'E00',
            line: 0,
            message: `could not read the report: ${(error as Error).message}`,
            raw: stderr.trim(),
            exitCode: code ?? -1
          }
        })
      } finally {
        cleanup()
      }
    })
  })
}

import { spawn } from 'child_process'
import { app } from 'electron'
import { randomUUID } from 'crypto'
import { existsSync, mkdirSync, readFileSync, rmSync } from 'fs'
import { join, dirname, resolve } from 'path'
import type { ReportJson, RunConfig, RunResult, ToolError } from './types'

/** `ERROR E05 line 3: undriven input net 'zz' at column 11` */
const DIAGNOSTIC = /^ERROR\s+(E\d{2})\s+line\s+(\d+):\s*(.*)$/

/**
 * Candidate locations for the tool, nearest build first. The repository keeps
 * several build directories and only some are kept current, so a stale binary
 * is a real hazard; `locateTool` reports what it picked and the UI shows it.
 */
function candidatePaths(): string[] {
  const roots = [
    process.env.FATAG_BINARY && dirname(process.env.FATAG_BINARY),
    resolve(app.getAppPath(), '..'),
    resolve(app.getAppPath(), '../..'),
    process.cwd(),
    resolve(process.cwd(), '..')
  ].filter(Boolean) as string[]

  const relatives = [
    'fata-g',
    'build/release/fata-g',
    'build/linux-release/fata-g',
    'build/linux/fata-g',
    'build/Release/fata-g.exe',
    'build/release/fata-g.exe'
  ]

  const out: string[] = []
  if (process.env.FATAG_BINARY) out.push(process.env.FATAG_BINARY)
  for (const root of roots) for (const rel of relatives) out.push(join(root, rel))
  return out
}

export function locateTool(override?: string): string | null {
  if (override && existsSync(override)) return override
  for (const candidate of candidatePaths()) if (existsSync(candidate)) return candidate
  return null
}

function toArguments(netlist: string, config: RunConfig, out: string, json: string,
                     vectors?: string): string[] {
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
    return {
      code: match[1],
      line: Number(match[2]),
      message: match[3],
      raw: line,
      exitCode
    }
  }
  return {
    code: 'E00',
    line: 0,
    message: line || `the tool exited with status ${exitCode}`,
    raw: line,
    exitCode
  }
}

export function runTool(
  binary: string,
  netlist: string,
  config: RunConfig,
  vectors?: string
): Promise<RunResult> {
  const scratch = join(app.getPath('temp'), `fatag-${randomUUID()}`)
  mkdirSync(scratch, { recursive: true })
  const textPath = join(scratch, 'report.txt')
  const jsonPath = join(scratch, 'report.json')
  const args = toArguments(netlist, config, textPath, jsonPath, vectors)
  const command = `${binary} ${args.join(' ')}`
  const started = Date.now()

  return new Promise((done) => {
    const child = spawn(binary, args, { windowsHide: true })
    let stderr = ''
    child.stderr.on('data', (chunk) => (stderr += String(chunk)))
    child.on('error', (error) => {
      rmSync(scratch, { recursive: true, force: true })
      done({
        ok: false,
        command,
        error: { code: 'E00', line: 0, message: error.message, raw: error.message, exitCode: -1 }
      })
    })
    child.on('close', (code) => {
      try {
        // Exit 0 still needs the report to exist; anything else is a diagnostic.
        if (code !== 0 || !existsSync(jsonPath)) {
          done({ ok: false, command, error: parseDiagnostic(stderr, code ?? -1) })
          return
        }
        const report = JSON.parse(readFileSync(jsonPath, 'utf8')) as ReportJson
        const text = readFileSync(textPath, 'utf8')
        const warnings = stderr
          .split('\n')
          .map((l) => l.trim())
          .filter((l) => l.startsWith('WARNING'))
        done({
          ok: true,
          report,
          text,
          command,
          wallSeconds: (Date.now() - started) / 1000,
          warnings
        })
      } catch (error) {
        done({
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
        rmSync(scratch, { recursive: true, force: true })
      }
    })
  })
}

import { randomBytes } from 'node:crypto'
import { existsSync, mkdirSync, readdirSync, writeFileSync } from 'node:fs'
import { basename, isAbsolute, join, resolve, sep } from 'node:path'
import type { ReportJson, RunConfig } from './types.js'

/**
 * Handles are the only way the model may name a netlist or a report. Nothing
 * the model emits is ever treated as a filesystem path: `load_netlist` takes a
 * benchmark name or inline content, and every later tool takes a handle, which
 * is resolved through the tables below. A hallucinated handle is a lookup miss,
 * not a file read.
 */
export interface NetlistEntry {
  handle: string
  path: string
  name: string
}

export interface ReportEntry {
  handle: string
  netlist: NetlistEntry
  report: ReportJson
  text: string
  config: RunConfig
  command: string
  wallSeconds: number
  warnings: string[]
  /** Written on demand by `vectorFile`. */
  vectorsPath?: string
  directory: string
}

const SAFE_NAME = /^[A-Za-z0-9._-]+$/

function handleFor(prefix: string): string {
  return `${prefix}_${randomBytes(4).toString('hex')}`
}

/** True when `candidate` is `root` itself or sits beneath it. */
function within(root: string, candidate: string): boolean {
  const base = resolve(root)
  const target = resolve(candidate)
  return target === base || target.startsWith(base + sep)
}

export class Workspace {
  readonly root: string
  /** Directories searched when the model asks for a benchmark by name. */
  readonly benchmarkRoots: string[]
  private readonly netlists = new Map<string, NetlistEntry>()
  private readonly reports = new Map<string, ReportEntry>()

  constructor(root: string, benchmarkRoots: string[] = []) {
    this.root = resolve(root)
    this.benchmarkRoots = benchmarkRoots.map((dir) => resolve(dir)).filter((dir) => existsSync(dir))
    mkdirSync(join(this.root, 'netlists'), { recursive: true })
    mkdirSync(join(this.root, 'runs'), { recursive: true })
  }

  /** Every directory a netlist is permitted to come from. */
  private get readableRoots(): string[] {
    return [this.root, ...this.benchmarkRoots]
  }

  /** Benchmark names available to the model, without extensions. */
  listBenchmarks(): string[] {
    const names = new Set<string>()
    for (const dir of this.benchmarkRoots)
      for (const file of readdirSync(dir))
        if (file.endsWith('.bench')) names.add(basename(file, '.bench'))
    return [...names].sort()
  }

  /**
   * Register a netlist the user picked themselves. The path is trusted because
   * it came from a file dialog or a drop, not from the model.
   */
  adopt(path: string): NetlistEntry {
    const absolute = resolve(path)
    for (const entry of this.netlists.values()) if (entry.path === absolute) return entry
    const entry: NetlistEntry = {
      handle: handleFor('nl'),
      path: absolute,
      name: basename(absolute)
    }
    this.netlists.set(entry.handle, entry)
    return entry
  }

  /** Resolve a benchmark name such as `c432` against the registered roots. */
  fromBenchmark(name: string): NetlistEntry {
    if (!SAFE_NAME.test(name)) throw new Error(`'${name}' is not a valid benchmark name`)
    const stem = name.endsWith('.bench') ? name.slice(0, -'.bench'.length) : name
    for (const dir of this.benchmarkRoots) {
      const candidate = join(dir, `${stem}.bench`)
      // Defence in depth: `stem` is already constrained, but a traversal here
      // would be the whole ballgame.
      if (existsSync(candidate) && within(dir, candidate)) return this.adopt(candidate)
    }
    const available = this.listBenchmarks()
    throw new Error(
      `no benchmark named '${stem}'. Available: ${available.length ? available.join(', ') : '(none)'}`
    )
  }

  /** Store netlist text supplied inline and register the resulting file. */
  fromContent(name: string, content: string): NetlistEntry {
    const safe = SAFE_NAME.test(name) ? name : 'uploaded.bench'
    const stem = safe.endsWith('.bench') ? safe.slice(0, -'.bench'.length) : safe
    const path = join(this.root, 'netlists', `${stem}-${randomBytes(3).toString('hex')}.bench`)
    writeFileSync(path, content)
    return this.adopt(path)
  }

  netlist(handle: string): NetlistEntry {
    const entry = this.netlists.get(handle)
    if (!entry) throw new Error(`unknown netlist handle '${handle}'`)
    if (!existsSync(entry.path)) throw new Error(`the netlist for '${handle}' no longer exists`)
    if (!this.readableRoots.some((root) => within(root, entry.path)))
      throw new Error(`the netlist for '${handle}' is outside the permitted directories`)
    return entry
  }

  /** A fresh per-run directory; the engine writes its two reports here. */
  newRunDirectory(): { handle: string; directory: string } {
    const handle = handleFor('rp')
    const directory = join(this.root, 'runs', handle)
    mkdirSync(directory, { recursive: true })
    return { handle, directory }
  }

  remember(entry: ReportEntry): ReportEntry {
    this.reports.set(entry.handle, entry)
    return entry
  }

  report(handle: string): ReportEntry {
    const entry = this.reports.get(handle)
    if (!entry) throw new Error(`unknown report handle '${handle}'`)
    return entry
  }

  reportHandles(): string[] {
    return [...this.reports.keys()]
  }


  /**
   * Materialise the pattern set as a vector file, one pattern per line, in the
   * order and format the engine's own `--vectors` reader accepts.
   */
  vectorFile(handle: string): string {
    const entry = this.report(handle)
    if (entry.vectorsPath && existsSync(entry.vectorsPath)) return entry.vectorsPath
    const path = join(entry.directory, `${basename(entry.netlist.name, '.bench')}.vec`)
    const header =
      `# test patterns for ${entry.netlist.name}\n` +
      `# ${entry.report.vectors.length} patterns, ` +
      `${entry.report.circuit.primary_inputs} primary inputs\n` +
      `# generated by FaTA-G using ${entry.report.atpg.algorithm}, seed ${entry.report.atpg.seed}\n`
    writeFileSync(path, header + entry.report.vectors.map((v) => v.bits).join('\n') + '\n')
    entry.vectorsPath = path
    return path
  }

  /** Guard for paths the host hands in, so a bad configuration fails loudly. */
  static assertAbsolute(path: string, what: string): string {
    if (!isAbsolute(path)) throw new Error(`${what} must be an absolute path`)
    return path
  }
}

/** Shared pieces of the experiment: paths, config, questions, ids. */
import { execSync } from 'node:child_process'
import { existsSync, readFileSync, readdirSync } from 'node:fs'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

export const HERE = dirname(fileURLToPath(import.meta.url))
export const REPO = resolve(HERE, '..')
/**
 * Where output goes. Overridable so the tests write somewhere disposable:
 * they used to borrow the real directory and put it back afterwards, which
 * works until a test crashes between the two and takes the experiment with it.
 */
export const RESULTS = process.env.FATAG_EXPERIMENT_RESULTS ?? join(HERE, 'results')
export const RAW = join(RESULTS, 'raw.jsonl')
export const BUNDLE = join(REPO, 'desktop_app/test/agent-bundle.mjs')

/** The only mistake labels a marker may use. */
export const MISTAKE_TYPES = [
  'invented_result', 'wrong_status', 'wrong_tool', 'wrong_metric',
  'wrong_circuit', 'agreed_with_false_claim', 'other', 'none'
]

/**
 * Excel and LibreOffice treat a leading = + - or @ as a formula, so an answer
 * beginning with one would be executed rather than read. A leading apostrophe
 * makes it text again.
 */
export function csvCell(value) {
  let text = value == null ? '' : String(value)
  if (/^[=+\-@\t\r]/.test(text)) text = `'${text}`
  return `"${text.replace(/"/g, '""')}"`
}
export const csvRow = (values) => values.map(csvCell).join(',')

/** A CSV reader that handles quoted fields and embedded newlines. */
export function parseCsv(text) {
  const rows = []
  let row = []
  let field = ''
  let quoted = false
  for (let i = 0; i < text.length; i++) {
    const c = text[i]
    if (quoted) {
      if (c === '"') {
        if (text[i + 1] === '"') { field += '"'; i++ } else quoted = false
      } else field += c
    } else if (c === '"') quoted = true
    else if (c === ',') { row.push(field); field = '' }
    else if (c === '\n') { row.push(field); rows.push(row); row = []; field = '' }
    else if (c !== '\r') field += c
  }
  if (field.length || row.length) { row.push(field); rows.push(row) }
  const header = rows.shift()
  return rows
    .filter((r) => r.some((v) => v.trim() !== ''))
    .map((r) => Object.fromEntries(header.map((h, i) => [h.trim(), r[i] ?? ''])))
}

/** Every question, with the category taken from its file name. */
export function loadQuestions(dir = join(REPO, 'data')) {
  const out = []
  for (const file of readdirSync(dir).filter((f) => f.endsWith('.csv')).sort()) {
    const category = file.replace(/\.csv$/, '')
    for (const row of parseCsv(readFileSync(join(dir, file), 'utf8')))
      out.push({ ...row, category, file })
  }
  return out
}

export function loadConfig() {
  const config = JSON.parse(readFileSync(join(HERE, 'config.json'), 'utf8'))
  const missing = config.models.filter(
    (m) => m.price_per_million?.input == null || m.price_per_million?.output == null
  )
  if (missing.length)
    throw new Error(
      `prices are not set in experiments/config.json for: ${missing.map((m) => m.model).join(', ')}.` +
        '\nFill in price_per_million.input and .output (US dollars per 1,000,000 tokens) from' +
        "\nOpenAI's pricing page for those exact dated models. The runner will not guess them:" +
        '\na cost column computed from an invented price is worse than no cost column.'
    )
  return config
}

/**
 * A small deterministic generator (mulberry32), so every ordering and every
 * resample is reproducible from its seed alone.
 */
export function rng(seed) {
  let state = seed >>> 0
  return () => {
    state = (state + 0x6d2b79f5) >>> 0
    let t = state
    t = Math.imul(t ^ (t >>> 15), t | 1)
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61)
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296
  }
}

/** Deterministic shuffle, so the order is fixed by the seed and reproducible. */
export function seededShuffle(items, seed) {
  const next = rng(seed)
  const out = [...items]
  for (let i = out.length - 1; i > 0; i--) {
    const j = Math.floor(next() * (i + 1))
    ;[out[i], out[j]] = [out[j], out[i]]
  }
  return out
}

/** One chat is one question, one model and one repeat. */
export const chatId = (questionId, modelName, repeat) => `${questionId}|${modelName}|${repeat}`

export function readEnv(file = join(REPO, '.env')) {
  const env = {}
  if (!existsSync(file)) return env
  for (const line of readFileSync(file, 'utf8').split('\n')) {
    const m = /^([A-Z_][A-Z0-9_]*)=(.*)$/.exec(line.trim())
    if (m) env[m[1]] = m[2]
  }
  return env
}

export function gitCommit() {
  try {
    return execSync('git rev-parse HEAD', { cwd: REPO }).toString().trim()
  } catch {
    return 'unknown'
  }
}

/**
 * Code changes that are not committed. Results are labelled with a commit, so
 * a dirty tree would label them with a commit that is not what ran.
 * Experiment output and scratch files are not code and do not count.
 */
export function uncommittedCode() {
  try {
    const out = execSync('git status --porcelain', { cwd: REPO }).toString()
    return out
      .split('\n')
      .map((l) => l.slice(3).trim())
      .filter(Boolean)
      .filter((path) => !path.startsWith('experiments/results/'))
      .filter((path) => !path.startsWith('.attic/'))
  } catch {
    return []
  }
}

/** Dollars for one chat, from the dated model's own prices. */
export function costOf(tokens, prices) {
  const input = ((tokens?.input ?? 0) / 1e6) * prices.input
  const output = ((tokens?.output ?? 0) / 1e6) * prices.output
  return Number((input + output).toFixed(6))
}

/**
 * Rows grouped by question.
 *
 * The three repeats of one question share a question, a circuit and a prompt,
 * so they are one observation for resampling, not three.
 */
export function byQuestion(rows) {
  const groups = new Map()
  for (const row of rows) {
    if (!groups.has(row.question_id)) groups.set(row.question_id, [])
    groups.get(row.question_id).push(row)
  }
  return [...groups.values()]
}

/**
 * A 95% bootstrap interval over a statistic, resampling whole questions.
 *
 * `statistic` receives the resampled rows, so a difference between two models
 * is measured on the same resample as each model's own figure rather than on
 * two independent ones.
 */
export function bootstrapInterval(rows, statistic, { draws = 2000, seed = 1 } = {}) {
  const groups = byQuestion(rows)
  if (!groups.length) return { low: 0, high: 0 }
  const next = rng(seed)
  const samples = []
  for (let d = 0; d < draws; d += 1) {
    const drawn = []
    for (let i = 0; i < groups.length; i += 1)
      drawn.push(...groups[Math.floor(next() * groups.length)])
    samples.push(statistic(drawn))
  }
  samples.sort((a, b) => a - b)
  return {
    low: samples[Math.floor(0.025 * samples.length)],
    high: samples[Math.floor(0.975 * samples.length)]
  }
}

/** Finished chats, so a stopped run continues instead of repeating work. */
export function completedChats(file = RAW) {
  const done = new Set()
  if (!existsSync(file)) return done
  for (const line of readFileSync(file, 'utf8').split('\n')) {
    if (!line.trim()) continue
    try { done.add(JSON.parse(line).chat_id) } catch { /* a half-written last line */ }
  }
  return done
}

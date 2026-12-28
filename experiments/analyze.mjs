/**
 * Reads the marked sheets and writes results.md and results.csv.
 *
 * It never fills in or guesses a score. A missing or invalid mark stops the
 * run with the rows named, because a silently-dropped answer changes every
 * rate it appears in.
 */
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { MISTAKE_TYPES, RESULTS, loadConfig, parseCsv } from './lib.mjs'

const YES_NO = ['yes', 'no']
const need = (file) => {
  const path = join(RESULTS, file)
  if (!existsSync(path)) { console.error(`missing ${path}`); process.exit(1) }
  return parseCsv(readFileSync(path, 'utf8'))
}

const config = loadConfig()
const sheetA = need('scoring_A.csv')
const key = need('key.csv')
const sheetB = existsSync(join(RESULTS, 'scoring_B.csv')) ? need('scoring_B.csv') : []

// ------------------------------------------------------------- validation --
const problems = []
const clean = (v) => String(v ?? '').trim().toLowerCase()
for (const row of sheetA) {
  const where = `scoring_A.csv ${row.answer_id}`
  if (!YES_NO.includes(clean(row.correct))) problems.push(`${where}: correct is "${row.correct}"`)
  if (!YES_NO.includes(clean(row.serious_mistake)))
    problems.push(`${where}: serious_mistake is "${row.serious_mistake}"`)
  if (!YES_NO.includes(clean(row.right_tool)))
    problems.push(`${where}: right_tool is "${row.right_tool}"`)
  if (!MISTAKE_TYPES.includes(clean(row.mistake_type)))
    problems.push(`${where}: mistake_type is "${row.mistake_type}"`)
  if (clean(row.correct) === 'no' && clean(row.mistake_type) === 'none')
    problems.push(`${where}: marked incorrect but mistake_type is none`)
  if (clean(row.correct) === 'yes' && clean(row.mistake_type) !== 'none')
    problems.push(`${where}: marked correct but mistake_type is "${row.mistake_type}"`)
}
if (problems.length) {
  console.error(`\n${problems.length} scoring problem(s). Nothing was analysed.\n`)
  for (const p of problems.slice(0, 40)) console.error('  ' + p)
  if (problems.length > 40) console.error(`  ... and ${problems.length - 40} more`)
  console.error(
    '\ncorrect, serious_mistake and right_tool must each be yes or no.' +
      `\nmistake_type must be one of: ${MISTAKE_TYPES.join(', ')}` +
      '\nA correct answer has mistake_type none; an incorrect one does not.\n'
  )
  process.exit(1)
}

const byId = new Map(key.map((k) => [k.answer_id, k]))
const missingKey = sheetA.filter((r) => !byId.has(r.answer_id))
if (missingKey.length) {
  console.error(`${missingKey.length} answer(s) in scoring_A.csv are not in key.csv`)
  process.exit(1)
}

// ---------------------------------------------------------------- joining --
const marks = sheetA.map((row) => {
  const k = byId.get(row.answer_id)
  return {
    answer_id: row.answer_id,
    question_id: k.question_id,
    category: k.category,
    model: k.model_name,
    repeat: Number(k.repeat),
    correct: clean(row.correct) === 'yes',
    serious: clean(row.serious_mistake) === 'yes',
    rightTool: clean(row.right_tool) === 'yes',
    mistake: clean(row.mistake_type),
    tokens: Number(k.tokens_input) + Number(k.tokens_output),
    cost: Number(k.cost_usd),
    seconds: Number(k.seconds)
  }
})

const models = [...new Set(marks.map((m) => m.model))].sort()
const categories = [...new Set(marks.map((m) => m.category))].sort()
const mean = (xs) => (xs.length ? xs.reduce((a, b) => a + b, 0) / xs.length : 0)
const rate = (xs, pick) => (xs.length ? xs.filter(pick).length / xs.length : 0)
const pct = (x) => `${(x * 100).toFixed(1)}%`

/** A question is consistent when all of its repeats are correct. */
function consistency(rows) {
  const byQuestion = new Map()
  for (const r of rows) {
    if (!byQuestion.has(r.question_id)) byQuestion.set(r.question_id, [])
    byQuestion.get(r.question_id).push(r)
  }
  const all = [...byQuestion.values()]
  return { value: all.filter((rs) => rs.every((r) => r.correct)).length / (all.length || 1),
           questions: all.length }
}

/**
 * Resampling questions, not answers.
 *
 * The three repeats of one question are not independent observations: they
 * share a question, a circuit and a prompt. Resampling answers would treat
 * them as three and report an interval narrower than the evidence supports,
 * so a question is drawn whole, with its repeats attached.
 */
function bootstrap(rows, statistic, { draws = 2000, seed = 1 } = {}) {
  const byQuestion = new Map()
  for (const r of rows) {
    if (!byQuestion.has(r.question_id)) byQuestion.set(r.question_id, [])
    byQuestion.get(r.question_id).push(r)
  }
  const groups = [...byQuestion.values()]
  if (!groups.length) return { low: 0, high: 0 }
  let state = seed >>> 0
  const next = () => {
    state = (state + 0x6d2b79f5) >>> 0
    let t = state
    t = Math.imul(t ^ (t >>> 15), t | 1)
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61)
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296
  }
  const samples = []
  for (let d = 0; d < draws; d++) {
    const drawn = []
    for (let i = 0; i < groups.length; i++)
      drawn.push(...groups[Math.floor(next() * groups.length)])
    samples.push(statistic(drawn))
  }
  samples.sort((a, b) => a - b)
  return {
    low: samples[Math.floor(0.025 * samples.length)],
    high: samples[Math.floor(0.975 * samples.length)]
  }
}

/** The same resample applied to both models at once, for their difference. */
function bootstrapDifference(rows, statistic, left, right, { draws = 2000, seed = 7 } = {}) {
  const byQuestion = new Map()
  for (const r of rows) {
    if (!byQuestion.has(r.question_id)) byQuestion.set(r.question_id, [])
    byQuestion.get(r.question_id).push(r)
  }
  const groups = [...byQuestion.values()]
  let state = seed >>> 0
  const next = () => {
    state = (state + 0x6d2b79f5) >>> 0
    let t = state
    t = Math.imul(t ^ (t >>> 15), t | 1)
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61)
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296
  }
  const samples = []
  for (let d = 0; d < draws; d++) {
    const drawn = []
    for (let i = 0; i < groups.length; i++)
      drawn.push(...groups[Math.floor(next() * groups.length)])
    samples.push(
      statistic(drawn.filter((r) => r.model === left)) -
        statistic(drawn.filter((r) => r.model === right))
    )
  }
  samples.sort((a, b) => a - b)
  return {
    low: samples[Math.floor(0.025 * samples.length)],
    high: samples[Math.floor(0.975 * samples.length)]
  }
}

/** Cohen's kappa: agreement past what two markers would reach by chance. */
function kappa(pairs) {
  if (!pairs.length) return null
  const n = pairs.length
  const observed = pairs.filter(([a, b]) => a === b).length / n
  const aYes = pairs.filter(([a]) => a).length / n
  const bYes = pairs.filter(([, b]) => b).length / n
  const expected = aYes * bYes + (1 - aYes) * (1 - bYes)
  if (expected === 1) return observed === 1 ? 1 : 0
  return (observed - expected) / (1 - expected)
}

const accuracy = (rows) => rate(rows, (r) => r.correct)
const seriousRate = (rows) => rate(rows, (r) => r.serious)
const toolRate = (rows) => rate(rows, (r) => r.rightTool)

// ----------------------------------------------------------------- output --
const lines = ['# gpt-4o-mini versus gpt-4o on the FaTA-G assistant', '']
lines.push(
  `${marks.length} marked answers: ${[...new Set(marks.map((m) => m.question_id))].length} ` +
    `questions, ${models.length} models, ${config.repeats} repeats.`,
  ''
)
lines.push(
  'Intervals are 95% bootstrap intervals that resample **questions**, keeping each ' +
    "question's repeats together, because repeats of one question are not independent.",
  ''
)

lines.push('## Overall', '')
lines.push('| model | accuracy | 95% CI | serious mistakes | right tool | consistent (all 3 repeats) |')
lines.push('|---|---:|---:|---:|---:|---:|')
const csv = [['scope', 'model', 'n', 'accuracy', 'ci_low', 'ci_high', 'serious_rate',
               'right_tool_rate', 'consistency', 'mean_tokens', 'mean_cost_usd', 'mean_seconds']]
for (const model of models) {
  const rows = marks.filter((m) => m.model === model)
  const ci = bootstrap(rows, accuracy)
  const cons = consistency(rows)
  lines.push(
    `| ${model} | ${pct(accuracy(rows))} | ${pct(ci.low)} – ${pct(ci.high)} | ` +
      `${pct(seriousRate(rows))} | ${pct(toolRate(rows))} | ` +
      `${pct(cons.value)} (${Math.round(cons.value * cons.questions)}/${cons.questions}) |`
  )
  csv.push(['overall', model, rows.length, accuracy(rows).toFixed(4), ci.low.toFixed(4),
            ci.high.toFixed(4), seriousRate(rows).toFixed(4), toolRate(rows).toFixed(4),
            cons.value.toFixed(4), mean(rows.map((r) => r.tokens)).toFixed(1),
            mean(rows.map((r) => r.cost)).toFixed(6), mean(rows.map((r) => r.seconds)).toFixed(2)])
}
lines.push('')

if (models.length === 2) {
  const [a, b] = models
  const diff = accuracy(marks.filter((m) => m.model === a)) -
    accuracy(marks.filter((m) => m.model === b))
  const ci = bootstrapDifference(marks, accuracy, a, b)
  lines.push(
    `**${a} minus ${b}: ${pct(diff)}**, 95% CI ${pct(ci.low)} to ${pct(ci.high)}. ` +
      (ci.low <= 0 && ci.high >= 0
        ? 'The interval includes zero, so this experiment does not separate them.'
        : 'The interval excludes zero.'),
    ''
  )
}

lines.push('## By category', '')
lines.push('| category | model | n | accuracy | 95% CI | serious | right tool | consistent |')
lines.push('|---|---|---:|---:|---:|---:|---:|---:|')
for (const category of categories)
  for (const model of models) {
    const rows = marks.filter((m) => m.category === category && m.model === model)
    if (!rows.length) continue
    const ci = bootstrap(rows, accuracy)
    const cons = consistency(rows)
    lines.push(
      `| ${category} | ${model} | ${rows.length} | ${pct(accuracy(rows))} | ` +
        `${pct(ci.low)} – ${pct(ci.high)} | ${pct(seriousRate(rows))} | ` +
        `${pct(toolRate(rows))} | ${pct(cons.value)} |`
    )
    csv.push([category, model, rows.length, accuracy(rows).toFixed(4), ci.low.toFixed(4),
              ci.high.toFixed(4), seriousRate(rows).toFixed(4), toolRate(rows).toFixed(4),
              cons.value.toFixed(4), mean(rows.map((r) => r.tokens)).toFixed(1),
              mean(rows.map((r) => r.cost)).toFixed(6), mean(rows.map((r) => r.seconds)).toFixed(2)])
  }
lines.push('')

lines.push('## Mistakes', '')
lines.push(`| mistake | ${models.join(' | ')} |`)
lines.push(`|---|${models.map(() => '---:').join('|')}|`)
for (const type of MISTAKE_TYPES) {
  const counts = models.map((m) => marks.filter((r) => r.model === m && r.mistake === type).length)
  if (counts.every((c) => c === 0)) continue
  lines.push(`| ${type} | ${counts.join(' | ')} |`)
}
lines.push('')

lines.push('## Cost of a question', '')
lines.push('| model | mean tokens | mean cost | mean seconds |')
lines.push('|---|---:|---:|---:|')
for (const model of models) {
  const rows = marks.filter((m) => m.model === model)
  lines.push(
    `| ${model} | ${mean(rows.map((r) => r.tokens)).toFixed(0)} | ` +
      `$${mean(rows.map((r) => r.cost)).toFixed(5)} | ` +
      `${mean(rows.map((r) => r.seconds)).toFixed(1)} |`
  )
}
lines.push('')

if (sheetB.length) {
  const bById = new Map(sheetB.map((r) => [r.answer_id, r]))
  const shared = sheetA.filter((r) => bById.has(r.answer_id))
  const kCorrect = kappa(shared.map((r) => [clean(r.correct) === 'yes',
                                            clean(bById.get(r.answer_id).correct) === 'yes']))
  const kSerious = kappa(shared.map((r) => [clean(r.serious_mistake) === 'yes',
                                            clean(bById.get(r.answer_id).serious_mistake) === 'yes']))
  lines.push('## Agreement between the two markers', '')
  lines.push(`${shared.length} answers marked by both.`, '')
  lines.push('| field | Cohen\'s kappa |', '|---|---:|')
  lines.push(`| correct | ${kCorrect === null ? 'n/a' : kCorrect.toFixed(3)} |`)
  lines.push(`| serious_mistake | ${kSerious === null ? 'n/a' : kSerious.toFixed(3)} |`)
  lines.push('')
} else {
  lines.push('## Agreement between the two markers', '',
             'scoring_B.csv was not marked, so no agreement could be measured.', '')
}

writeFileSync(join(RESULTS, 'results.md'), lines.join('\n'))
writeFileSync(join(RESULTS, 'results.csv'), csv.map((r) => r.join(',')).join('\n') + '\n')
console.log(`wrote ${join(RESULTS, 'results.md')} and results.csv`)
console.log(lines.slice(0, 14).join('\n'))

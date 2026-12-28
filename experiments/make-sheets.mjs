/**
 * Turns raw.jsonl into sheets a person can mark.
 *
 * The sheets carry no model name, repeat, tokens, cost or time: a marker who
 * can see which model produced an answer is no longer marking the answer. The
 * link lives in key.csv, which is only opened at analysis.
 */
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import {
  MISTAKE_TYPES, RAW, RESULTS, csvRow, loadConfig, loadQuestions, seededShuffle
} from './lib.mjs'

const EMPTY_COLUMNS = ['correct', 'serious_mistake', 'mistake_type', 'right_tool', 'comment']
/** Tool steps as a marker needs them: what was called, with what, and what came back. */
function toolSteps(calls) {
  if (!calls?.length) return '(no tools called)'
  return calls
    .map((call, i) => {
      const args = JSON.stringify(call.arguments ?? {})
      const result = String(call.result ?? '')
        .replace(/\s+/g, ' ')
        .slice(0, 300)
      return `${i + 1}. ${call.name}(${args.slice(0, 160)})${call.failed ? ' [FAILED]' : ''} -> ${result}`
    })
    .join('\n')
}

if (!existsSync(RAW)) {
  console.error(`no results at ${RAW}. Run the experiment first.`)
  process.exit(1)
}

const config = loadConfig()
const rows = readFileSync(RAW, 'utf8')
  .split('\n')
  .filter((l) => l.trim())
  .map((l) => JSON.parse(l))

const questions = new Map(loadQuestions().map((q) => [q.id, q]))
const unknown = rows.filter((r) => !questions.has(r.question_id))
if (unknown.length)
  console.warn(`skipping ${unknown.length} row(s) whose question is not in data/ (smoke runs?)`)
const scored = rows.filter((r) => questions.has(r.question_id))

// A stable id that says nothing about the model, and an order that groups
// nothing: a marker should not be able to infer the model from position.
const withIds = seededShuffle(
  scored.map((row, index) => ({ ...row, answer_id: `A${String(index + 1).padStart(4, '0')}` })),
  config.seed + 1
)

const header = [
  'answer_id', 'question', 'reference_answer', 'required_facts', 'scoring_notes',
  'expected_tools', 'agent_answer', 'tool_steps', ...EMPTY_COLUMNS
]

const sheetRow = (row) => {
  const q = questions.get(row.question_id)
  return csvRow([
    row.answer_id, q.question, q.reference_answer, q.required_facts, q.scoring_notes,
    q.expected_tools, row.answer, toolSteps(row.tool_calls), '', '', '', '', ''
  ])
}

writeFileSync(
  join(RESULTS, 'scoring_A.csv'),
  [csvRow(header), ...withIds.map(sheetRow)].join('\n') + '\n'
)

/**
 * A second marker sees a sample: five answers per category per model, so
 * agreement can be measured evenly rather than wherever the sample happened
 * to fall. The model decides the sample but never appears in the sheet.
 */
const perCell = 5
const buckets = new Map()
for (const row of withIds) {
  const key = `${row.category}|${row.model_name}`
  if (!buckets.has(key)) buckets.set(key, [])
  buckets.get(key).push(row)
}
const sample = []
for (const [, rowsInCell] of [...buckets].sort(([a], [b]) => a.localeCompare(b)))
  sample.push(...seededShuffle(rowsInCell, config.seed + 2).slice(0, perCell))

writeFileSync(
  join(RESULTS, 'scoring_B.csv'),
  [csvRow(header), ...seededShuffle(sample, config.seed + 3).map(sheetRow)].join('\n') + '\n'
)

// The only place answer_id meets the model. Kept apart so the sheets cannot
// leak it, and read only when the scores are analysed.
writeFileSync(
  join(RESULTS, 'key.csv'),
  [
    csvRow(['answer_id', 'chat_id', 'question_id', 'category', 'model_name', 'model', 'repeat',
            'tokens_input', 'tokens_output', 'model_calls', 'cost_usd', 'seconds', 'outcome']),
    ...withIds.map((r) =>
      csvRow([r.answer_id, r.chat_id, r.question_id, r.category, r.model_name, r.model, r.repeat,
              r.tokens?.input ?? 0, r.tokens?.output ?? 0, r.model_calls ?? 0,
              r.cost_usd ?? 0, r.seconds ?? 0, r.outcome]))
  ].join('\n') + '\n'
)

console.log(`scoring_A.csv  ${withIds.length} answers`)
console.log(`scoring_B.csv  ${sample.length} answers (${perCell} per category per model)`)
console.log(`key.csv        ${withIds.length} rows, the only link to the model`)
console.log(`\nmistake_type must be one of: ${MISTAKE_TYPES.join(', ')}`)
console.log('correct, serious_mistake and right_tool are yes or no.')

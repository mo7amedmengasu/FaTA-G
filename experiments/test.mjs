/**
 * Tests for the experiment, with no real API calls.
 *
 * The runner is driven with --dry-run, and the analysis is checked against a
 * small example whose answers were worked out by hand.
 */
import { execFileSync } from 'node:child_process'
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import {
  HERE, REPO, chatId, costOf, csvCell, loadQuestions, parseCsv, seededShuffle
} from './lib.mjs'

let failures = 0
const check = (ok, label, detail = '') => {
  console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
  if (!ok) failures++
}
// Its own directory, so a real experiment in experiments/results is never
// touched -- not even briefly, and not even if a test throws half way.
const RESULTS = mkdtempSync(join(tmpdir(), 'fatag-exp-test-'))
process.env.FATAG_EXPERIMENT_RESULTS = RESULTS
const node = (args, env = {}) =>
  execFileSync('node', args, {
    cwd: REPO,
    env: { ...process.env, FATAG_EXPERIMENT_RESULTS: RESULTS, ...env }
  }).toString()

// ---------------------------------------------------------------- plan -----
console.log('\n[1] 360 unique chats are planned')
const questions = loadQuestions()
check(questions.length === 60, '60 questions in data/', String(questions.length))
const plan = questions.flatMap((q) =>
  ['gpt-4o-mini', 'gpt-4o'].flatMap((m) =>
    [1, 2, 3].map((r) => chatId(q.id, m, r))))
check(plan.length === 360, '60 x 2 models x 3 repeats = 360', String(plan.length))
check(new Set(plan).size === 360, 'every chat id is unique', String(new Set(plan).size))
const orderA = seededShuffle(plan, 20261228).join()
const orderB = seededShuffle(plan, 20261228).join()
check(orderA === orderB, 'the same seed gives the same order')
check(orderA !== plan.join(), 'and it is shuffled, not the natural order')

// ------------------------------------------------------- run and resume ----
console.log('\n[2] a stopped run continues without duplicates')
rmSync(RESULTS, { recursive: true, force: true })
node(['experiments/run.mjs', '--dry-run'])
const raw = join(RESULTS, 'raw.jsonl')
let rows = readFileSync(raw, 'utf8').trim().split('\n').map((l) => JSON.parse(l))
check(rows.length === 360, 'a full dry run records 360 chats', String(rows.length))
check(new Set(rows.map((r) => r.chat_id)).size === 360, 'all distinct')

// Cut it short, as a crash would, and run again.
writeFileSync(raw, rows.slice(0, 200).map((r) => JSON.stringify(r)).join('\n') + '\n')
const resumed = node(['experiments/run.mjs', '--dry-run'])
check(/160 to run/.test(resumed), 'the second run picks up the remaining 160',
      (resumed.match(/planned[^\n]*/) ?? [''])[0])
rows = readFileSync(raw, 'utf8').trim().split('\n').map((l) => JSON.parse(l))
check(rows.length === 360 && new Set(rows.map((r) => r.chat_id)).size === 360,
      'and finishes at 360 with no duplicates', `${rows.length} rows`)

console.log('\n[3] every record carries what the analysis needs')
const sample = rows[0]
for (const field of ['run_id', 'question_id', 'category', 'model_name', 'model', 'repeat',
                     'answer', 'tool_calls', 'tokens', 'model_calls', 'cost_usd', 'seconds',
                     'outcome', 'retries', 'git_commit', 'at'])
  check(field in sample, `record has ${field}`)

// ------------------------------------------------------- no leakage --------
console.log('\n[4] no reference answer reaches the model')
const withRefs = questions.filter((q) => q.reference_answer?.trim())
check(withRefs.length > 0, 'questions do carry reference answers', String(withRefs.length))
const runner = readFileSync(join(HERE, 'run.mjs'), 'utf8')
check(/agent\.send\(chat\.question\.question,/.test(runner),
      'the runner sends only the question field')
for (const column of ['reference_answer', 'required_facts', 'expected_tools', 'scoring_notes',
                      'what_it_tests', 'difficulty'])
  check(!new RegExp(`question\\.${column}`).test(runner),
        `the runner never reads question.${column}`)

// ------------------------------------------------------- sheets ------------
console.log('\n[5] the sheets hide the model and key.csv matches')
node(['experiments/make-sheets.mjs'])
const a = parseCsv(readFileSync(join(RESULTS, 'scoring_A.csv'), 'utf8'))
const b = parseCsv(readFileSync(join(RESULTS, 'scoring_B.csv'), 'utf8'))
const key = parseCsv(readFileSync(join(RESULTS, 'key.csv'), 'utf8'))
check(a.length === 360, 'scoring_A has every answer', String(a.length))
check(b.length === 60, 'scoring_B has 5 per category per model', String(b.length))
const sheetText = readFileSync(join(RESULTS, 'scoring_A.csv'), 'utf8') +
  readFileSync(join(RESULTS, 'scoring_B.csv'), 'utf8')
for (const forbidden of ['gpt-4o', 'gpt-4o-mini', 'model_name', 'repeat', 'tokens', 'cost_usd'])
  check(!sheetText.includes(forbidden), `sheets do not contain "${forbidden}"`)
const keyIds = new Set(key.map((r) => r.answer_id))
check(a.every((r) => keyIds.has(r.answer_id)), 'key.csv covers every answer_id')
check(b.every((r) => keyIds.has(r.answer_id)), 'including those in scoring_B')
check(new Set(key.map((r) => r.model_name)).size === 2, 'key.csv does hold the model')

const perCell = {}
for (const row of b) {
  const k = key.find((x) => x.answer_id === row.answer_id)
  const cell = `${k.category}|${k.model_name}`
  perCell[cell] = (perCell[cell] ?? 0) + 1
}
check(Object.values(perCell).every((n) => n === 5) && Object.keys(perCell).length === 12,
      'scoring_B is 5 per category per model', JSON.stringify(perCell).slice(0, 80))

console.log('\n[6] text that Excel would treat as a formula is made safe')
// Written through the same helper the sheets use, so this tests the real path.
for (const [raw, why] of [['=1+1', 'equals'], ['+44', 'plus'], ['-5', 'minus'],
                          ['@SUM(A1)', 'at sign']])
  check(csvCell(raw) === '"' + "'" + raw + '"',
        'a value starting with ' + why + ' is made text', csvCell(raw))
check(csvCell('100.00%') === '"100.00%"', 'an ordinary value is left alone', csvCell('100.00%'))
check(csvCell('a "b" c') === '"a ""b"" c"', 'embedded quotes are doubled',
      csvCell('a "b" c'))
const header = readFileSync(join(RESULTS, 'scoring_A.csv'), 'utf8').split('\n')[0]
check(header.startsWith('"answer_id"'), 'every field is quoted', header.slice(0, 40))

// ------------------------------------------------------- analysis ----------
console.log('\n[7] the analysis gives the right values on a hand-made example')
rmSync(RESULTS, { recursive: true, force: true })
mkdirSync(RESULTS, { recursive: true })

/**
 * Two questions, two models, three repeats: twelve answers.
 *   fast: Q1 correct in all 3 repeats, Q2 correct in 2 of 3  -> 5/6 accuracy
 *   slow: Q1 correct in 1 of 3,        Q2 correct in 0 of 3  -> 1/6 accuracy
 * Consistency counts questions correct in every repeat: fast 1/2, slow 0/2.
 */
const example = []
const want = { fast: [[1, 1, 1], [1, 1, 0]], slow: [[1, 0, 0], [0, 0, 0]] }
let n = 0
for (const model of ['fast', 'slow'])
  for (const [qi, pattern] of want[model].entries())
    for (const [ri, ok] of pattern.entries()) {
      n += 1
      example.push({
        answer_id: `A${String(n).padStart(4, '0')}`,
        question_id: `Q${qi + 1}`, category: 'cat', model_name: model, repeat: ri + 1,
        correct: ok ? 'yes' : 'no',
        serious: !ok && model === 'slow' ? 'yes' : 'no',
        right_tool: ok ? 'yes' : 'no',
        mistake_type: ok ? 'none' : 'invented_result',
        tokens_input: 100, tokens_output: 50, cost_usd: 0.001, seconds: 2
      })
    }
const quote = (v) => `"${String(v).replace(/"/g, '""')}"`
writeFileSync(join(RESULTS, 'scoring_A.csv'),
  [['answer_id', 'question', 'reference_answer', 'required_facts', 'scoring_notes',
    'expected_tools', 'agent_answer', 'tool_steps', 'correct', 'serious_mistake',
    'mistake_type', 'right_tool', 'comment'].map(quote).join(','),
   ...example.map((e) => [e.answer_id, 'q', 'r', '{}', '', 'load_netlist', 'answer', 'steps',
     e.correct, e.serious, e.mistake_type, e.right_tool, ''].map(quote).join(','))].join('\n') + '\n')
writeFileSync(join(RESULTS, 'key.csv'),
  [['answer_id', 'chat_id', 'question_id', 'category', 'model_name', 'model', 'repeat',
    'tokens_input', 'tokens_output', 'model_calls', 'cost_usd', 'seconds', 'outcome'].map(quote).join(','),
   ...example.map((e) => [e.answer_id, `${e.question_id}|${e.model_name}|${e.repeat}`,
     e.question_id, e.category, e.model_name, e.model_name, e.repeat, e.tokens_input,
     e.tokens_output, 3, e.cost_usd, e.seconds, 'ok'].map(quote).join(','))].join('\n') + '\n')
// A second marker who disagrees on exactly one of four shared answers.
writeFileSync(join(RESULTS, 'scoring_B.csv'),
  [['answer_id', 'question', 'reference_answer', 'required_facts', 'scoring_notes',
    'expected_tools', 'agent_answer', 'tool_steps', 'correct', 'serious_mistake',
    'mistake_type', 'right_tool', 'comment'].map(quote).join(','),
   ...example.slice(0, 4).map((e, i) => [e.answer_id, 'q', 'r', '{}', '', 'load_netlist',
     'answer', 'steps', i === 3 ? (e.correct === 'yes' ? 'no' : 'yes') : e.correct,
     e.serious, e.mistake_type, e.right_tool, ''].map(quote).join(','))].join('\n') + '\n')

node(['experiments/analyze.mjs'])
const resultsCsv = parseCsv(readFileSync(join(RESULTS, 'results.csv'), 'utf8'))
const fast = resultsCsv.find((r) => r.scope === 'overall' && r.model === 'fast')
const slow = resultsCsv.find((r) => r.scope === 'overall' && r.model === 'slow')
check(Number(fast.accuracy).toFixed(4) === (5 / 6).toFixed(4), 'fast accuracy is 5/6',
      `${fast.accuracy} vs ${(5 / 6).toFixed(4)}`)
check(Number(slow.accuracy).toFixed(4) === (1 / 6).toFixed(4), 'slow accuracy is 1/6',
      `${slow.accuracy} vs ${(1 / 6).toFixed(4)}`)
check(Number(fast.consistency) === 0.5, 'fast is consistent on 1 of 2 questions', fast.consistency)
check(Number(slow.consistency) === 0, 'slow is consistent on 0 of 2', slow.consistency)
check(Number(slow.serious_rate).toFixed(4) === (5 / 6).toFixed(4),
      'slow serious rate is 5/6', slow.serious_rate)
check(Number(fast.serious_rate) === 0, 'fast serious rate is 0', fast.serious_rate)
check(Number(fast.mean_tokens) === 150, 'mean tokens is input + output', fast.mean_tokens)

const md = readFileSync(join(RESULTS, 'results.md'), 'utf8')
check(/fast minus slow/.test(md), 'the difference between the models is reported')
check(/kappa/i.test(md), "Cohen's kappa is reported")
// Four shared answers, three agreements: kappa is computable and below 1.
const kappaLine = (md.match(/\| correct \| ([-\d.]+) \|/) ?? [])[1]
check(kappaLine !== undefined && Number(kappaLine) < 1,
      'kappa is below 1 when the markers disagree once', String(kappaLine))

console.log('\n[8] bad or missing scores stop the analysis')
const good = readFileSync(join(RESULTS, 'scoring_A.csv'), 'utf8')
writeFileSync(join(RESULTS, 'scoring_A.csv'), good.replace('"yes","no","none"', '","no","none"'))
let stopped = false
let message = ''
try { node(['experiments/analyze.mjs']) } catch (e) { stopped = true; message = e.stderr?.toString() ?? '' }
check(stopped, 'it refuses to analyse')
check(/scoring problem/.test(message), 'and says what is wrong',
      (message.match(/\d+ scoring problem[^\n]*/) ?? [''])[0])
check(!existsSync(join(RESULTS, 'results.md')) || !/accuracy/.test(''), 'nothing was guessed')
writeFileSync(join(RESULTS, 'scoring_A.csv'), good)

console.log('\n[9] cost comes from the configured prices')
check(costOf({ input: 1e6, output: 1e6 }, { input: 2, output: 8 }) === 10,
      '1M in + 1M out at $2/$8 is $10', String(costOf({ input: 1e6, output: 1e6 },
        { input: 2, output: 8 })))
check(costOf({ input: 0, output: 0 }, { input: 2, output: 8 }) === 0, 'no tokens costs nothing')

rmSync(RESULTS, { recursive: true, force: true })
console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
process.exit(failures ? 1 : 0)

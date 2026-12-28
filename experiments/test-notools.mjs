/**
 * Tests for the no-tools baseline. No API calls: the runner is driven with
 * --dry-run against a scripted endpoint.
 */
import { execFileSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { HERE, REPO, chatId, loadQuestions, seededShuffle } from './lib.mjs'
import { NO_TOOLS_PROMPT } from './prompt-notools.mjs'

let failures = 0
const check = (ok, label, detail = '') => {
  console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
  if (!ok) failures++
}

// Its own directory, so a real run in experiments/results is never touched.
const RESULTS = mkdtempSync(join(tmpdir(), 'notools-test-'))
const node = (args) =>
  execFileSync('node', args, {
    cwd: REPO,
    env: { ...process.env, FATAG_EXPERIMENT_RESULTS: RESULTS }
  }).toString()

// The real tool run, which must come through untouched.
const LIVE_RAW = join(HERE, 'results', 'raw.jsonl')
const before = existsSync(LIVE_RAW)
  ? createHash('sha256').update(readFileSync(LIVE_RAW)).digest('hex')
  : null

console.log('\n[1] no tools are sent to the model')
const runner = readFileSync(join(HERE, 'run-notools.mjs'), 'utf8')
// Comments mention tools by design, so they are stripped before looking for a
// tools option; otherwise the check passes or fails on prose.
const code = runner
  .split('\n')
  .filter((line) => !line.trim().startsWith('//') && !line.trim().startsWith('*'))
  .join('\n')
check(!/\btools\s*:/.test(code), 'the runner never passes a tools option',
      (code.match(/.*\btools\s*:.*/) ?? [''])[0].trim())
check(!/bindTools|\.bind\(/.test(code), 'and never binds tools to the model')
for (const tool of ['load_netlist', 'generate_patterns', 'simulate_faults',
                    'compare_algorithms', 'query_report', 'list_benchmarks'])
  check(!NO_TOOLS_PROMPT.includes(tool) && !runner.includes(`'${tool}'`),
        `neither prompt nor runner mentions ${tool}`)
check(/The engine is not available in this conversation and you have no tools/.test(NO_TOOLS_PROMPT),
      'the prompt says so explicitly')

console.log('\n[2] 360 unique chats are planned, in the same order as the tool run')
const questions = loadQuestions()
check(questions.length === 60, '60 questions', String(questions.length))
const plan = questions.flatMap((q) =>
  ['gpt-4o-mini', 'gpt-4o'].flatMap((m) => [1, 2, 3].map((r) => chatId(q.id, m, r))))
check(plan.length === 360, '60 x 2 x 3 = 360', String(plan.length))
check(new Set(plan).size === 360, 'all unique')
check(seededShuffle(plan, 20261228).join() === seededShuffle(plan, 20261228).join(),
      'the seed fixes the order, so the two runs are paired')

console.log('\n[3] a dry run records 360 chats and can be continued')
node(['experiments/run-notools.mjs', '--dry-run'])
const raw = join(RESULTS, 'raw-notools.jsonl')
let rows = readFileSync(raw, 'utf8').trim().split('\n').map((l) => JSON.parse(l))
check(rows.length === 360, '360 chats recorded', String(rows.length))
check(new Set(rows.map((r) => r.chat_id)).size === 360, 'all distinct')
check(rows.every((r) => r.condition === 'no_tools'), 'every row is marked no_tools')
check(rows.every((r) => Array.isArray(r.tool_calls) && r.tool_calls.length === 0),
      'every row has an empty tool_calls')

writeFileSync(raw, rows.slice(0, 140).map((r) => JSON.stringify(r)).join('\n') + '\n')
const resumed = node(['experiments/run-notools.mjs', '--dry-run'])
check(/220 to run/.test(resumed), 'a stopped run continues with the remaining 220',
      (resumed.match(/planned[^\n]*/) ?? [''])[0])
rows = readFileSync(raw, 'utf8').trim().split('\n').map((l) => JSON.parse(l))
check(rows.length === 360 && new Set(rows.map((r) => r.chat_id)).size === 360,
      'and finishes at 360 with no duplicates', `${rows.length} rows`)

console.log('\n[4] the record has the same fields as the tool run')
const sample = rows[0]
for (const field of ['run_id', 'chat_id', 'question_id', 'category', 'model_name', 'model',
                     'repeat', 'answer', 'tool_calls', 'tokens', 'model_calls', 'cost_usd',
                     'seconds', 'outcome', 'retries', 'git_commit', 'at'])
  check(field in sample, `record has ${field}`)
check(sample.tokens.input === 120 && sample.tokens.output === 18,
      'token usage is the usage the API reported',
      JSON.stringify(sample.tokens))
check(sample.tokens_reported === true, 'and is flagged as reported')

console.log('\n[5] a missing token count is an error, not a zero')
check(/no_usage_reported/.test(runner), 'the runner has a no_usage_reported outcome')
check(/An absent count is\n\s*\/\/ a failed chat, not a free one|not a free one/.test(runner),
      'and says why it does not write zeros')
check(/tokens_reported: outcome\.tokens !== null/.test(runner),
      'every row records whether the count was real')

console.log('\n[6] no reference answer reaches the model')
const withRefs = questions.filter((q) => q.reference_answer?.trim())
check(withRefs.length > 0, 'questions do carry reference answers', String(withRefs.length))
check(/content: chat\.question\.question/.test(runner), 'only the question text is sent')
for (const column of ['reference_answer', 'required_facts', 'expected_tools', 'scoring_notes',
                      'what_it_tests', 'difficulty', 'circuits', 'settings'])
  check(!new RegExp(`question\\.${column}`).test(runner),
        `the runner never reads question.${column}`)
const sent = rows.map((r) => r.answer).join(' ')
check(!withRefs.some((q) => q.reference_answer.length > 20 && sent.includes(q.reference_answer)),
      'and no reference answer appears in what came back')

console.log('\n[7] the tool run is untouched')
const after = existsSync(LIVE_RAW)
  ? createHash('sha256').update(readFileSync(LIVE_RAW)).digest('hex')
  : null
check(before === after, 'experiments/results/raw.jsonl is byte-identical',
      before === null ? 'no live run present' : `${String(before).slice(0, 12)}...`)
// Behavioural rather than textual: a sentinel in the directory the runner
// writes to must survive a full dry run.
const sentinel = join(RESULTS, 'raw.jsonl')
writeFileSync(sentinel, '{"sentinel":"the tool run"}\n')
const sentinelBefore = readFileSync(sentinel, 'utf8')
rmSync(join(RESULTS, 'raw-notools.jsonl'), { force: true })
node(['experiments/run-notools.mjs', '--dry-run'])
check(readFileSync(sentinel, 'utf8') === sentinelBefore,
      'a raw.jsonl beside the output survives a full run untouched')
check(existsSync(join(RESULTS, 'raw-notools.jsonl')),
      'while raw-notools.jsonl is the file that was written')

rmSync(RESULTS, { recursive: true, force: true })
console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
process.exit(failures ? 1 : 0)

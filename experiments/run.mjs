/**
 * Runs every question through the assistant, once per model per repeat, and
 * appends one line per chat to results/raw.jsonl.
 *
 * Each chat gets a new agent and an empty workspace, so nothing a question
 * leaves behind can answer the next one. Chats run one at a time: the engine
 * is CPU-bound and parallel runs would make the timings meaningless.
 *
 *   node experiments/run.mjs                 the real experiment
 *   node experiments/run.mjs --dry-run       a scripted model, no API calls
 *   node experiments/run.mjs --smoke         three questions not in data/
 *   node experiments/run.mjs --max-cost 5    stop before spending more
 */
import { appendFileSync, existsSync, mkdirSync, mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { createServer } from 'node:http'
import {
  BUNDLE, RAW, REPO, RESULTS, chatId, completedChats, costOf, gitCommit,
  loadConfig, loadQuestions, readEnv, seededShuffle, uncommittedCode
} from './lib.mjs'

const argv = process.argv.slice(2)
const has = (flag) => argv.includes(flag)
const valueOf = (flag, fallback) => {
  const i = argv.indexOf(flag)
  return i >= 0 && argv[i + 1] ? Number(argv[i + 1]) : fallback
}
const DRY = has('--dry-run')
const SMOKE = has('--smoke')
const MAX_COST = valueOf('--max-cost', Infinity)

/** Questions used only to check the pipeline. Deliberately not from data/. */
const SMOKE_QUESTIONS = [
  { id: 'SMOKE1', category: 'smoke', question: 'How many primary inputs does c17 have?' },
  { id: 'SMOKE2', category: 'smoke', question: 'List the circuits you can analyse.' },
  { id: 'SMOKE3', category: 'smoke', question: 'What does test coverage mean?' }
]

const fail = (message) => { console.error(`\n${message}\n`); process.exit(1) }

if (!existsSync(BUNDLE))
  fail(
    `the agent bundle is missing: ${BUNDLE}\n` +
      'Build it with:\n' +
      '  cd desktop_app && npx esbuild src/main/agent/graph.ts --bundle --platform=node \\\n' +
      '    --format=esm --packages=external --outfile=test/agent-bundle.mjs'
  )

// Results carry a commit. A dirty tree would label them with code that is not
// what ran. A dry run records nothing worth labelling, so it is exempt.
if (!DRY) {
  const dirty = uncommittedCode()
  if (dirty.length)
    fail(
      'the working tree has uncommitted code changes, so results could not be tied to a commit:\n' +
        dirty.map((p) => `  ${p}`).join('\n') +
        '\nCommit them first, or use --dry-run.'
    )
}

const config = loadConfig()   // throws, with instructions, while prices are unset
const { FatagAgent } = await import(BUNDLE)

const env = readEnv()
const apiKey = env.OPENAI_API_KEY ?? process.env.OPENAI_API_KEY
if (!DRY && !apiKey) fail('no OPENAI_API_KEY in .env')

// Tracing is off: 360 chats would flood the project, and the experiment's
// record is raw.jsonl, not a dashboard.
delete process.env.LANGSMITH_TRACING
delete process.env.LANGSMITH_API_KEY
process.env.LANGSMITH_TRACING = 'false'

mkdirSync(RESULTS, { recursive: true })

/** A scripted endpoint for --dry-run: no network, no cost, fixed answers. */
async function startMockModel(port) {
  let n = 0
  const server = createServer((req, res) => {
    let body = ''
    req.on('data', (c) => (body += c))
    req.on('end', () => {
      const payload = JSON.parse(body || '{}')
      const id = `dry-${++n}`
      const frame = (delta, finish = null) => `data: ${JSON.stringify({
        id, object: 'chat.completion.chunk', created: 1, model: payload.model,
        choices: [{ index: 0, delta, finish_reason: finish }]
      })}\n\n`
      res.writeHead(200, { 'Content-Type': 'text/event-stream' })
      res.write(frame({ role: 'assistant', content: '' }))
      for (const word of 'a dry run answer'.split(' ')) res.write(frame({ content: word + ' ' }))
      res.write(frame({}, 'stop'))
      res.write(`data: ${JSON.stringify({ id, object: 'chat.completion.chunk', created: 1,
        model: payload.model, choices: [],
        usage: { prompt_tokens: 10, completion_tokens: 5, total_tokens: 15 } })}\n\n`)
      res.write('data: [DONE]\n\n')
      res.end()
    })
  })
  await new Promise((r) => server.listen(port, r))
  return server
}

const questions = SMOKE ? SMOKE_QUESTIONS : loadQuestions()
const repeats = SMOKE ? 1 : config.repeats

/** Every chat that should exist, then shuffled once by the fixed seed. */
const plan = seededShuffle(
  questions.flatMap((q) =>
    config.models.flatMap((m) =>
      Array.from({ length: repeats }, (_, i) => ({
        chat_id: chatId(q.id, m.name, i + 1),
        question: q,
        model: m,
        repeat: i + 1
      }))
    )
  ),
  config.seed
)

const done = completedChats()
const todo = plan.filter((c) => !done.has(c.chat_id))
console.log(`planned ${plan.length} chats, ${done.size} already done, ${todo.length} to run`)
if (DRY) console.log('dry run: a scripted model, no API calls, no cost')
if (!todo.length) { console.log('nothing to do'); process.exit(0) }

const mock = DRY ? await startMockModel(8790) : null
const commit = gitCommit()
let spent = 0

/** Errors worth another attempt: the network or the service, never the answer. */
function worthRetrying(error) {
  const text = `${error?.message ?? error}`.toLowerCase()
  const status = error?.status ?? error?.response?.status
  if ([408, 409, 429, 500, 502, 503, 504].includes(Number(status))) return true
  return /rate limit|timeout|timed out|econnreset|econnrefused|enotfound|socket hang up|network|fetch failed|overloaded|service unavailable|bad gateway/.test(
    text
  )
}

const wait = (ms) => new Promise((r) => setTimeout(r, ms))

/** One chat, start to finish, in its own agent and workspace. */
async function runChat(chat) {
  const workspace = mkdtempSync(join(tmpdir(), 'exp-ws-'))
  const started = Date.now()
  const controller = new AbortController()
  const timer = setTimeout(() => controller.abort(), config.chat_timeout_seconds * 1000)
  let agent = null
  const record = {
    tool_calls: [], tokens: { input: 0, output: 0, total: 0 }, model_calls: 0,
    answer: '', outcome: 'ok', error: null
  }

  try {
    agent = await FatagAgent.create(
      {
        apiKey: DRY ? 'dry' : apiKey,
        model: chat.model.model,
        ...(DRY ? { baseUrl: 'http://127.0.0.1:8790/v1' } : {})
      },
      {
        serverEntry: join(REPO, 'ai_agent/dist/server/index.js'),
        binary: join(REPO, 'build/release/fata-g'),
        benchmarkRoots: [join(REPO, 'benchmarks')],
        workspaceRoot: workspace
      }
    )

    // Only the question text. No reference answer, no required facts, no
    // expected tools: the agent must not be told what it is being marked on.
    for await (const event of agent.send(chat.question.question, [], controller.signal)) {
      if (event.type === 'token') record.answer += event.text
      else if (event.type === 'error') { record.outcome = 'agent_error'; record.error = event.message }
    }
    if (controller.signal.aborted) { record.outcome = 'timeout'; record.error = 'chat timed out' }

    const turn = agent.lastTurn ?? {}
    record.tool_calls = (turn.toolCalls ?? []).map((t) => ({
      name: t.name, arguments: t.arguments, result: t.result ?? null, failed: Boolean(t.failed)
    }))
    record.tokens = turn.tokens ?? record.tokens
    record.model_calls = turn.modelCalls ?? 0
  } finally {
    clearTimeout(timer)
    await agent?.close().catch(() => undefined)
    rmSync(workspace, { recursive: true, force: true })
  }
  record.seconds = Number(((Date.now() - started) / 1000).toFixed(3))
  return record
}

for (const [index, chat] of todo.entries()) {
  if (spent >= MAX_COST) {
    console.log(`\nstopping: spent $${spent.toFixed(4)}, which reaches --max-cost ${MAX_COST}`)
    break
  }

  let attempt = 0
  let retries = 0
  let outcome = null
  // Retries are for the transport, not the content. A wrong-looking answer is
  // a result and is recorded as one.
  while (attempt <= config.max_retries) {
    try {
      outcome = await runChat(chat)
      break
    } catch (error) {
      if (attempt >= config.max_retries || !worthRetrying(error)) {
        outcome = {
          tool_calls: [], tokens: { input: 0, output: 0, total: 0 }, model_calls: 0,
          answer: '', outcome: worthRetrying(error) ? 'retries_exhausted' : 'error',
          error: `${error?.message ?? error}`.slice(0, 500), seconds: 0
        }
        break
      }
      retries += 1
      attempt += 1
      const pause = Math.min(60, 2 ** attempt) * 1000
      console.log(`  retry ${retries}/${config.max_retries} in ${pause / 1000}s: ${error?.message}`)
      await wait(pause)
    }
  }

  const cost = DRY ? 0 : costOf(outcome.tokens, chat.model.price_per_million)
  spent += cost
  appendFileSync(
    RAW,
    JSON.stringify({
      run_id: `${commit.slice(0, 8)}-${config.seed}`,
      chat_id: chat.chat_id,
      question_id: chat.question.id,
      category: chat.question.category,
      model_name: chat.model.name,
      model: chat.model.model,
      repeat: chat.repeat,
      answer: outcome.answer,
      tool_calls: outcome.tool_calls,
      tokens: outcome.tokens,
      model_calls: outcome.model_calls,
      cost_usd: cost,
      seconds: outcome.seconds,
      outcome: outcome.outcome,
      error: outcome.error,
      retries,
      git_commit: commit,
      at: new Date().toISOString()
    }) + '\n'
  )

  const n = String(index + 1).padStart(String(todo.length).length)
  console.log(
    `${n}/${todo.length}  ${chat.chat_id.padEnd(28)} ${outcome.outcome.padEnd(16)} ` +
      `${String(outcome.seconds).padStart(7)}s  $${cost.toFixed(5)}  total $${spent.toFixed(4)}`
  )
}

mock?.close()
console.log(`\ndone. ${completedChats().size} chats recorded in ${RAW}`)
console.log(`spent $${spent.toFixed(4)} this session`)

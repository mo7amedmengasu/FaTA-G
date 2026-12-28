/**
 * The no-tools baseline: the same 60 questions, the same two models, the same
 * three repeats, with the engine taken away.
 *
 * It answers a question the main run cannot. When the assistant is right we
 * cannot tell whether the engine supplied the answer or the model already knew
 * it; when it is wrong we cannot tell whether the tools misled it or it would
 * have been wrong anyway. This is the floor to measure the tools against.
 *
 * Everything that could differ between the two runs and is not the tools is
 * taken from the same place: the models, the prices, the repeats, the seed and
 * therefore the order, the timeout and the retry rules all come from lib.mjs
 * and config.json.
 *
 *   node experiments/run-notools.mjs              the baseline
 *   node experiments/run-notools.mjs --dry-run    a scripted model, no cost
 *   node experiments/run-notools.mjs --smoke      three questions not in data/
 *   node experiments/run-notools.mjs --max-cost 5 stop before spending more
 */
import { appendFileSync, existsSync, mkdirSync } from 'node:fs'
import { join } from 'node:path'
import { createServer } from 'node:http'
import {
  REPO, RESULTS, chatId, completedChats, costOf, gitCommit, loadConfig,
  loadQuestions, readEnv, seededShuffle, uncommittedCode
} from './lib.mjs'
import { NO_TOOLS_PROMPT } from './prompt-notools.mjs'

/** Its own file. The tool run's record is never touched. */
export const RAW_NOTOOLS = join(RESULTS, 'raw-notools.jsonl')

const argv = process.argv.slice(2)
const has = (flag) => argv.includes(flag)
const valueOf = (flag, fallback) => {
  const i = argv.indexOf(flag)
  return i >= 0 && argv[i + 1] ? Number(argv[i + 1]) : fallback
}
const DRY = has('--dry-run')
const SMOKE = has('--smoke')
const MAX_COST = valueOf('--max-cost', Infinity)
const PORT = 8795

/** The same three questions the tool runner smokes with, and not from data/. */
const SMOKE_QUESTIONS = [
  { id: 'SMOKE1', category: 'smoke', question: 'How many primary inputs does c17 have?' },
  { id: 'SMOKE2', category: 'smoke', question: 'List the circuits you can analyse.' },
  { id: 'SMOKE3', category: 'smoke', question: 'What does test coverage mean?' }
]

const fail = (message) => { console.error(`\n${message}\n`); process.exit(1) }

if (!DRY) {
  const dirty = uncommittedCode()
  if (dirty.length)
    fail(
      'the working tree has uncommitted code changes, so results could not be tied to a commit:\n' +
        dirty.map((p) => `  ${p}`).join('\n') +
        '\nCommit them first, or use --dry-run.'
    )
}

const config = loadConfig()
const env = readEnv()
const apiKey = env.OPENAI_API_KEY ?? process.env.OPENAI_API_KEY
if (!DRY && !apiKey) fail('no OPENAI_API_KEY in .env')

// The baseline measures the model, not the tracing stack.
process.env.LANGSMITH_TRACING = 'false'
delete process.env.LANGSMITH_API_KEY

const { ChatOpenAI } = await import(
  join(REPO, 'desktop_app/node_modules/@langchain/openai/dist/index.js')
)

mkdirSync(RESULTS, { recursive: true })

/** A scripted endpoint for --dry-run: no network, no cost, usage reported. */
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
      for (const word of 'a dry run answer with no tools'.split(' '))
        res.write(frame({ content: word + ' ' }))
      res.write(frame({}, 'stop'))
      res.write(`data: ${JSON.stringify({
        id, object: 'chat.completion.chunk', created: 1, model: payload.model, choices: [],
        usage: { prompt_tokens: 120, completion_tokens: 18, total_tokens: 138 }
      })}\n\n`)
      res.write('data: [DONE]\n\n')
      res.end()
    })
  })
  await new Promise((r) => server.listen(port, r))
  return server
}

const questions = SMOKE ? SMOKE_QUESTIONS : loadQuestions()
const repeats = SMOKE ? 1 : config.repeats

// The same plan and the same shuffle as the tool run, so the two are paired.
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

const done = completedChats(RAW_NOTOOLS)
const todo = plan.filter((c) => !done.has(c.chat_id))
console.log(`planned ${plan.length} chats, ${done.size} already done, ${todo.length} to run`)
if (DRY) console.log('dry run: a scripted model, no API calls, no cost')
if (!todo.length) { console.log('nothing to do'); process.exit(0) }

const mock = DRY ? await startMockModel(PORT) : null
const commit = gitCommit()
let spent = 0

function worthRetrying(error) {
  const text = `${error?.message ?? error}`.toLowerCase()
  const status = error?.status ?? error?.response?.status
  if ([408, 409, 429, 500, 502, 503, 504].includes(Number(status))) return true
  return /rate limit|timeout|timed out|econnreset|econnrefused|enotfound|socket hang up|network|fetch failed|overloaded|service unavailable|bad gateway/.test(
    text
  )
}
const wait = (ms) => new Promise((r) => setTimeout(r, ms))

/**
 * One chat: a fresh model object, the baseline prompt, the question, nothing
 * else. No conversation is carried between chats, matching the tool run where
 * every chat gets its own agent.
 */
async function runChat(chat) {
  const started = Date.now()
  const controller = new AbortController()
  const timer = setTimeout(() => controller.abort(), config.chat_timeout_seconds * 1000)
  try {
    const model = new ChatOpenAI({
      apiKey: DRY ? 'dry' : apiKey,
      model: chat.model.model,
      temperature: 0,
      streaming: true,
      // Ask the API to report usage on the final streamed chunk; without it a
      // streamed call returns no counts at all.
      streamUsage: true,
      ...(DRY ? { configuration: { baseURL: `http://127.0.0.1:${PORT}/v1` } } : {})
    })

    let answer = ''
    let usage = null
    const stream = await model.stream(
      [
        { role: 'system', content: NO_TOOLS_PROMPT },
        // Only the question text. No reference answer, no required facts, no
        // expected tools: the model must not be told what it is marked on.
        { role: 'user', content: chat.question.question }
      ],
      { signal: controller.signal }
    )
    for await (const chunk of stream) {
      const piece = typeof chunk.content === 'string'
        ? chunk.content
        : Array.isArray(chunk.content)
          ? chunk.content.map((p) => (typeof p === 'string' ? p : String(p?.text ?? ''))).join('')
          : ''
      answer += piece
      if (chunk.usage_metadata) usage = chunk.usage_metadata
    }

    if (controller.signal.aborted)
      return { answer, tokens: null, outcome: 'timeout', error: 'chat timed out',
               seconds: Number(((Date.now() - started) / 1000).toFixed(3)) }

    // Writing zeros here would put a number in the cost column that no call
    // produced, and it would average in with the real ones. An absent count is
    // a failed chat, not a free one.
    if (!usage || usage.input_tokens == null || usage.output_tokens == null)
      return {
        answer, tokens: null, outcome: 'no_usage_reported',
        error: 'the API reported no token usage for this call, so its cost is unknown',
        seconds: Number(((Date.now() - started) / 1000).toFixed(3))
      }

    return {
      answer,
      tokens: {
        input: usage.input_tokens,
        output: usage.output_tokens,
        total: usage.total_tokens ?? usage.input_tokens + usage.output_tokens
      },
      model_calls: 1,
      outcome: 'ok',
      error: null,
      seconds: Number(((Date.now() - started) / 1000).toFixed(3))
    }
  } finally {
    clearTimeout(timer)
  }
}

for (const [index, chat] of todo.entries()) {
  if (spent >= MAX_COST) {
    console.log(`\nstopping: spent $${spent.toFixed(4)}, which reaches --max-cost ${MAX_COST}`)
    break
  }

  let attempt = 0
  let retries = 0
  let outcome = null
  while (attempt <= config.max_retries) {
    try {
      outcome = await runChat(chat)
      break
    } catch (error) {
      if (attempt >= config.max_retries || !worthRetrying(error)) {
        outcome = {
          answer: '', tokens: null, model_calls: 0,
          outcome: worthRetrying(error) ? 'retries_exhausted' : 'error',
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

  const cost = DRY || !outcome.tokens ? 0 : costOf(outcome.tokens, chat.model.price_per_million)
  spent += cost
  appendFileSync(
    RAW_NOTOOLS,
    JSON.stringify({
      run_id: `${commit.slice(0, 8)}-${config.seed}-notools`,
      chat_id: chat.chat_id,
      question_id: chat.question.id,
      category: chat.question.category,
      model_name: chat.model.name,
      model: chat.model.model,
      repeat: chat.repeat,
      condition: 'no_tools',
      answer: outcome.answer,
      tool_calls: [],
      tokens: outcome.tokens ?? { input: 0, output: 0, total: 0 },
      tokens_reported: outcome.tokens !== null,
      model_calls: outcome.model_calls ?? 0,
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
    `${n}/${todo.length}  ${chat.chat_id.padEnd(28)} ${outcome.outcome.padEnd(18)} ` +
      `${String(outcome.seconds).padStart(7)}s  $${cost.toFixed(5)}  total $${spent.toFixed(4)}`
  )
}

mock?.close()
const recorded = completedChats(RAW_NOTOOLS).size
console.log(`\ndone. ${recorded} chats recorded in ${RAW_NOTOOLS}`)
console.log(`spent $${spent.toFixed(4)} this session`)
if (existsSync(join(RESULTS, 'raw.jsonl')))
  console.log('the tool run in raw.jsonl was not touched')

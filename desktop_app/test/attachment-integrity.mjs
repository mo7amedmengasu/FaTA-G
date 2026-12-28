/**
 * Proves two things about attached netlists:
 *
 *  1. The bytes the engine reads are the bytes of the file the user attached.
 *     The agent hands the content straight to the MCP server, which writes it
 *     into its workspace; that file is compared to the original by SHA-256.
 *  2. The netlist text never reaches the model. A mock OpenAI endpoint records
 *     every request body, and the recorded conversation is searched for the
 *     file's own lines.
 *
 * Also checks that a netlist which will not parse stops the turn before the
 * model is called at all.
 */
import { createHash } from 'node:crypto'
import { createServer } from 'node:http'
import { mkdtempSync, readFileSync, readdirSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { FatagAgent } from './agent-bundle.mjs'

// Resolved from this file, so the test runs from any checkout.
const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')
const captured = []
let failures = 0

function check(ok, label, detail = '') {
  console.log(`${ok ? '  PASS' : '  FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
  if (!ok) failures++
}

// ---- mock model: records requests, answers with plain text, no tool calls ----
let completion = 0
const server = createServer((req, res) => {
  let body = ''
  req.on('data', (c) => (body += c))
  req.on('end', () => {
    const payload = JSON.parse(body || '{}')
    captured.push(payload)
    const id = `chatcmpl-${++completion}`
    const frame = (delta, finish = null) => `data: ${JSON.stringify({
      id, object: 'chat.completion.chunk', created: Date.now(), model: 'mock',
      choices: [{ index: 0, delta, finish_reason: finish }]
    })}\n\n`
    res.writeHead(200, { 'Content-Type': 'text/event-stream' })
    res.write(frame({ role: 'assistant', content: '' }))
    res.write(frame({ content: 'acknowledged' }))
    res.write(frame({}, 'stop'))
    res.write('data: [DONE]\n\n')
    res.end()
  })
})
await new Promise((r) => server.listen(8731, r))

const workspace = mkdtempSync(join(tmpdir(), 'attach-test-'))
const agent = await FatagAgent.create(
  { apiKey: 'mock', model: 'mock', baseUrl: 'http://127.0.0.1:8731/v1' },
  {
    serverEntry: `${repo}/ai_agent/dist/server/index.js`,
    binary: `${repo}/build/release/fata-g`,
    benchmarkRoots: [`${repo}/benchmarks`],
    workspaceRoot: workspace
  }
)

const drain = async (text, attachments) => {
  const events = []
  for await (const event of agent.send(text, attachments)) events.push(event)
  return events
}

// ---------------------------------------------------------------- test 1 ----
console.log('\n[1] c7552.bench attached')
const original = readFileSync(`${repo}/benchmarks/c7552.bench`)
const originalHash = createHash('sha256').update(original).digest('hex')
console.log(`  original: ${original.length} bytes, sha256 ${originalHash.slice(0, 16)}…`)

const events = await drain('Generate test patterns for the attached file.', [
  { name: 'c7552.bench', content: original.toString('utf8') }
])

const loads = events.filter((e) => e.type === 'tool' && e.name === 'load_netlist')
check(loads.some((e) => e.status === 'running'), 'load_netlist reported as running')
check(loads.some((e) => e.status === 'done'), 'load_netlist reported as done')
check(!events.some((e) => e.type === 'error'), 'no error event')
check(events.filter((e) => e.type === 'done').length === 1, 'exactly one done event')

// 1a. The file the engine read is byte-identical to the original.
const stored = readdirSync(join(workspace, 'netlists'))
check(stored.length === 1, 'exactly one netlist written to the workspace', stored.join(', '))
const storedBytes = readFileSync(join(workspace, 'netlists', stored[0]))
const storedHash = createHash('sha256').update(storedBytes).digest('hex')
console.log(`  stored:   ${storedBytes.length} bytes, sha256 ${storedHash.slice(0, 16)}…`)
check(storedHash === originalHash, 'engine read byte-identical content (sha256 match)')
check(storedBytes.length === original.length, 'byte length unchanged',
      `${storedBytes.length} vs ${original.length}`)

// 1b. The conversation sent to the model carries no netlist text.
check(captured.length === 1, 'the model was called exactly once', `${captured.length}`)
const conversation = JSON.stringify(captured)
const userMessage = captured[0].messages.filter((m) => m.role === 'user').pop().content
console.log('  --- user message as the model received it ---')
console.log(userMessage.split('\n').map((l) => '  | ' + l).join('\n'))

const netlistLines = original.toString('utf8').split('\n')
  .map((l) => l.trim()).filter((l) => l && !l.startsWith('#'))
const leaked = netlistLines.filter((line) => conversation.includes(line))
check(leaked.length === 0, `none of the ${netlistLines.length} netlist lines appear in the request`,
      leaked.slice(0, 3).join(' | '))
for (const needle of ['INPUT(', 'OUTPUT(', 'NAND(', 'NOR(', '= BUFF'])
  check(!conversation.includes(needle), `request contains no ${JSON.stringify(needle)}`)
check(/netlist_handle nl_[0-9a-f]{8}/.test(userMessage), 'message carries the netlist_handle')
check(userMessage.includes('c7552.bench'), 'message carries the file name')
check(/\d+ primary inputs/.test(userMessage) && /\d+ gates/.test(userMessage),
      'message carries circuit statistics')

// ---------------------------------------------------------------- test 2 ----
console.log('\n[2] malformed netlist attached')
const before = captured.length
const bad = await drain('Analyse this please.', [
  { name: 'broken.bench', content: 'INPUT(a)\nOUTPUT(z)\nz = NAND(a, ghost)\n' }
])
const failure = bad.find((e) => e.type === 'error')
check(Boolean(failure), 'an error event was produced')
console.log(`  error shown to the user: ${failure?.message}`)
check(/E\d\d/.test(failure?.message ?? ''), "the engine's diagnostic code is preserved")
check((failure?.message ?? '').includes('ghost'), 'the offending net is named')
check((failure?.message ?? '').includes('broken.bench'), 'the file is named')
check(bad.some((e) => e.type === 'tool' && e.status === 'failed'), 'load_netlist marked failed')
check(captured.length === before, 'the model was NOT called', `${captured.length - before} call(s)`)
check(bad.filter((e) => e.type === 'done').length === 1, 'exactly one done event')
check(!bad.some((e) => e.type === 'token'), 'no model tokens were produced')

await agent.close()
server.close()
console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
process.exit(failures ? 1 : 0)

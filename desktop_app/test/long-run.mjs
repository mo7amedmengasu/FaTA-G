/**
 * Two things the mock-model tests cannot show.
 *
 *  1. A tool call that runs for longer than a minute completes. The MCP
 *     client's default request timeout is 60 s, so before the tool timeout was
 *     raised this run was aborted by the client while the engine was still
 *     working. c7552 under the D-algorithm with a 90-second engine budget is
 *     comfortably past that line.
 *  2. Stopping a turn kills the engine process, rather than leaving it to burn
 *     a core on work nobody will read.
 *
 * Both go through the agent's own MCP connection, not a separate client.
 */
import { execSync } from 'node:child_process'
import { mkdtempSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { startMockModel } from './mock-model.mjs'
import { FatagAgent } from './agent-bundle.mjs'

const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')
const PORT = 8742
let failures = 0
const check = (ok, label, detail = '') => {
  console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
  if (!ok) failures++
}
// The bracket keeps pgrep's own command line from matching.
const engines = () => {
  const out = execSync('pgrep -f "[f]ata-g" || true').toString().trim()
  return out ? out.split('\n').length : 0
}

const mock = await startMockModel(PORT)
const agent = await FatagAgent.create(
  { apiKey: 'mock-key', model: 'gpt-4o-mini', baseUrl: `http://127.0.0.1:${PORT}/v1` },
  {
    serverEntry: `${repo}/ai_agent/dist/server/index.js`,
    binary: `${repo}/build/release/fata-g`,
    benchmarkRoots: [`${repo}/benchmarks`],
    workspaceRoot: mkdtempSync(join(tmpdir(), 'long-run-'))
  }
)

const longScript = [
  () => ({ tool: 'load_netlist', args: { benchmark: 'c7552' } }),
  (r) => ({
    tool: 'generate_patterns',
    args: {
      netlist_handle: r[0].netlist_handle,
      algorithm: 'd',
      sat_fallback: false,
      time_limit_seconds: 90
    }
  }),
  (r) => {
    if (!r[1]?.coverage) {
      console.log('  !! generate_patterns returned:', JSON.stringify(r[1]).slice(0, 400))
      return { text: 'tool failed' }
    }
    return { text: `TC ${r[1].coverage.test_coverage} in ${r[1].cpu_seconds}s` }
  }
]

// ---------------------------------------------------------------- case 1 ----
console.log('\n[1] a tool call lasting more than 60 s completes')
mock.use(longScript)
const started = Date.now()
const events = []
for await (const e of agent.send('Run the D-algorithm on c7552 with a 90 second budget.'))
  events.push(e)
const elapsed = (Date.now() - started) / 1000

const result = mock.lastTurnResults().at(-1)
const answer = events.filter((e) => e.type === 'token').map((e) => e.text).join('')
console.log(`  turn took ${elapsed.toFixed(1)}s`)
check(elapsed > 60, 'the turn ran longer than the old 60 s client timeout', `${elapsed.toFixed(1)}s`)
check(events.filter((e) => e.type === 'error').length === 0, 'no error event',
      JSON.stringify(events.filter((e) => e.type === 'error')))
check(events.some((e) => e.type === 'tool' && e.name === 'generate_patterns' && e.status === 'done'),
      'generate_patterns reported done')
check(Boolean(result?.report_handle), 'a report handle came back', String(result?.report_handle))
check(Number(result?.cpu_seconds) > 60, 'the engine really spent over a minute',
      `${result?.cpu_seconds}s`)
check(/TC \d+\.\d\d%/.test(answer), 'the answer carries the measured coverage', answer.trim())

// ---------------------------------------------------------------- case 2 ----
console.log('\n[2] stopping a turn kills the engine')
mock.use(longScript)
const controller = new AbortController()
const baseline = engines()
const stopped = []
const turn = (async () => {
  for await (const e of agent.send('Run it again.', [], controller.signal)) stopped.push(e)
})()

await new Promise((r) => setTimeout(r, 12000))
const during = engines()
check(during > baseline, 'an engine process is running', `${baseline} -> ${during}`)
controller.abort()
await turn
await new Promise((r) => setTimeout(r, 2000))
const after = engines()
check(after <= baseline, 'the engine process is gone after Stop', `${during} -> ${after}`)
check(stopped.filter((e) => e.type === 'done').length >= 1, 'the turn produced a done event')
check(stopped.filter((e) => e.type === 'error').length === 0,
      'a stopped turn is not reported as an error',
      JSON.stringify(stopped.filter((e) => e.type === 'error')))

await agent.close()
mock.close()
console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
process.exit(failures ? 1 : 0)

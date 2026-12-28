/**
 * Drives the agent through each task it is expected to perform, using a
 * scripted model and the real engine behind the real MCP connection. The model
 * is scripted so the assertions are about the agent and the tools, not about
 * what a particular model happened to decide.
 */
import { mkdtempSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { startMockModel } from './mock-model.mjs'
import { FatagAgent } from './agent-bundle.mjs'

const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')
const PORT = 8741
let failures = 0

const check = (ok, label, detail = '') => {
  console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
  if (!ok) failures++
}

const mock = await startMockModel(PORT)
const agent = await FatagAgent.create(
  { apiKey: 'mock-key', model: 'gpt-4o-mini', baseUrl: `http://127.0.0.1:${PORT}/v1` },
  {
    serverEntry: `${repo}/ai_agent/dist/server/index.js`,
    binary: `${repo}/build/release/fata-g`,
    benchmarkRoots: [`${repo}/benchmarks`],
    workspaceRoot: mkdtempSync(join(tmpdir(), 'agent-tasks-'))
  }
)

const run = async (text) => {
  const events = []
  for await (const e of agent.send(text)) events.push(e)
  return {
    events,
    tools: events.filter((e) => e.type === 'tool' && e.status === 'done').map((e) => e.name),
    failed: events.filter((e) => e.type === 'tool' && e.status === 'failed'),
    text: events.filter((e) => e.type === 'token').map((e) => e.text).join(''),
    errors: events.filter((e) => e.type === 'error')
  }
}
const handle = (results, i = 0) => results[i].netlist_handle
const report = (results, i) => results[i].report_handle

// ---------------------------------------------------------------- task 1 ----
console.log('\n[1] generate a test set')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c17' } }),
  (r) => ({ tool: 'generate_patterns', args: { netlist_handle: handle(r) } }),
  (r) => ({ text: `TC ${r[1].coverage.test_coverage} with ${r[1].patterns.after_compaction} patterns.` })
])
let out = await run('Generate a test set for c17.')
check(out.tools.join(',') === 'load_netlist,generate_patterns', 'both tools ran', out.tools.join(','))
check(/TC 100\.00%/.test(out.text), 'answer carries the real coverage', out.text.trim())
check(out.errors.length === 0, 'no errors')
check(mock.settings.temperature === 0, 'temperature pinned to 0', String(mock.settings.temperature))
check(mock.settings.model === 'gpt-4o-mini', 'model name sent', String(mock.settings.model))

// ---------------------------------------------------------------- task 2 ----
console.log('\n[2] grade an existing test set')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c432' } }),
  (r) => ({ tool: 'generate_patterns', args: { netlist_handle: handle(r) } }),
  (r) => ({ tool: 'simulate_faults', args: { netlist_handle: handle(r), vectors_from_report: report(r, 1) } }),
  (r) => ({ text: `graded: FC ${r[2].coverage.fault_coverage}` })
])
out = await run('Grade the patterns you generate for c432.')
check(out.tools.includes('simulate_faults'), 'fault simulation ran')
check(/graded: FC \d+\.\d\d%/.test(out.text), 'graded coverage reported', out.text.trim())

// ---------------------------------------------------------------- task 3 ----
console.log('\n[3] compare algorithms')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c17' } }),
  (r) => ({ tool: 'compare_algorithms', args: { netlist_handle: handle(r), algorithms: ['podem', 'fan'] } }),
  (r) => ({ text: `rows=${r[1].rows.length} handles=${r[1].rows.map((x) => x.report_handle).join('|')}` })
])
out = await run('Compare PODEM and FAN on c17.')
const cmp = mock.lastTurnResults().at(-1)
check(cmp.rows.length === 2, 'two rows returned')
check(cmp.rows.every((row) => typeof row.report_handle === 'string' && row.report_handle.startsWith('rp_')),
      'every comparison row carries a report handle')
check(cmp.rows.every((row) => row.settings && row.settings.algorithm), 'every row carries its settings')
check(cmp.rows.every((row) => 'never_attempted' in row), 'every row splits never-attempted faults')

// ---------------------------------------------------------------- task 4 ----
console.log('\n[4] investigate faults')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c432' } }),
  (r) => ({ tool: 'generate_patterns', args: { netlist_handle: handle(r) } }),
  (r) => ({ tool: 'query_report', args: { report_handle: report(r, 1), section: 'undetectable', limit: 5 } }),
  (r) => ({ text: `${r[2].total} redundant, first ${r[2].rows[0]?.fault_id ?? 'none'}` })
])
out = await run('Which faults in c432 are redundant?')
check(out.tools.includes('query_report'), 'query_report ran')
check(/^\d+ redundant, first F\d+/.test(out.text.trim()), 'fault detail reported', out.text.trim())

// ---------------------------------------------------------------- task 5 ----
console.log('\n[5] explain a result')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c432' } }),
  (r) => ({ tool: 'generate_patterns', args: { netlist_handle: handle(r), sat_fallback: false, backtrack_limit: 1 } }),
  (r) => ({ text: `settings=${JSON.stringify(r[1].settings)} notes=${r[1].notes.length}` })
])
out = await run('Explain the result.')
const explained = mock.lastTurnResults().at(-1)
check(explained.settings.sat_fallback === false, 'summary echoes the settings used')
check('never_attempted' in explained.results && 'aborted_after_search' in explained.results,
      'summary splits aborted from never-attempted')
check(typeof explained.budget_exhausted === 'boolean', 'summary reports budget_exhausted')
check(/Enabling the SAT fallback/i.test(explained.notes.join(' ')),
      'suggests the fallback because this run had it off', explained.notes.join(' | ').slice(0, 110))

// ---------------------------------------------------------------- task 6 ----
console.log('\n[6] notes fit the run (no SAT advice when it is already on)')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c2670' } }),
  (r) => ({ tool: 'generate_patterns', args: { netlist_handle: handle(r), sat_fallback: true, backtrack_limit: 1 } }),
  () => ({ text: 'ok' })
])
await run('Reach 100% test coverage on c2670.')
const withFallback = mock.lastTurnResults().at(-1)
check(withFallback.settings.sat_fallback === true, 'ran with the fallback on')
check(!/enabling the SAT fallback/i.test(withFallback.notes.join(' ')),
      'does not suggest the fallback it already used', withFallback.notes.join(' | ').slice(0, 120))

// ---------------------------------------------------------------- task 7 ----
console.log('\n[7] the five-run cap is enforced in code')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c17' } }),
  ...Array.from({ length: 6 }, (_, i) => (r) =>
    ({ tool: 'generate_patterns', args: { netlist_handle: handle(r), seed: i + 1 } })),
  () => ({ text: 'stopped' })
])
out = await run('Keep trying to improve c17.')
const generateResults = mock.lastTurnResults().map((r) => JSON.stringify(r))
const parsed = mock.lastTurnResults()
const refusals = parsed.filter((r) => r && r.refused === true)
const succeeded = generateResults.filter((c) => c.includes('"report_handle"')).length - 0
check(refusals.length >= 1, 'the sixth run was refused', `${refusals.length} refusal(s)`)
check(succeeded <= 6, 'no more than five generations plus the load probe', `${succeeded}`)
check(refusals[0]?.reason === 'run_limit_reached' && refusals[0]?.limit === 5,
      'refusal is structured JSON naming the limit', JSON.stringify(refusals[0]).slice(0, 110))
check(parsed.every((r) => r && typeof r === 'object' && !('raw' in r)),
      'every tool result parsed as JSON')

// ---------------------------------------------------------------- task 8 ----
console.log('\n[8] a goal that cannot be met is reported as unmet')
mock.use([
  () => ({ tool: 'load_netlist', args: { benchmark: 'c2670' } }),
  (r) => ({ tool: 'generate_patterns', args: { netlist_handle: handle(r), sat_fallback: false, backtrack_limit: 1 } }),
  (r) => ({ text: `goal not met: best TC ${r[1].coverage.test_coverage}, ${r[1].results.aborted} unresolved` })
])
out = await run('Reach 100% test coverage on c2670 using the structural search only.')
check(/goal not met: best TC \d+\.\d\d%/.test(out.text), 'reports the shortfall', out.text.trim())
check(/\d+ unresolved/.test(out.text), 'calls the remainder unresolved, not untestable')

await agent.close()
mock.close()
console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
process.exit(failures ? 1 : 0)

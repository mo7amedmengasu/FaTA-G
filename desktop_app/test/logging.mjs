/**
 * What a turn records.
 *
 * Tokens are summed over every model call. Keeping only the last call's usage
 * undercounts any turn that used a tool, which is most of them, and the
 * undercount grows with the number of calls -- exactly the turns an experiment
 * is measuring.
 */
import { mkdtempSync, readFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { startMockModel } from './mock-model.mjs'
import { FatagAgent } from './agent-bundle.mjs'

const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')
let failures = 0
const check = (ok, label, detail = '') => {
  console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
  if (!ok) failures++
}

const mock = await startMockModel(8760)
const logPath = join(mkdtempSync(join(tmpdir(), 'logtest-')), 'turns.jsonl')
const agent = await FatagAgent.create(
  { apiKey: 'mock-key', model: 'gpt-4o-mini', baseUrl: 'http://127.0.0.1:8760/v1' },
  {
    serverEntry: `${repo}/ai_agent/dist/server/index.js`,
    binary: `${repo}/build/release/fata-g`,
    benchmarkRoots: [`${repo}/benchmarks`],
    workspaceRoot: mkdtempSync(join(tmpdir(), 'logws-')),
    logPath
  }
)

// Three model calls: load_netlist, generate_patterns, then the answer.
const usage = [
  { prompt_tokens: 100, completion_tokens: 10, total_tokens: 110 },
  { prompt_tokens: 200, completion_tokens: 20, total_tokens: 220 },
  { prompt_tokens: 300, completion_tokens: 30, total_tokens: 330 }
]
let call = 0
mock.use((_results, messages) => {
  const tools = messages.filter((m) => m.role === 'tool')
  const step =
    tools.length === 0
      ? { tool: 'load_netlist', args: { benchmark: 'c17' } }
      : tools.length === 1
        ? { tool: 'generate_patterns',
            args: { netlist_handle: JSON.parse(tools[0].content).netlist_handle } }
        : { text: 'Coverage was 100.00%.' }
  return { ...step, usage: usage[Math.min(call++, usage.length - 1)] }
})

console.log('\n[1] tokens are summed over every model call')
for await (const e of agent.send('Run c17.')) void e
await agent.close()
mock.close()

const entry = JSON.parse(readFileSync(logPath, 'utf8').trim().split('\n').pop())
check(entry.modelCalls === 3, 'three model calls recorded', String(entry.modelCalls))
check(entry.tokens.input === 600, 'input tokens are 100+200+300', String(entry.tokens.input))
check(entry.tokens.output === 60, 'output tokens are 10+20+30', String(entry.tokens.output))
check(entry.tokens.total === 660, 'total is the sum, not the last call',
      `${entry.tokens.total} (last call alone would be 330)`)

console.log('\n[2] every tool call records its arguments, result and outcome')
check(entry.toolCalls.length === 2, 'two tool calls', String(entry.toolCalls.length))
for (const tc of entry.toolCalls) {
  check(typeof tc.name === 'string' && tc.name.length > 0, `${tc.name}: has a name`)
  check(tc.arguments !== undefined, `${tc.name}: has its arguments`,
        JSON.stringify(tc.arguments).slice(0, 60))
  check(typeof tc.result === 'string' && tc.result.length > 0, `${tc.name}: has its full result`,
        `${(tc.result ?? '').length} chars`)
  check(tc.failed === false, `${tc.name}: recorded as not failed`)
}
const generate = entry.toolCalls.find((t) => t.name === 'generate_patterns')
check(/"test_coverage"/.test(generate?.result ?? ''),
      'the result is the whole tool output, not a summary of it')

console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
process.exit(failures ? 1 : 0)

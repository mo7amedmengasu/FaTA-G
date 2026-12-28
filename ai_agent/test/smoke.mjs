import { Client } from '@modelcontextprotocol/sdk/client/index.js'
import { StdioClientTransport } from '@modelcontextprotocol/sdk/client/stdio.js'
import { mkdtempSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

// Resolved from this file, so the test runs from any checkout.
const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')
const transport = new StdioClientTransport({
  command: process.execPath,
  args: [`${repo}/ai_agent/dist/server/index.js`],
  env: {
    ...process.env,
    FATAG_BINARY: `${repo}/build/release/fata-g`,
    FATAG_BENCHMARKS: `${repo}/benchmarks`,
    FATAG_WORKSPACE: mkdtempSync(join(tmpdir(), 'fatag-smoke-'))
  }
})
const client = new Client({ name: 'smoke', version: '1.0.0' })
await client.connect(transport)

const tools = await client.listTools()
console.log('TOOLS:', tools.tools.map((t) => t.name).join(', '))

const txt = (r) => r.content[0].text
const call = async (name, args) => {
  const r = await client.callTool({ name, arguments: args })
  if (r.isError) { console.log(`!! ${name}:`, txt(r)); return null }
  return JSON.parse(txt(r))
}

console.log('\n--- list_benchmarks ---')
const bl = await call('list_benchmarks', {})
console.log(bl.benchmarks.join(' '))

console.log('\n--- load_netlist c432 ---')
const nl = await call('load_netlist', { benchmark: 'c432' })
console.log('handle', nl.netlist_handle, '| PI', nl.circuit.primary_inputs,
            '| gates', nl.circuit.gates, '| collapsed faults', nl.faults.collapsed)

console.log('\n--- generate_patterns ---')
const gen = await call('generate_patterns', { netlist_handle: nl.netlist_handle })
console.log(JSON.stringify({
  report: gen.report_handle, results: gen.results, coverage: gen.coverage,
  patterns: gen.patterns, vectors_file: gen.vectors_file, notes: gen.notes
}, null, 2))
console.log('summary payload tokens ~', Math.round(JSON.stringify(gen).length / 4))

console.log('\n--- query_report undetectable ---')
const und = await call('query_report', { report_handle: gen.report_handle, section: 'undetectable', limit: 5 })
console.log(JSON.stringify(und, null, 2))

console.log('\n--- simulate_faults grading its own patterns ---')
const sim = await call('simulate_faults', { netlist_handle: nl.netlist_handle, vectors_from_report: gen.report_handle })
console.log('coverage:', JSON.stringify(sim.coverage), '| results:', JSON.stringify(sim.results))

console.log('\n--- guard checks ---')
for (const [n, a] of [
  ['load_netlist', { benchmark: '../../../etc/passwd' }],
  ['load_netlist', { benchmark: 'nope' }],
  ['query_report', { report_handle: 'rp_deadbeef', section: 'summary' }],
  ['generate_patterns', { netlist_handle: 'nl_fake' }]
]) {
  const r = await client.callTool({ name: n, arguments: a })
  console.log(`${r.isError ? 'blocked' : 'ALLOWED!!'}: ${n}(${JSON.stringify(a)}) -> ${txt(r).slice(0, 110)}`)
}

await client.close()

import { Client } from '@modelcontextprotocol/sdk/client/index.js'
import { StdioClientTransport } from '@modelcontextprotocol/sdk/client/stdio.js'
import { execSync } from 'node:child_process'
import { fileURLToPath } from 'node:url'
import { dirname, resolve } from 'node:path'

const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')
// The bracket stops pgrep's own command line from matching the pattern.
const count = () => {
  try {
    const out = execSync('pgrep -f "[f]ata-g" || true').toString().trim()
    return out ? out.split('\n').length : 0
  } catch { return 0 }
}

const transport = new StdioClientTransport({
  command: process.execPath,
  args: [`${repo}/ai_agent/dist/server/index.js`],
  env: { ...process.env, FATAG_BINARY: `${repo}/build/release/fata-g`,
         FATAG_BENCHMARKS: `${repo}/benchmarks`, FATAG_WORKSPACE: '/tmp/cancel-ws' }
})
const client = new Client({ name: 'cancel-probe', version: '1.0.0' })
await client.connect(transport)

const nl = JSON.parse((await client.callTool({ name: 'load_netlist', arguments: { benchmark: 'c7552' } })).content[0].text)
console.log('loaded', nl.netlist_handle)

const ac = new AbortController()
console.log('engine processes before:', count())
const started = Date.now()
const pending = client.callTool(
  { name: 'generate_patterns', arguments: { netlist_handle: nl.netlist_handle, algorithm: 'd', sat_fallback: false, time_limit_seconds: 90 } },
  undefined, { signal: ac.signal, timeout: 300000 }
).then(() => 'completed').catch((e) => 'rejected: ' + e.message.slice(0, 60))

await new Promise((r) => setTimeout(r, 4000))
console.log('engine processes while running:', count())
ac.abort()
const outcome = await pending
console.log(`call ${outcome} after ${((Date.now() - started) / 1000).toFixed(1)}s`)
await new Promise((r) => setTimeout(r, 1500))
console.log('engine processes after abort:', count())
// Control: the same call left alone must finish and return a report.
console.log('\n--- control: no abort ---')
const quick = JSON.parse((await client.callTool(
  { name: 'generate_patterns', arguments: { netlist_handle: nl.netlist_handle, algorithm: 'podem' } },
  undefined, { timeout: 300000 }
)).content[0].text)
console.log('completed ->', quick.report_handle, quick.coverage.test_coverage,
            '| engine processes now:', count())

await client.close()
process.exit(0)

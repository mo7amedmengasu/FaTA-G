/**
 * Checks where the assistant's API key comes from, by booting the real built
 * application headless and asking it through the same IPC the interface uses.
 *
 * The cases that matter are the ones that could destroy a working setup: an
 * empty or placeholder .env must fall through to the key in the system
 * credential store, never replace it.
 */
const { app, BrowserWindow } = require('electron')
const { writeFileSync, existsSync, readFileSync, unlinkSync } = require('fs')
const { join, resolve } = require('path')


// Launching Electron with a script path makes userData default to
// ~/.config/Electron, so the stored key would appear missing and the fallback
// cases would pass for the wrong reason. Claim the real application identity.
app.setName('fatag-studio')
app.setPath('userData', join(app.getPath('appData'), 'fatag-studio'))

app.commandLine.appendSwitch('headless')
app.commandLine.appendSwitch('disable-gpu')
app.commandLine.appendSwitch('no-sandbox')

const envPath = resolve(__dirname, '../../.env')
const scenario = process.env.PROBE_SCENARIO
const backup = existsSync(envPath) ? readFileSync(envPath, 'utf8') : null

const bodies = {
  empty: 'OPENAI_API_KEY=\n',
  placeholder: 'OPENAI_API_KEY=sk-your-key-here\n',
  real: 'OPENAI_API_KEY=sk-probe-not-a-real-credential-0000\nOPENAI_MODEL=gpt-4o\n',
  absent: null
}
if (bodies[scenario] === null) { if (existsSync(envPath)) unlinkSync(envPath) }
else writeFileSync(envPath, bodies[scenario])

require('../out/main/index.js')

const restore = () => {
  if (backup === null) { if (existsSync(envPath)) unlinkSync(envPath) }
  else writeFileSync(envPath, backup)
}

app.whenReady().then(async () => {
  await new Promise((r) => setTimeout(r, 1500))
  const win = BrowserWindow.getAllWindows()[0]
  if (!win) { console.log('RESULT=' + JSON.stringify({ error: 'no window' })); restore(); app.exit(1); return }
  const status = await win.webContents.executeJavaScript('window.fatag.agentStatus()')
  console.log('RESULT=' + JSON.stringify({
    scenario,
    configured: status.configured,
    ready: status.ready,
    model: status.model,
    tools: status.tools.length,
    message: status.message ?? null
  }))
  restore()
  app.exit(0)
}).catch((e) => { console.log('RESULT=' + JSON.stringify({ error: e.message })); restore(); app.exit(1) })

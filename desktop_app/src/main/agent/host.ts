import { app, ipcMain, safeStorage, type BrowserWindow } from 'electron'
import { existsSync, readFileSync, writeFileSync } from 'fs'
import { createRequire } from 'module'
import { join, resolve } from 'path'

import { FatagAgent, type AgentEnvironment } from './graph'
import { loadDotenv, usableKey } from './env'
import type { AgentEvent, AgentSettings, AgentStatus, Attachment } from './types'
import { locateTool } from '../engine'

const DEFAULT_MODEL = 'gpt-4o-mini'

const SETTINGS_FILE = (): string => join(app.getPath('userData'), 'assistant.json')

/** Where the active key came from, so the interface can say so. */
type KeySource = 'env' | 'stored' | null
let keySource: KeySource = null
let dotenvPath: string | null = null

interface StoredSettings {
  model: string
  baseUrl?: string
  /** Base64 of the safeStorage ciphertext. Absent when encryption is unavailable. */
  key?: string
}

/** The repository root, which is where the benchmarks and the engine live. */
function repositoryRoots(): string[] {
  return [
    resolve(app.getAppPath(), '..'),
    resolve(app.getAppPath(), '../..'),
    process.cwd(),
    resolve(process.cwd(), '..')
  ]
}

/**
 * Find the compiled MCP server. It is a linked workspace package, so module
 * resolution normally finds it; the path probe covers a packaged layout where
 * the dependency sits beside the app instead of inside it.
 */
function locateServerEntry(): string | null {
  try {
    const require = createRequire(__filename)
    return require.resolve('@fatag/mcp/server')
  } catch {
    for (const root of repositoryRoots()) {
      const candidate = join(root, 'ai_agent/dist/server/index.js')
      if (existsSync(candidate)) return candidate
    }
    return null
  }
}

/**
 * The .env file wins over the key kept in the system credential store, so a
 * value written there is the one in force. A placeholder or an empty value is
 * not a key: it falls through to the stored one rather than replacing a
 * working credential with a string that cannot authenticate.
 */
function loadSettings(): AgentSettings {
  dotenvPath = loadDotenv(app.getAppPath()).path
  const fromEnv = usableKey(process.env.OPENAI_API_KEY)
  const envModel = process.env.OPENAI_MODEL?.trim()
  const envBaseUrl = process.env.OPENAI_BASE_URL?.trim()

  let stored: StoredSettings | null = null
  try {
    stored = JSON.parse(readFileSync(SETTINGS_FILE(), 'utf8')) as StoredSettings
  } catch {
    stored = null
  }

  let storedKey: string | undefined
  if (stored?.key && safeStorage.isEncryptionAvailable()) {
    try {
      storedKey = safeStorage.decryptString(Buffer.from(stored.key, 'base64'))
    } catch {
      storedKey = undefined
    }
  }

  const apiKey = fromEnv ?? storedKey
  keySource = fromEnv ? 'env' : storedKey ? 'stored' : null
  return {
    apiKey,
    model: envModel || stored?.model || DEFAULT_MODEL,
    baseUrl: envBaseUrl || stored?.baseUrl
  }
}

/** A line for the interface explaining where the key came from. */
function sourceNote(): string | undefined {
  if (keySource === 'env')
    return `Using the API key from ${dotenvPath ?? 'the environment'}. ` +
      'Edit that file to change it; the Settings field is ignored while it is set.'
  if (keySource === 'stored') return undefined
  return dotenvPath
    ? `No usable OPENAI_API_KEY in ${dotenvPath}. Add one there, or enter a key here.`
    : 'Add an OpenAI API key, or put OPENAI_API_KEY in a .env file.'
}

function saveSettings(settings: AgentSettings): { persisted: boolean } {
  // A key supplied by .env is in force regardless of what is stored, so the
  // stored copy is only ever a fallback.
  const stored: StoredSettings = { model: settings.model, baseUrl: settings.baseUrl }
  let persisted = true
  if (settings.apiKey) {
    if (safeStorage.isEncryptionAvailable()) {
      stored.key = safeStorage.encryptString(settings.apiKey).toString('base64')
    } else {
      // Never write a key in the clear; it simply does not survive the session.
      persisted = false
    }
  }
  writeFileSync(SETTINGS_FILE(), JSON.stringify(stored, null, 2), { mode: 0o600 })
  return { persisted }
}

export function registerAgentIpc(getWindow: () => BrowserWindow | null): () => Promise<void> {
  let settings = loadSettings()
  let agent: FatagAgent | null = null
  let starting: Promise<FatagAgent> | null = null
  let busy = false
  /** Aborting this stops the model call and kills the engine process. */
  let turn: AbortController | null = null

  const environment = (): AgentEnvironment => ({
    serverEntry: locateServerEntry() ?? '',
    binary: locateTool() ?? undefined,
    benchmarkRoots: repositoryRoots().map((root) => join(root, 'benchmarks')),
    workspaceRoot: join(app.getPath('userData'), 'workspace'),
    logPath: join(app.getPath('userData'), 'assistant-turns.jsonl')
  })

  async function ensure(): Promise<FatagAgent> {
    if (agent) return agent
    if (starting) return starting
    const env = environment()
    if (!env.serverEntry)
      throw new Error(
        'the MCP server build was not found. Run `npm run agent:build` (or `npm --prefix ' +
          '../ai_agent run build`) and restart.'
      )
    starting = FatagAgent.create(settings, env)
      .then((created) => {
        agent = created
        starting = null
        return created
      })
      .catch((error) => {
        starting = null
        throw error
      })
    return starting
  }

  async function restart(): Promise<void> {
    const previous = agent
    agent = null
    starting = null
    await previous?.close()
  }

  const emit = (payload: unknown): void => {
    getWindow()?.webContents.send('agent:event', payload)
  }

  ipcMain.handle('agent:status', async (): Promise<AgentStatus> => {
    try {
      const live = await ensure()
      return {
        ready: live.ready,
        configured: Boolean(settings.apiKey),
        model: settings.model,
        tools: live.tools,
        message: live.ready ? sourceNote() : sourceNote() ??
          'Add an OpenAI API key to enable the assistant.'
      }
    } catch (error) {
      return {
        ready: false,
        configured: Boolean(settings.apiKey),
        model: settings.model,
        tools: [],
        message: (error as Error).message
      }
    }
  })

  ipcMain.handle(
    'agent:configure',
    async (_e, incoming: { apiKey?: string; model?: string; baseUrl?: string }) => {
      // A key from .env stays in force: the status line says the Settings field
      // is ignored while it is set, so it has to actually be ignored. The key
      // is still stored, so removing .env later leaves a working setup.
      const typed = incoming.apiKey?.trim()
      settings = {
        apiKey: keySource === 'env' ? settings.apiKey : typed || settings.apiKey,
        model: incoming.model?.trim() || settings.model || DEFAULT_MODEL,
        baseUrl: incoming.baseUrl?.trim() || settings.baseUrl
      }
      const { persisted } = saveSettings({
        ...settings,
        apiKey: typed || (keySource === 'stored' ? settings.apiKey : undefined)
      })
      await restart()
      try {
        const live = await ensure()
        return {
          ready: live.ready,
          configured: Boolean(settings.apiKey),
          model: settings.model,
          tools: live.tools,
          message: keySource === 'env'
            ? sourceNote()
            : persisted
              ? undefined
              : 'This system has no secure credential store, so the key will be forgotten when the app closes.'
        } satisfies AgentStatus
      } catch (error) {
        return {
          ready: false,
          configured: Boolean(settings.apiKey),
          model: settings.model,
          tools: [],
          message: (error as Error).message
        } satisfies AgentStatus
      }
    }
  )

  ipcMain.handle('agent:clear', async () => {
    await restart()
    return true
  })

  ipcMain.handle('agent:cancel', () => {
    turn?.abort()
    return true
  })

  ipcMain.handle(
    'agent:send',
    async (_e, payload: { text: string; attachments?: Attachment[] }) => {
      if (busy) return { accepted: false, reason: 'a turn is already in progress' }
      busy = true
      turn = new AbortController()
      const signal = turn.signal
      // The renderer clears its spinner on 'done', so every exit from this
      // handler has to produce exactly one -- including the paths where the
      // turn ends before the model is ever called.
      let finished = false
      const send = (event: AgentEvent): void => {
        if (event.type === 'done') finished = true
        emit(event)
      }
      try {
        const live = await ensure()
        for await (const event of live.send(payload.text, payload.attachments ?? [], signal)) {
          send(event)
          if (signal.aborted) break
        }
      } catch (error) {
        if (!signal.aborted) send({ type: 'error', message: (error as Error).message })
      } finally {
        if (!finished) send({ type: 'done' })
        turn = null
        busy = false
      }
      return { accepted: true }
    }
  )

  return async () => {
    await agent?.close()
  }
}

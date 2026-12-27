import { app, ipcMain, safeStorage, type BrowserWindow } from 'electron'
import { existsSync, readFileSync, writeFileSync } from 'fs'
import { createRequire } from 'module'
import { join, resolve } from 'path'

import { FatagAgent, type AgentEnvironment } from './graph'
import type { AgentEvent, AgentSettings, AgentStatus, Attachment } from './types'
import { locateTool } from '../engine'

const DEFAULT_MODEL = 'gpt-4o-mini'
const SETTINGS_FILE = (): string => join(app.getPath('userData'), 'assistant.json')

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

function loadSettings(): AgentSettings {
  try {
    const stored = JSON.parse(readFileSync(SETTINGS_FILE(), 'utf8')) as StoredSettings
    let apiKey: string | undefined
    if (stored.key && safeStorage.isEncryptionAvailable()) {
      apiKey = safeStorage.decryptString(Buffer.from(stored.key, 'base64'))
    }
    return { apiKey, model: stored.model || DEFAULT_MODEL, baseUrl: stored.baseUrl }
  } catch {
    // Falling back to the environment keeps `OPENAI_API_KEY=... npm run dev` working.
    return { apiKey: process.env.OPENAI_API_KEY, model: DEFAULT_MODEL }
  }
}

function saveSettings(settings: AgentSettings): { persisted: boolean } {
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
  let cancelled = false
  let busy = false

  const environment = (): AgentEnvironment => ({
    serverEntry: locateServerEntry() ?? '',
    binary: locateTool() ?? undefined,
    benchmarkRoots: repositoryRoots().map((root) => join(root, 'benchmarks')),
    workspaceRoot: join(app.getPath('userData'), 'workspace')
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
        message: live.ready ? undefined : 'Add an OpenAI API key to enable the assistant.'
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
      settings = {
        apiKey: incoming.apiKey?.trim() ? incoming.apiKey.trim() : settings.apiKey,
        model: incoming.model?.trim() || settings.model || DEFAULT_MODEL,
        baseUrl: incoming.baseUrl?.trim() || undefined
      }
      const { persisted } = saveSettings(settings)
      await restart()
      try {
        const live = await ensure()
        return {
          ready: live.ready,
          configured: Boolean(settings.apiKey),
          model: settings.model,
          tools: live.tools,
          message: persisted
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
    cancelled = true
    return true
  })

  ipcMain.handle(
    'agent:send',
    async (_e, payload: { text: string; attachments?: Attachment[] }) => {
      if (busy) return { accepted: false, reason: 'a turn is already in progress' }
      busy = true
      cancelled = false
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
        for await (const event of live.send(payload.text, payload.attachments ?? [])) {
          if (cancelled) break
          send(event)
        }
      } catch (error) {
        send({ type: 'error', message: (error as Error).message })
      } finally {
        if (!finished) send({ type: 'done' })
        busy = false
      }
      return { accepted: true }
    }
  )

  return async () => {
    await agent?.close()
  }
}

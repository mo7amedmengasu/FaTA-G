import { contextBridge, ipcRenderer, webUtils } from 'electron'
import type { AgentEvent, AgentStatus, Attachment, RunConfig, RunResult } from '../main/types'

// The renderer gets no filesystem and no child-process access of its own; every
// capability it needs is an explicit function on this surface.
const api = {
  // Window chrome. The frame is drawn by the interface, so these are the only
  // way to minimise, maximise or close.
  minimize: (): Promise<void> => ipcRenderer.invoke('window:minimize'),
  toggleMaximize: (): Promise<boolean> => ipcRenderer.invoke('window:toggle-maximize'),
  close: (): Promise<void> => ipcRenderer.invoke('window:close'),
  isMaximized: (): Promise<boolean> => ipcRenderer.invoke('window:is-maximized'),
  zoom: (direction: 'in' | 'out' | 'reset'): Promise<number> =>
    ipcRenderer.invoke('window:zoom', direction),
  onWindowState: (handler: (state: { maximized: boolean }) => void): (() => void) => {
    const listener = (_e: unknown, state: { maximized: boolean }): void => handler(state)
    ipcRenderer.on('window:state', listener)
    return () => ipcRenderer.removeListener('window:state', listener)
  },

  /**
   * The real filesystem path of a dropped File. Electron removed `File.path` in
   * version 32; this is its replacement, and it has to be called here because
   * the lookup needs the File object itself, not a copy of it.
   */
  getPathForFile: (file: File): string => {
    try {
      return webUtils.getPathForFile(file)
    } catch {
      return ''
    }
  },

  locateTool: (override?: string): Promise<string | null> =>
    ipcRenderer.invoke('tool:locate', override),
  pickBinary: (): Promise<string | null> => ipcRenderer.invoke('tool:pick-binary'),
  openFile: (kind: 'bench' | 'vectors'): Promise<{ path: string; preview: string } | null> =>
    ipcRenderer.invoke('file:open', kind),
  readFile: (path: string): Promise<string | null> => ipcRenderer.invoke('file:read', path),
  run: (payload: {
    binary: string
    netlist: string
    config: RunConfig
    vectors?: string
  }): Promise<RunResult> => ipcRenderer.invoke('tool:run', payload),
  save: (contents: string, suggested: string): Promise<string | null> =>
    ipcRenderer.invoke('file:save', { contents, suggested }),

  // The assistant. `agentSend` resolves as soon as the turn is accepted; the
  // answer itself arrives through `onAgentEvent`.
  agentStatus: (): Promise<AgentStatus> => ipcRenderer.invoke('agent:status'),
  agentConfigure: (settings: {
    apiKey?: string
    model?: string
    baseUrl?: string
  }): Promise<AgentStatus> => ipcRenderer.invoke('agent:configure', settings),
  agentSend: (
    text: string,
    attachments?: Attachment[]
  ): Promise<{ accepted: boolean; reason?: string }> =>
    ipcRenderer.invoke('agent:send', { text, attachments }),
  agentCancel: (): Promise<boolean> => ipcRenderer.invoke('agent:cancel'),
  agentReset: (): Promise<boolean> => ipcRenderer.invoke('agent:clear'),
  onAgentEvent: (handler: (event: AgentEvent) => void): (() => void) => {
    const listener = (_e: unknown, event: AgentEvent): void => handler(event)
    ipcRenderer.on('agent:event', listener)
    return () => ipcRenderer.removeListener('agent:event', listener)
  }
}

contextBridge.exposeInMainWorld('fatag', api)

export type FatagApi = typeof api

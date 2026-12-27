/** What the renderer receives while a turn is in flight. */
export type AgentEvent =
  | { type: 'token'; text: string }
  | { type: 'tool'; id: string; name: string; status: 'running' | 'done' | 'failed'; detail?: string }
  | { type: 'done' }
  | { type: 'error'; message: string }

export interface AgentStatus {
  /** A model is configured and the MCP server is reachable. */
  ready: boolean
  /** An API key is stored. */
  configured: boolean
  model: string
  tools: string[]
  message?: string
}

export interface AgentSettings {
  apiKey?: string
  model: string
  /** For an OpenAI-compatible endpoint; leave unset for OpenAI itself. */
  baseUrl?: string
}

export interface Attachment {
  name: string
  /** Netlist text. Written into the agent workspace, never executed. */
  content: string
}

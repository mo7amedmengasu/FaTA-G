import { ChatOpenAI } from '@langchain/openai'
import { HumanMessage } from '@langchain/core/messages'
import { MCPAdapter } from '@langchain/mcp-adapters'
import { createAgent } from 'langchain'
import { MemorySaver } from '@langchain/langgraph'
import type { DynamicStructuredTool } from '@langchain/core/tools'

import { SYSTEM_PROMPT } from './prompt'
import type { AgentEvent, AgentSettings, Attachment } from './types'

/** What the model is told about an attachment: facts, never the netlist text. */
interface LoadedNetlist {
  name: string
  handle: string
  circuit: Record<string, number>
  faults: Record<string, number | string>
}

export interface AgentEnvironment {
  /** Absolute path to the compiled MCP server entry point. */
  serverEntry: string
  /** Passed to the server so it can find the engine. */
  binary?: string
  /** Colon-separated directories of bundled .bench files. */
  benchmarkRoots: string[]
  /** Where the server keeps netlists, reports and vector files. */
  workspaceRoot: string
}

/**
 * Owns one MCP connection and one agent graph. The MCP server runs as a child
 * process over stdio, so the model reaches the engine only through the tools it
 * publishes -- it never gets a path, a shell or a spawn of its own.
 */
export class FatagAgent {
  private readonly adapter: MCPAdapter
  private readonly checkpointer = new MemorySaver()
  private agent: ReturnType<typeof createAgent> | null = null
  private loadedTools: DynamicStructuredTool[] = []
  private toolNames: string[] = []
  private readonly thread = `fatag-${Date.now()}`

  private constructor(
    private readonly settings: AgentSettings,
    environment: AgentEnvironment
  ) {
    this.adapter = new MCPAdapter({
      // One server, so the default `fatag_` prefix buys nothing and would make
      // the tool names disagree with the ones the system prompt refers to.
      prefixToolNameWithServerName: false,
      additionalToolNamePrefix: '',
      servers: {
        fatag: {
          transport: 'stdio',
          command: process.execPath,
          args: [environment.serverEntry],
          // ELECTRON_RUN_AS_NODE makes the bundled Electron binary behave as a
          // plain Node runtime, so the packaged app needs no separate Node.
          env: {
            ...(process.env as Record<string, string>),
            ELECTRON_RUN_AS_NODE: '1',
            ...(environment.binary ? { FATAG_BINARY: environment.binary } : {}),
            FATAG_BENCHMARKS: environment.benchmarkRoots.join(':'),
            FATAG_WORKSPACE: environment.workspaceRoot
          },
          stderr: 'pipe'
        }
      }
    })
  }

  static async create(settings: AgentSettings, environment: AgentEnvironment): Promise<FatagAgent> {
    const instance = new FatagAgent(settings, environment)
    await instance.connect()
    return instance
  }

  private async connect(): Promise<void> {
    const tools = (await this.adapter.getTools('fatag')) as DynamicStructuredTool[]
    this.loadedTools = tools
    this.toolNames = tools.map((tool) => tool.name)
    if (!this.settings.apiKey) return // Tools are live; the model is not configured yet.

    const model = new ChatOpenAI({
      apiKey: this.settings.apiKey,
      model: this.settings.model,
      streaming: true,
      ...(this.settings.baseUrl ? { configuration: { baseURL: this.settings.baseUrl } } : {})
    })

    this.agent = createAgent({
      model,
      tools,
      systemPrompt: SYSTEM_PROMPT,
      checkpointer: this.checkpointer
    })
  }

  get tools(): string[] {
    return this.toolNames
  }

  get ready(): boolean {
    return this.agent !== null
  }

  private tool(name: string): DynamicStructuredTool {
    const found = this.loadedTools.find((entry) => bareName(entry.name) === name)
    if (!found) throw new Error(`the MCP server does not provide ${name}`)
    return found
  }

  /**
   * Load one attached netlist through the MCP server directly, over this
   * agent's own connection, before the model is involved.
   *
   * The file's bytes are handed to the engine exactly as they arrived and never
   * enter the conversation. Passing a netlist through the model as text would
   * make the circuit only as accurate as the model's transcription of it, and a
   * single altered character is a different circuit analysed without complaint.
   */
  private async load(file: Attachment): Promise<LoadedNetlist> {
    const raw = await this.tool('load_netlist').invoke({
      content: file.content,
      name: file.name
    })
    const summary = JSON.parse(String(raw)) as {
      netlist_handle: string
      circuit: Record<string, number>
      faults: Record<string, number | string>
    }
    return {
      name: file.name,
      handle: summary.netlist_handle,
      circuit: summary.circuit,
      faults: summary.faults
    }
  }

  /**
   * Run one turn, yielding tokens and tool activity as they happen. Attachments
   * are loaded first and reach the model as a handle plus circuit statistics;
   * the netlist text itself is never put in the conversation.
   */
  async *send(text: string, attachments: Attachment[] = []): AsyncGenerator<AgentEvent> {
    if (!this.agent) {
      yield {
        type: 'error',
        message: 'No model is configured. Add an OpenAI API key to use the assistant.'
      }
      yield { type: 'done' }
      return
    }

    const loaded: LoadedNetlist[] = []
    for (const file of attachments) {
      const id = `attachment-${loaded.length}-${Date.now()}`
      yield { type: 'tool', id, name: 'load_netlist', status: 'running', detail: file.name }
      try {
        loaded.push(await this.load(file))
      } catch (error) {
        // A netlist that will not parse is the user's problem to fix, not
        // something to ask a model about: report the engine's own diagnostic
        // and stop before spending a turn.
        const message = engineDiagnostic(error)
        yield { type: 'tool', id, name: 'load_netlist', status: 'failed', detail: message }
        yield { type: 'error', message: `${file.name} could not be loaded. ${message}` }
        yield { type: 'done' }
        return
      }
      yield {
        type: 'tool',
        id,
        name: 'load_netlist',
        status: 'done',
        detail: `${file.name} (${loaded[loaded.length - 1].handle})`
      }
    }

    let content = text
    if (loaded.length) {
      const described = loaded.map((entry) =>
        `- ${entry.name}: netlist_handle ${entry.handle}; ` +
        `${entry.circuit.primary_inputs} primary inputs, ` +
        `${entry.circuit.primary_outputs} primary outputs, ` +
        `${entry.circuit.gates} gates, ${entry.circuit.nets} nets, ` +
        `${entry.circuit.lines} lines, maximum depth ${entry.circuit.levels_max_depth}; ` +
        `${entry.faults.collapsed} collapsed faults of ${entry.faults.uncollapsed} ` +
        `(${entry.faults.collapsing_method})`)
      content +=
        '\n\nThe following netlists were attached and have already been loaded for you. ' +
        'Use these handles directly; do not call load_netlist for them.\n' +
        described.join('\n')
    }

    const seen = new Map<string, string>()
    try {
      const stream = this.agent.streamEvents(
        { messages: [new HumanMessage(content)] },
        { version: 'v2', configurable: { thread_id: this.thread }, recursionLimit: 40 }
      )

      for await (const event of stream) {
        if (event.event === 'on_chat_model_stream') {
          const chunk = event.data?.chunk as { text?: string; content?: unknown } | undefined
          const piece =
            typeof chunk?.text === 'string'
              ? chunk.text
              : typeof chunk?.content === 'string'
                ? chunk.content
                : ''
          if (piece) yield { type: 'token', text: piece }
        } else if (event.event === 'on_tool_start') {
          seen.set(event.run_id, event.name)
          yield {
            type: 'tool',
            id: event.run_id,
            name: bareName(event.name),
            status: 'running',
            detail: describeCall(event.name, event.data?.input)
          }
        } else if (event.event === 'on_tool_end') {
          const raw = String((event.data?.output as { content?: unknown })?.content ?? '')
          const failed = raw.startsWith('error:')
          yield {
            type: 'tool',
            id: event.run_id,
            name: bareName(seen.get(event.run_id) ?? event.name),
            status: failed ? 'failed' : 'done',
            detail: failed ? raw.slice('error:'.length).trim() : undefined
          }
        }
      }
      yield { type: 'done' }
    } catch (error) {
      yield { type: 'error', message: (error as Error).message }
    }
  }

  async close(): Promise<void> {
    await this.adapter.close().catch(() => undefined)
  }
}

/**
 * Unwrap the engine's diagnostic from the adapter's ToolException, which reads
 * "MCP tool 'x' on server 'y' returned an error: error: E05 at line 3: ...".
 * The user needs the part that names the line, not the plumbing around it.
 */
function engineDiagnostic(error: unknown): string {
  const text = error instanceof Error ? error.message : String(error)
  const match = /returned an error:\s*(?:error:\s*)?([\s\S]+)$/.exec(text)
  return (match ? match[1] : text).trim()
}

/**
 * The adapter can prefix tool names with the server name. We turn that off, but
 * normalising here keeps the UI labels correct if a future version reinstates it.
 */
function bareName(name: string): string {
  return name.replace(/^fatag_/, '')
}

/** A short, human-readable gloss of a tool call for the activity line. */
function describeCall(rawName: string, input: unknown): string | undefined {
  const name = bareName(rawName)
  const args = (input ?? {}) as Record<string, unknown>
  if (name === 'load_netlist')
    return typeof args.benchmark === 'string' ? String(args.benchmark) : String(args.name ?? 'uploaded netlist')
  if (name === 'generate_patterns') return String(args.algorithm ?? 'podem')
  if (name === 'compare_algorithms')
    return Array.isArray(args.algorithms) ? args.algorithms.join(', ') : undefined
  if (name === 'simulate_faults') return String(args.sim_algorithm ?? 'sppf')
  if (name === 'query_report') return String(args.section ?? '')
  return undefined
}

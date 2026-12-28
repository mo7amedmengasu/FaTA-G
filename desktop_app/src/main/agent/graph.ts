import { ChatOpenAI } from '@langchain/openai'
import { HumanMessage } from '@langchain/core/messages'
import { MCPAdapter } from '@langchain/mcp-adapters'
import { createAgent } from 'langchain'
import { MemorySaver } from '@langchain/langgraph'
import { DynamicStructuredTool } from '@langchain/core/tools'

import { appendFileSync } from 'fs'

import { SYSTEM_PROMPT } from './prompt'
import type { AgentEvent, AgentSettings, Attachment } from './types'

/**
 * How long a single tool call may take. The worst case is compare_algorithms,
 * which runs up to four algorithms in sequence, each bounded by the server's
 * own 180-second kill switch: 12 minutes of engine time before anything has
 * gone wrong. The adapter's default of 60 s would abort a legitimate run, so
 * the ceiling is set above the worst case and the server's limits remain the
 * thing that actually bounds the work.
 */
const TOOL_TIMEOUT_MS = 15 * 60 * 1000

/**
 * Generated test sets are a bounded resource: a goal-seeking turn that keeps
 * retrying is expensive and rarely improves after a few attempts. The cap is
 * enforced here rather than in the prompt, because a prompt is advice and this
 * has to hold even when the model ignores it.
 */
const MAX_GENERATE_RUNS_PER_NETLIST = 5


/**
 * Raise the MCP request timeout for one call.
 *
 * The adapter reads the timeout from the config it is invoked with
 * (`metadata.timeoutMs`, else `timeout`), not from the connection's
 * `defaultToolTimeout`: the agent's tool node builds its own config, so the
 * connection setting never reaches the call and the SDK's 60-second default
 * applies. A c7552 run under the D-algorithm passes that in well under half
 * its budget, and the request is aborted while the engine is still working.
 */
function withTimeout<T extends { metadata?: Record<string, unknown> } | undefined>(
  config: T
): Record<string, unknown> {
  return {
    ...(config ?? {}),
    metadata: { ...(config?.metadata ?? {}), timeoutMs: TOOL_TIMEOUT_MS }
  }
}

/**
 * Reasoning models reject an explicit temperature. Everything else is pinned to
 * 0 so the same question gives the same tool calls, which is what makes a run
 * reproducible and a disagreement meaningful.
 */
function supportsTemperature(model: string): boolean {
  return !/^(o\d|gpt-5)/i.test(model.trim())
}

/** The shape LangChain reports token usage in. */
interface UsageMetadata {
  input_tokens?: number
  output_tokens?: number
  total_tokens?: number
}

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
  /** Where to append the JSONL turn log. Logging is skipped when unset. */
  logPath?: string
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
  /** generate_patterns calls made in the current turn, per netlist handle. */
  private readonly generateRuns = new Map<string, number>()
  private description: Record<string, unknown> = {}
  private readonly logPath?: string
  /**
   * What the last turn recorded. The same object the JSONL log receives, kept
   * in memory so a caller that drives the agent directly -- the experiment
   * runner -- can read a turn's tokens and tool calls without parsing a file.
   */
  lastTurn: Record<string, unknown> | null = null

  private constructor(
    private readonly settings: AgentSettings,
    environment: AgentEnvironment
  ) {
    this.logPath = environment.logPath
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
          stderr: 'pipe',
          // Declared for any adapter path that reads it, but not relied upon:
          // the agent's tool node supplies its own config, and the MCP request
          // timeout is taken from that. `withTimeout` below is what actually
          // raises it.
          defaultToolTimeout: TOOL_TIMEOUT_MS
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

    const temperature = supportsTemperature(this.settings.model)
    const model = new ChatOpenAI({
      apiKey: this.settings.apiKey,
      model: this.settings.model,
      streaming: true,
      ...(temperature ? { temperature: 0 } : {}),
      ...(this.settings.baseUrl ? { configuration: { baseURL: this.settings.baseUrl } } : {})
    })

    this.description = {
      model: this.settings.model,
      temperature: temperature ? 0 : 'model default (not accepted)',
      baseUrl: this.settings.baseUrl ?? 'https://api.openai.com/v1',
      toolTimeoutMs: TOOL_TIMEOUT_MS,
      maxGenerateRunsPerNetlist: MAX_GENERATE_RUNS_PER_NETLIST,
      // Tracing sends prompts, tool arguments and results to LangSmith, so
      // whether it is on belongs in the startup line rather than being left to
      // be discovered from the dashboard.
      tracing:
        process.env.LANGSMITH_TRACING === 'true'
          ? `${process.env.LANGSMITH_PROJECT ?? 'default'} at ` +
            `${process.env.LANGSMITH_ENDPOINT ?? 'https://api.smith.langchain.com'}`
          : 'off',
      tools: this.toolNames
    }
    this.log('agent ready', this.description)

    this.agent = createAgent({
      model,
      tools: tools.map((entry) => this.prepare(entry)),
      systemPrompt: SYSTEM_PROMPT,
      checkpointer: this.checkpointer
    })

  }

  /**
   * Wraps every tool so each call carries the raised request timeout, and
   * wraps generate_patterns so the per-turn cap is a property of the tool
   * rather than an instruction. The refusal is returned as an ordinary tool
   * result, so the model sees it, can explain it, and still answers.
   */
  private prepare(entry: DynamicStructuredTool): DynamicStructuredTool {
    const agent = this
    const capped = bareName(entry.name) === 'generate_patterns'
    return new DynamicStructuredTool({
      name: entry.name,
      description: entry.description,
      schema: entry.schema,
      // The adapter's tools return [content, artifact]; the wrapper has to
      // declare the same shape or the agent reads the tuple as the message.
      responseFormat: entry.responseFormat,
      func: async (input: Record<string, unknown>, runManager, config) => {
        const handle = String(input.netlist_handle ?? 'unknown')
        const used = capped ? agent.generateRuns.get(handle) ?? 0 : 0
        if (capped && used >= MAX_GENERATE_RUNS_PER_NETLIST) {
          // Structured like every other tool result: the claim checker parses
          // what tools return, and a bare sentence would arrive as raw text.
          const refusal = {
            refused: true,
            reason: 'run_limit_reached',
            limit: MAX_GENERATE_RUNS_PER_NETLIST,
            netlist_handle: handle,
            message:
              `This turn has already run generate_patterns ` +
              `${MAX_GENERATE_RUNS_PER_NETLIST} times on ${handle}, which is the limit. ` +
              'Report the best result obtained so far and say the limit was reached; do not ' +
              'call generate_patterns again for this netlist.'
          }
          return [JSON.stringify(refusal, null, 2), refusal]
        }
        if (capped) agent.generateRuns.set(handle, used + 1)
        // Call the wrapped tool's own function rather than invoking it as a
        // Runnable. LangChain propagates the run tree through AsyncLocalStorage,
        // so a nested invoke is traced as a second run whatever config it is
        // given, and every generation would appear twice in the interface.
        return entry.func(input, runManager, withTimeout(config))
      }
    }) as DynamicStructuredTool
  }

  private log(message: string, detail?: unknown): void {
    // eslint-disable-next-line no-console
    console.log(`[assistant] ${message}${detail ? ' ' + JSON.stringify(detail) : ''}`)
  }

  get tools(): string[] {
    return this.toolNames
  }

  get ready(): boolean {
    return this.agent !== null
  }

  /** Model name and settings, for the status line and the log. */
  get configuration(): Record<string, unknown> {
    return this.description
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
  private async load(file: Attachment, signal?: AbortSignal): Promise<LoadedNetlist> {
    const raw = await this.tool('load_netlist').invoke(
      { content: file.content, name: file.name },
      withTimeout({ signal } as never)
    )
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
  async *send(
    text: string,
    attachments: Attachment[] = [],
    signal?: AbortSignal
  ): AsyncGenerator<AgentEvent> {
    // The cap is per user turn, so the tally starts empty each time.
    this.generateRuns.clear()
    const started = Date.now()
    const record: Record<string, unknown> = {
      at: new Date().toISOString(),
      question: text,
      attachments: attachments.map((file) => file.name),
      model: this.settings.model,
      settings: this.description,
      // Always present, so a reader can tell "no usage reported" from
      // "this field was never written".
      // Summed across every model call of the turn. Keeping only the last
      // call's usage, as this did, undercounts a tool-using turn by however
      // many calls preceded the final one.
      tokens: { input: 0, output: 0, total: 0 } as {
        input: number
        output: number
        total: number
      },
      modelCalls: 0,
      toolCalls: [] as unknown[],
      handles: new Set<string>()
    }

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
        loaded.push(await this.load(file, signal))
      } catch (error) {
        // A netlist that will not parse is the user's problem to fix, not
        // something to ask a model about: report the engine's own diagnostic
        // and stop before spending a turn.
        const message = engineDiagnostic(error)
        yield { type: 'tool', id, name: 'load_netlist', status: 'failed', detail: message }
        yield { type: 'error', message: `${file.name} could not be loaded. ${message}` }
        yield { type: 'done' }
        this.write({ ...record, outcome: 'load_failed', error: message })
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
    let answer = ''

    try {
      const stream = this.agent.streamEvents(
        { messages: [new HumanMessage(content)] },
        { version: 'v2', configurable: { thread_id: this.thread }, recursionLimit: 40, signal }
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
          if (piece) {
            answer += piece
            yield { type: 'token', text: piece }
          }
        } else if (event.event === 'on_tool_start') {
          seen.set(event.run_id, event.name)
          ;(record.toolCalls as unknown[]).push({
            name: bareName(event.name),
            arguments: event.data?.input,
            runId: event.run_id
          })
          for (const match of JSON.stringify(event.data?.input ?? '').matchAll(/\brp_[0-9a-f]{8}\b/g))
            this.remember(match[0], record)
          yield {
            type: 'tool',
            id: event.run_id,
            name: bareName(event.name),
            status: 'running',
            detail: describeCall(event.name, event.data?.input)
          }
        } else if (event.event === 'on_tool_end') {
          const raw = String((event.data?.output as { content?: unknown })?.content ?? '')
          const failed = raw.startsWith('error:') || /"refused":\s*true/.test(raw)
          for (const match of raw.matchAll(/\brp_[0-9a-f]{8}\b/g)) this.remember(match[0], record)
          const call = (record.toolCalls as { runId?: string }[]).find(
            (entry) => entry.runId === event.run_id
          )
          if (call) Object.assign(call, { result: raw, failed })
          yield {
            type: 'tool',
            id: event.run_id,
            name: bareName(seen.get(event.run_id) ?? event.name),
            status: failed ? 'failed' : 'done',
            detail: failed ? raw.replace(/^error:/, '').trim().slice(0, 160) : undefined
          }
        } else if (event.event === 'on_chat_model_end') {
          const totals = record.tokens as { input: number; output: number; total: number }
          record.modelCalls = (record.modelCalls as number) + 1
          const usage = (event.data?.output as { usage_metadata?: UsageMetadata })?.usage_metadata
          if (usage) {
            totals.input += usage.input_tokens ?? 0
            totals.output += usage.output_tokens ?? 0
            totals.total +=
              usage.total_tokens ?? (usage.input_tokens ?? 0) + (usage.output_tokens ?? 0)
          }
        }
      }
      yield { type: 'done' }
      this.write({
        ...record,
        outcome: 'answered',
        answer,
        ms: Date.now() - started
      })
    } catch (error) {
      // A turn the user stopped is not a failure to report as one.
      if (signal?.aborted) {
        yield { type: 'done' }
        this.write({ ...record, outcome: 'cancelled', ms: Date.now() - started })
        return
      }
      const message = (error as Error).message
      yield { type: 'error', message }
      yield { type: 'done' }
      this.write({ ...record, outcome: 'error', error: message, ms: Date.now() - started })
    }
  }

  private remember(handle: string, record: Record<string, unknown>): void {
    ;(record.handles as Set<string>).add(handle)
  }

  /** Append one turn to the log. The API key never reaches it. */
  private write(entry: Record<string, unknown>): void {
    this.lastTurn = entry
    if (!this.logPath) return
    try {
      // A Set serialises as {}, so the handles would be lost from the log.
      appendFileSync(
        this.logPath,
        JSON.stringify(entry, (_key, value) =>
          value instanceof Set ? [...value] : value) + '\n'
      )
    } catch {
      // Logging is best effort; a turn must not fail because a log cannot.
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

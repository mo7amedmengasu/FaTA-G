import { useCallback, useEffect, useRef, useState } from 'react'
import Markdown from './Markdown'
import { basename } from '../lib/format'
import type { AgentEvent, AgentStatus, Attachment, ReportJson } from '../lib/types'

type Step = { id: string; name: string; status: 'running' | 'done' | 'failed'; detail?: string }

interface Turn {
  id: number
  who: 'me' | 'bot'
  text: string
  steps?: Step[]
  attachments?: string[]
  failed?: boolean
}

const SUGGESTIONS = [
  'Generate test patterns for c432',
  'Compare PODEM and FAN on c880',
  'Which faults in c2670 are redundant?',
  'Explain the difference between FC, TC and AE'
]

const TOOL_LABELS: Record<string, string> = {
  load_netlist: 'Loading netlist',
  list_benchmarks: 'Listing benchmarks',
  generate_patterns: 'Generating patterns',
  simulate_faults: 'Simulating faults',
  compare_algorithms: 'Comparing algorithms',
  query_report: 'Reading report'
}

/**
 * The assistant runs its own analyses and is not given the report shown in the
 * main panel, so the greeting must not invite questions about it. Offering to
 * discuss results it cannot see is the quickest way to get an answer invented.
 */
function greeting(report: ReportJson | null): string {
  const opening =
    'Drop a .bench file here or name a bundled circuit, and ask me to generate test patterns. ' +
    'I run the real engine — every number I quote comes from a run I made myself.'
  if (!report) return opening
  return (
    opening +
    `\n\nThe ${basename(report.circuit.netlist)} results in the main panel came from the Run ` +
    'button and are not shared with me. Attach that netlist or name it, and I will analyse it ' +
    'here.'
  )
}

interface Props {
  width: number
  report: ReportJson | null
}

export default function ChatPanel({ width, report }: Props): React.JSX.Element {
  const [turns, setTurns] = useState<Turn[]>([{ id: 0, who: 'bot', text: greeting(report) }])
  const [draft, setDraft] = useState('')
  const [busy, setBusy] = useState(false)
  const [status, setStatus] = useState<AgentStatus | null>(null)
  const [setupOpen, setSetupOpen] = useState(false)
  const [keyDraft, setKeyDraft] = useState('')
  const [modelDraft, setModelDraft] = useState('')
  const [pending, setPending] = useState<Attachment[]>([])
  const [dropping, setDropping] = useState(false)
  const logRef = useRef<HTMLDivElement>(null)
  /** The turn currently being streamed into, so events never hit a stale index. */
  const activeId = useRef<number | null>(null)

  useEffect(() => {
    void window.fatag.agentStatus().then((s) => {
      setStatus(s)
      setModelDraft(s.model)
      if (!s.configured) setSetupOpen(true)
    })
  }, [])

  useEffect(() => {
    logRef.current?.scrollTo({ top: logRef.current.scrollHeight, behavior: 'smooth' })
  }, [turns, busy])

  // One subscription for the life of the panel; events are routed to whichever
  // turn is active, which is why `activeId` is a ref rather than state.
  useEffect(() => {
    return window.fatag.onAgentEvent((event: AgentEvent) => {
      const target = activeId.current
      if (target === null) return
      setTurns((prev) =>
        prev.map((turn) => {
          if (turn.id !== target) return turn
          if (event.type === 'token') return { ...turn, text: turn.text + event.text }
          if (event.type === 'error')
            return { ...turn, failed: true, text: turn.text || event.message }
          if (event.type === 'tool') {
            const steps = [...(turn.steps ?? [])]
            const at = steps.findIndex((s) => s.id === event.id)
            const step: Step = {
              id: event.id,
              name: event.name,
              status: event.status,
              detail: event.detail
            }
            if (at >= 0) steps[at] = { ...steps[at], ...step }
            else steps.push(step)
            return { ...turn, steps }
          }
          return turn
        })
      )
      if (event.type === 'done') {
        activeId.current = null
        setBusy(false)
      }
    })
  }, [])

  const send = useCallback(
    async (text: string) => {
      const question = text.trim()
      if ((!question && pending.length === 0) || busy) return
      const attached = pending
      setDraft('')
      setPending([])
      setBusy(true)
      const mine = Date.now()
      const reply = mine + 1
      activeId.current = reply
      setTurns((prev) => [
        ...prev,
        { id: mine, who: 'me', text: question, attachments: attached.map((a) => a.name) },
        { id: reply, who: 'bot', text: '' }
      ])
      const outcome = await window.fatag.agentSend(question, attached)
      if (!outcome.accepted) {
        activeId.current = null
        setBusy(false)
        setTurns((prev) =>
          prev.map((t) =>
            t.id === reply ? { ...t, failed: true, text: outcome.reason ?? 'refused' } : t
          )
        )
      }
    },
    [busy, pending]
  )

  const saveSettings = useCallback(async () => {
    const next = await window.fatag.agentConfigure({
      apiKey: keyDraft || undefined,
      model: modelDraft || undefined
    })
    setStatus(next)
    setKeyDraft('')
    if (next.ready) setSetupOpen(false)
  }, [keyDraft, modelDraft])

  // Dropping a .bench onto the panel attaches it to the next message rather than
  // loading it into the main view, so chat and the Run button stay independent.
  const onDrop = useCallback((event: React.DragEvent) => {
    event.preventDefault()
    event.stopPropagation()
    setDropping(false)
    const files = Array.from(event.dataTransfer?.files ?? [])
    void Promise.all(
      files
        .filter((file) => file.name.endsWith('.bench'))
        .map(async (file) => ({ name: file.name, content: await file.text() }))
    ).then((loaded) => {
      if (loaded.length) setPending((prev) => [...prev, ...loaded])
    })
  }, [])

  const badge = !status
    ? 'checking'
    : status.ready
      ? status.model
      : status.configured
        ? 'unavailable'
        : 'no API key'

  return (
    <div
      className="chat-rail"
      style={{ width }}
      onDragOver={(e) => {
        e.preventDefault()
        e.stopPropagation()
        setDropping(true)
      }}
      onDragLeave={() => setDropping(false)}
      onDrop={onDrop}
    >
      <div className="panel-head">
        <span>Assistant</span>
        <span style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
          <span
            className="muted"
            style={{ fontSize: 10, textTransform: 'none', letterSpacing: 0 }}
            title={status?.message ?? ''}
          >
            {badge}
          </span>
          <button
            className="btn small ghost"
            onClick={() => setSetupOpen((open) => !open)}
            title="Model settings"
          >
            {setupOpen ? 'Close' : 'Settings'}
          </button>
        </span>
      </div>

      {setupOpen && (
        <div className="chat-setup">
          <label className="field-label" htmlFor="agent-key">
            OpenAI API key
          </label>
          <input
            id="agent-key"
            className="control"
            type="password"
            autoComplete="off"
            placeholder={status?.configured ? 'stored — type to replace' : 'sk-…'}
            value={keyDraft}
            onChange={(e) => setKeyDraft(e.target.value)}
          />
          <label className="field-label" htmlFor="agent-model">
            Model
          </label>
          <input
            id="agent-model"
            className="control"
            placeholder="gpt-4o-mini"
            value={modelDraft}
            onChange={(e) => setModelDraft(e.target.value)}
          />
          <div className="chat-setup-actions">
            <button className="btn primary small" onClick={() => void saveSettings()}>
              Save
            </button>
            {status?.tools?.length ? (
              <span className="muted" style={{ fontSize: 10 }}>
                {status.tools.length} tools connected
              </span>
            ) : null}
          </div>
          {status?.message && <div className="chat-note">{status.message}</div>}
          <div className="chat-note muted">
            The key is encrypted with the system credential store and never leaves this machine
            except in requests to OpenAI.
          </div>
        </div>
      )}

      <div className={`chat-log${dropping ? ' dropping' : ''}`} ref={logRef}>
        {turns.map((turn) => (
          <div className={`msg ${turn.who}${turn.failed ? ' failed' : ''}`} key={turn.id}>
            <div className="who">{turn.who === 'me' ? 'You' : 'Assistant'}</div>
            {turn.attachments?.map((name) => (
              <div className="chip-file mono" key={name}>
                {name}
              </div>
            ))}
            {turn.steps?.map((step) => (
              <div className={`tool-step ${step.status}`} key={step.id}>
                <span className="dot" />
                <span>
                  {TOOL_LABELS[step.name] ?? step.name}
                  {step.detail ? <span className="muted"> · {step.detail}</span> : null}
                </span>
              </div>
            ))}
            {turn.text ? (
              turn.who === 'bot' && !turn.failed ? (
                <Markdown text={turn.text} />
              ) : (
                <div style={{ whiteSpace: 'pre-wrap' }}>{turn.text}</div>
              )
            ) : null}
            {!turn.text && !turn.steps?.length && turn.who === 'bot' && busy ? (
              <div className="running">
                <span className="spinner" /> thinking…
              </div>
            ) : null}
          </div>
        ))}
      </div>

      {pending.length > 0 && (
        <div className="chat-attachments">
          {pending.map((file, index) => (
            <span className="chip-file mono" key={file.name + index}>
              {file.name}
              <button
                onClick={() => setPending((prev) => prev.filter((_, i) => i !== index))}
                aria-label={`Remove ${file.name}`}
              >
                ×
              </button>
            </span>
          ))}
        </div>
      )}

      {turns.length <= 1 && status?.ready && (
        <div className="chat-suggest">
          {SUGGESTIONS.map((s) => (
            <button key={s} onClick={() => void send(s)}>
              {s}
            </button>
          ))}
        </div>
      )}

      <div className="chat-input">
        <input
          className="control"
          placeholder={
            status?.ready ? 'Ask, or drop a .bench file…' : 'Add an API key to start'
          }
          value={draft}
          disabled={!status?.ready}
          onChange={(e) => setDraft(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === 'Enter') void send(draft)
          }}
        />
        {busy ? (
          <button className="btn small" onClick={() => void window.fatag.agentCancel()}>
            Stop
          </button>
        ) : (
          <button
            className="btn primary"
            disabled={!status?.ready || (!draft.trim() && pending.length === 0)}
            onClick={() => void send(draft)}
          >
            Send
          </button>
        )}
      </div>
    </div>
  )
}

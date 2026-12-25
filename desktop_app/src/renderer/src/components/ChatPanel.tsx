import { useEffect, useRef, useState } from 'react'
import type { ReportJson } from '../lib/types'

export interface ChatMessage {
  id: number
  who: 'me' | 'bot'
  text: string
}

/**
 * The assistant is not wired to a model yet. Everything it needs is funnelled
 * through `respond`, which receives the question and the current report, so
 * swapping in a real backend means replacing this one function and nothing
 * else in the component.
 */
export type Responder = (question: string, report: ReportJson | null) => Promise<string>

const PLACEHOLDER: Responder = async (question, report) => {
  await new Promise((r) => setTimeout(r, 350))
  if (!report) {
    return (
      'No analysis has been run yet, so I have no results to talk about. ' +
      'Load a netlist and run the tool, then ask me again.\n\n' +
      '(The assistant is a placeholder — connect a model in ChatPanel.tsx.)'
    )
  }
  return (
    `The assistant is not connected to a model yet, so I cannot answer "${question}" properly.\n\n` +
    `What I can see from the current run: ${report.circuit.netlist} produced ` +
    `${report.atpg.detected} detected, ${report.atpg.undetectable} proven undetectable and ` +
    `${report.atpg.aborted} aborted faults, with test coverage ` +
    `${report.coverage.tc === null ? 'N/A' : report.coverage.tc.toFixed(2) + '%'}.\n\n` +
    'Wire a backend into the `respond` prop to replace this message.'
  )
}

const SUGGESTIONS = [
  'Explain the coverage numbers',
  'Why are some faults redundant?',
  'Which algorithm should I use?',
  'What does ATPG effectiveness mean?'
]

interface Props {
  width: number
  report: ReportJson | null
  respond?: Responder
}

export default function ChatPanel({ width, report, respond = PLACEHOLDER }: Props): React.JSX.Element {
  const [messages, setMessages] = useState<ChatMessage[]>([
    {
      id: 0,
      who: 'bot',
      text:
        'I can explain the analysis once a model is connected. Run a netlist and ask about ' +
        'coverage, redundant faults, or which algorithm fits your circuit.'
    }
  ])
  const [draft, setDraft] = useState('')
  const [busy, setBusy] = useState(false)
  const logRef = useRef<HTMLDivElement>(null)

  useEffect(() => {
    logRef.current?.scrollTo({ top: logRef.current.scrollHeight, behavior: 'smooth' })
  }, [messages, busy])

  async function send(text: string): Promise<void> {
    const question = text.trim()
    if (!question || busy) return
    setDraft('')
    setBusy(true)
    setMessages((prev) => [...prev, { id: Date.now(), who: 'me', text: question }])
    try {
      const answer = await respond(question, report)
      setMessages((prev) => [...prev, { id: Date.now() + 1, who: 'bot', text: answer }])
    } catch (error) {
      setMessages((prev) => [
        ...prev,
        { id: Date.now() + 1, who: 'bot', text: `The assistant failed: ${(error as Error).message}` }
      ])
    } finally {
      setBusy(false)
    }
  }

  return (
    <div className="chat-rail" style={{ width }}>
      <div className="panel-head">
        <span>Assistant</span>
        <span className="muted" style={{ fontSize: 10, textTransform: 'none', letterSpacing: 0 }}>
          not connected
        </span>
      </div>

      <div className="chat-log" ref={logRef}>
        {messages.map((m) => (
          <div className={`msg ${m.who}`} key={m.id}>
            <div className="who">{m.who === 'me' ? 'You' : 'Assistant'}</div>
            <div style={{ whiteSpace: 'pre-wrap' }}>{m.text}</div>
          </div>
        ))}
        {busy && (
          <div className="msg bot">
            <div className="running"><span className="spinner" /> thinking…</div>
          </div>
        )}
      </div>

      {messages.length <= 1 && (
        <div className="chat-suggest">
          {SUGGESTIONS.map((s) => (
            <button key={s} onClick={() => void send(s)}>{s}</button>
          ))}
        </div>
      )}

      <div className="chat-input">
        <input
          className="control"
          placeholder="Ask about the results…"
          value={draft}
          onChange={(e) => setDraft(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === 'Enter') void send(draft)
          }}
        />
        <button className="btn" disabled={busy || !draft.trim()} onClick={() => void send(draft)}>
          Send
        </button>
      </div>
    </div>
  )
}

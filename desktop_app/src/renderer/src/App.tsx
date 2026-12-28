import { useCallback, useEffect, useState } from 'react'
import ConfigPanel from './components/ConfigPanel'
import Results from './components/Results'
import ChatPanel from './components/ChatPanel'
import WindowChrome from './components/WindowChrome'
import Splitter from './components/Splitter'
import type { ReportJson, RunConfig, ToolError } from './lib/types'
import { basename } from './lib/format'

const DEFAULTS: RunConfig = {
  mode: 'atpg',
  algorithm: 'podem',
  collapse: 'equiv',
  fill: 'random',
  seed: 1,
  backtrackLimit: 1000,
  timeLimitSeconds: 60,
  noDrop: false,
  satFallback: true,
  simAlgorithm: 'sppf'
}

const RAIL_DEFAULT = 320
const CHAT_DEFAULT = 340

/** Panel widths survive a restart; a bad stored value falls back to the default. */
function storedWidth(key: string, fallback: number): number {
  try {
    const raw = Number(localStorage.getItem(key))
    return Number.isFinite(raw) && raw > 0 ? raw : fallback
  } catch {
    return fallback
  }
}

interface Outcome {
  report: ReportJson
  text: string
  wallSeconds: number
  warnings: string[]
  faultsimMode: boolean
}

export default function App(): React.JSX.Element {
  const [binary, setBinary] = useState<string | null>(null)
  const [netlist, setNetlist] = useState<string | null>(null)
  const [vectors, setVectors] = useState<string | null>(null)
  const [config, setConfig] = useState<RunConfig>(DEFAULTS)
  const [running, setRunning] = useState(false)
  const [outcome, setOutcome] = useState<Outcome | null>(null)
  const [error, setError] = useState<ToolError | null>(null)
  const [railWidth, setRailWidth] = useState(() => storedWidth('fatag.railWidth', RAIL_DEFAULT))
  const [chatWidth, setChatWidth] = useState(() => storedWidth('fatag.chatWidth', CHAT_DEFAULT))

  useEffect(() => {
    try {
      localStorage.setItem('fatag.railWidth', String(railWidth))
      localStorage.setItem('fatag.chatWidth', String(chatWidth))
    } catch {
      // Storage can be unavailable; the widths simply will not persist.
    }
  }, [railWidth, chatWidth])

  useEffect(() => {
    void window.fatag.locateTool().then(setBinary)
  }, [])

  const pickBinary = useCallback(async () => {
    const chosen = await window.fatag.pickBinary()
    if (chosen) setBinary(chosen)
  }, [])

  const pickNetlist = useCallback(async () => {
    const chosen = await window.fatag.openFile('bench')
    if (chosen) {
      setNetlist(chosen.path)
      setOutcome(null)
      setError(null)
    }
  }, [])

  const pickVectors = useCallback(async () => {
    const chosen = await window.fatag.openFile('vectors')
    if (chosen) setVectors(chosen.path)
  }, [])

  const save = useCallback((contents: string, suggested: string) => {
    void window.fatag.save(contents, suggested)
  }, [])

  const ready = Boolean(
    binary && netlist && (config.mode === 'atpg' || vectors)
  )

  const run = useCallback(async () => {
    if (!binary || !netlist) return
    setRunning(true)
    setError(null)
    try {
      const result = await window.fatag.run({
        binary,
        netlist,
        config,
        vectors: config.mode === 'faultsim' ? vectors ?? undefined : undefined
      })
      if (result.ok) {
        setOutcome({
          report: result.report,
          text: result.text,
          wallSeconds: result.wallSeconds,
          warnings: result.warnings,
          faultsimMode: config.mode === 'faultsim'
        })
      } else {
        setOutcome(null)
        setError(result.error)
      }
    } finally {
      setRunning(false)
    }
  }, [binary, netlist, config, vectors])

  // Dropping a file anywhere in the window loads it, routed by extension. The
  // path comes from the preload bridge: Electron removed File.path in version
  // 32, and reading it directly leaves every drop silently doing nothing.
  useEffect(() => {
    const over = (e: DragEvent): void => e.preventDefault()
    const drop = (e: DragEvent): void => {
      e.preventDefault()
      const file = e.dataTransfer?.files?.[0]
      if (!file) return
      const path = window.fatag.getPathForFile(file)
      if (!path) {
        setError({
          code: 'E00',
          line: 0,
          message: `could not read the location of "${file.name}". Open it with the ` +
                   'buttons on the left instead.',
          raw: '',
          exitCode: 0
        })
        return
      }
      if (path.endsWith('.bench')) {
        setNetlist(path)
        setOutcome(null)
        setError(null)
      } else {
        setVectors(path)
      }
    }
    window.addEventListener('dragover', over)
    window.addEventListener('drop', drop)
    return () => {
      window.removeEventListener('dragover', over)
      window.removeEventListener('drop', drop)
    }
  }, [])

  return (
    <div className="shell">
      <div
        className="titlebar"
        onDoubleClick={(e) => {
          if ((e.target as HTMLElement).closest('button, input, select')) return
          void window.fatag.toggleMaximize()
        }}
      >
        <div className="brand">
          <div className="brand-mark" />
          <div>
            <div className="brand-name">FaTA-G Studio</div>
          </div>
        </div>
        <div className="brand-sub">Fault analysis &amp; test pattern generation</div>
        <div className="titlebar-spacer" />
        {netlist && <div className="binary-chip"><span className="path">{basename(netlist)}</span></div>}
        <div className="binary-chip">
          <span className="path" title={binary ?? ''}>{binary ?? 'engine not found'}</span>
          <button className="btn small ghost" onClick={pickBinary}>
            {binary ? 'Change' : 'Locate'}
          </button>
        </div>
        <WindowChrome />
      </div>

      {running && <div className="progress" />}

      <div className="body">
        <ConfigPanel
          width={railWidth}
          config={config}
          onChange={setConfig}
          netlist={netlist}
          vectors={vectors}
          onPickNetlist={() => void pickNetlist()}
          onPickVectors={() => void pickVectors()}
          onClearVectors={() => setVectors(null)}
          onRun={() => void run()}
          running={running}
          ready={ready}
        />

        <Splitter
          side="left"
          width={railWidth}
          min={260}
          max={560}
          onChange={setRailWidth}
          onReset={() => setRailWidth(RAIL_DEFAULT)}
        />

        <div className="main">
          {!binary && (
            <div className="banner error">
              <span className="code">!</span>
              <div className="msg">
                The <span className="mono">fata-g</span> executable was not found next to this
                application. Use <strong>Locate</strong> in the header to point at it, or build it
                with <span className="mono">cmake --build --preset linux-release</span>.
              </div>
            </div>
          )}

          {error && (
            <div className="banner error">
              <span className="code">{error.code}</span>
              <div className="msg">
                {error.message}
                <div className="where">
                  {error.line > 0 && `line ${error.line} · `}exit status {error.exitCode}
                </div>
              </div>
            </div>
          )}

          {outcome?.warnings.map((w) => (
            <div className="banner warn" key={w}>
              <span className="code">!</span>
              <div className="msg">{w.replace(/^WARNING:\s*/, '')}</div>
            </div>
          ))}

          {outcome ? (
            <Results
              report={outcome.report}
              text={outcome.text}
              wallSeconds={outcome.wallSeconds}
              faultsimMode={outcome.faultsimMode}
              onSave={save}
            />
          ) : (
            !error && (
              <div className="empty">
                <div className="icon" />
                <div className="t">
                  {running ? 'Analysis in progress' : 'No analysis yet'}
                </div>
                <div className="s">
                  {running ? (
                    <span className="running"><span className="spinner" /> running the engine…</span>
                  ) : netlist ? (
                    config.mode === 'faultsim' && !vectors
                      ? 'Fault simulation needs a vector file. Open one on the left.'
                      : 'Press Run analysis to generate patterns and coverage.'
                  ) : (
                    'Open a .bench netlist on the left, or drop one anywhere in this window.'
                  )}
                </div>
              </div>
            )
          )}
        </div>

        <Splitter
          side="right"
          width={chatWidth}
          min={280}
          max={680}
          onChange={setChatWidth}
          onReset={() => setChatWidth(CHAT_DEFAULT)}
        />

        <ChatPanel width={chatWidth} report={outcome?.report ?? null} />
      </div>
    </div>
  )
}

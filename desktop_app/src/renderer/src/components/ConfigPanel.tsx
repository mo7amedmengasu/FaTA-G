import type { RunConfig } from '../lib/types'
import { basename } from '../lib/format'

interface Props {
  width: number
  config: RunConfig
  onChange: (next: RunConfig) => void
  netlist: string | null
  vectors: string | null
  onPickNetlist: () => void
  onPickVectors: () => void
  onClearVectors: () => void
  onRun: () => void
  running: boolean
  ready: boolean
}

const ALGORITHMS: Array<{ value: RunConfig['algorithm']; label: string; note: string }> = [
  { value: 'podem', label: 'PODEM', note: 'Specification default. Primary-input decisions, forward implication.' },
  { value: 'fan', label: 'FAN', note: 'Bidirectional implication, head-line decisions, justification frontier.' },
  { value: 'd', label: 'D-algorithm', note: 'Classical D-cube search. Much slower on the larger circuits.' },
  { value: 'sat', label: 'SAT', note: 'Complete miter solved by CDCL. No structural search.' }
]

export default function ConfigPanel(props: Props): React.JSX.Element {
  const { config, onChange } = props
  const set = <K extends keyof RunConfig>(key: K, value: RunConfig[K]): void =>
    onChange({ ...config, [key]: value })

  const algorithmNote = ALGORITHMS.find((a) => a.value === config.algorithm)?.note

  return (
    <div className="rail" style={{ width: props.width }}>
      <div className="panel-head">Run setup</div>
      <div className="panel-body">
        <div className="field">
          <label>Netlist</label>
          {props.netlist ? (
            <div className="file-chip">
              <span className="name" title={props.netlist}>{basename(props.netlist)}</span>
              <button className="btn small ghost" onClick={props.onPickNetlist}>Change</button>
            </div>
          ) : (
            <div className="drop" onClick={props.onPickNetlist}>
              <div className="big">Open a .bench netlist</div>
              <div className="small">ISCAS-85 / ISCAS-89 BENCH format</div>
            </div>
          )}
        </div>

        <div className="field">
          <label>Mode</label>
          <div className="segmented">
            <button
              className={config.mode === 'atpg' ? 'on' : ''}
              onClick={() => set('mode', 'atpg')}
            >
              ATPG
            </button>
            <button
              className={config.mode === 'faultsim' ? 'on' : ''}
              onClick={() => set('mode', 'faultsim')}
            >
              Fault sim
            </button>
          </div>
        </div>

        {config.mode === 'faultsim' && (
          <div className="field">
            <label>Vector file (required)</label>
            {props.vectors ? (
              <div className="file-chip">
                <span className="name" title={props.vectors}>{basename(props.vectors)}</span>
                <button className="btn small ghost" onClick={props.onClearVectors}>Clear</button>
              </div>
            ) : (
              <div className="drop" onClick={props.onPickVectors}>
                <div className="big">Open a vector file</div>
                <div className="small">One pattern per line, one bit per primary input</div>
              </div>
            )}
          </div>
        )}
      </div>

      <div className="panel-head">Algorithm</div>
      <div className="panel-body">
        <div className="field">
          <select
            className="control"
            value={config.algorithm}
            disabled={config.mode === 'faultsim'}
            onChange={(e) => set('algorithm', e.target.value as RunConfig['algorithm'])}
          >
            {ALGORITHMS.map((a) => (
              <option key={a.value} value={a.value}>{a.label}</option>
            ))}
          </select>
          <div className="muted" style={{ fontSize: 11, marginTop: 5 }}>
            {config.mode === 'faultsim'
              ? 'Fault simulation replays the supplied vectors; no search runs.'
              : algorithmNote}
          </div>
        </div>

        <label className="check">
          <input
            type="checkbox"
            checked={config.satFallback}
            disabled={config.mode === 'faultsim' || config.algorithm === 'sat'}
            onChange={(e) => set('satFallback', e.target.checked)}
          />
          <span>
            SAT fallback
            <div className="hint">Decide faults the structural search abandons</div>
          </span>
        </label>
      </div>

      <div className="panel-head">Fault list</div>
      <div className="panel-body">
        <div className="field">
          <label>Collapsing</label>
          <select
            className="control"
            value={config.collapse}
            onChange={(e) => set('collapse', e.target.value as RunConfig['collapse'])}
          >
            <option value="equiv">Structural equivalence (default)</option>
            <option value="none">None — evaluate every line</option>
            <option value="dominance">Dominance (extension)</option>
            <option value="both">Equivalence + dominance (extension)</option>
          </select>
        </div>
        <div className="field">
          <label>Fault simulator</label>
          <select
            className="control"
            value={config.simAlgorithm}
            onChange={(e) => set('simAlgorithm', e.target.value as RunConfig['simAlgorithm'])}
          >
            <option value="sppf">Parallel fault (default)</option>
            <option value="ppsf">Parallel pattern</option>
            <option value="serial">Serial</option>
          </select>
        </div>
        <label className="check">
          <input
            type="checkbox"
            checked={config.noDrop}
            onChange={(e) => set('noDrop', e.target.checked)}
          />
          <span>
            Disable fault dropping
            <div className="hint">Lists every detecting vector per fault</div>
          </span>
        </label>
      </div>

      <div className="panel-head">Search budget</div>
      <div className="panel-body">
        <div className="row2">
          <div className="field">
            <label>Seed</label>
            <input
              className="control mono"
              type="number"
              min={0}
              value={config.seed}
              onChange={(e) => set('seed', Math.max(0, Number(e.target.value) || 0))}
            />
          </div>
          <div className="field">
            <label>X-fill</label>
            <select
              className="control"
              value={config.fill}
              onChange={(e) => set('fill', e.target.value as RunConfig['fill'])}
            >
              <option value="random">Random</option>
              <option value="zero">Zero</option>
            </select>
          </div>
        </div>
        <div className="row2">
          <div className="field">
            <label>Backtrack limit</label>
            <input
              className="control mono"
              type="number"
              min={0}
              value={config.backtrackLimit}
              onChange={(e) => set('backtrackLimit', Math.max(0, Number(e.target.value) || 0))}
            />
          </div>
          <div className="field">
            <label>Time limit (s)</label>
            <input
              className="control mono"
              type="number"
              min={1}
              value={config.timeLimitSeconds}
              onChange={(e) => set('timeLimitSeconds', Math.max(1, Number(e.target.value) || 1))}
            />
          </div>
        </div>
        <div className="muted" style={{ fontSize: 11 }}>
          The backtrack limit is the primary control. The time limit is a safety net; when it
          stops a run the fault counts stop being reproducible across machines.
        </div>
      </div>

      <div className="panel-body">
        <button className="btn primary" onClick={props.onRun} disabled={!props.ready || props.running}>
          {props.running ? 'Running…' : 'Run analysis'}
        </button>
      </div>
    </div>
  )
}

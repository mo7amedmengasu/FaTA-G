import { useMemo, useState } from 'react'
import type { Bucket, ReportJson } from '../lib/types'
import { band, count, percent, seconds } from '../lib/format'

interface Props {
  report: ReportJson
  text: string
  wallSeconds: number
  faultsimMode: boolean
  onSave: (contents: string, suggested: string) => void
}

function Bars({ data }: { data: Record<string, Bucket> }): React.JSX.Element {
  const entries = Object.entries(data)
  return (
    <>
      {entries.map(([label, bucket]) => (
        <div className="bar-row" key={label}>
          <span className="lbl" title={`${bucket.detected} of ${bucket.total}`}>{label}</span>
          <div className="bar-track">
            <div className="bar-fill" style={{ width: `${bucket.percent ?? 0}%` }} />
          </div>
          <span className="pct">{percent(bucket.percent)}</span>
        </div>
      ))}
    </>
  )
}

export default function Results(props: Props): React.JSX.Element {
  const { report } = props
  const [tab, setTab] = useState<'overview' | 'faults' | 'vectors' | 'raw'>('overview')
  const [statusFilter, setStatusFilter] = useState<'all' | 'Detected' | 'Undetectable' | 'Aborted'>('all')
  const [search, setSearch] = useState('')

  const rows = useMemo(() => {
    const needle = search.trim().toLowerCase()
    return report.detection_table.filter((row) => {
      if (statusFilter !== 'all' && row.status !== statusFilter) return false
      if (!needle) return true
      return row.line.toLowerCase().includes(needle) || row.fault_id.toLowerCase().includes(needle)
    })
  }, [report.detection_table, statusFilter, search])

  const gateTypes = Object.entries(report.circuit.gate_types).filter(([, n]) => n > 0)
  const { detected, undetectable, aborted } = report.atpg
  const evaluated = report.faults.collapsed

  return (
    <>
      <div className="tabs">
        <button className={tab === 'overview' ? 'on' : ''} onClick={() => setTab('overview')}>
          Overview
        </button>
        <button className={tab === 'faults' ? 'on' : ''} onClick={() => setTab('faults')}>
          Detection table ({count(report.detection_table.length)})
        </button>
        <button className={tab === 'vectors' ? 'on' : ''} onClick={() => setTab('vectors')}>
          Vectors ({count(report.vectors.length)})
        </button>
        <button className={tab === 'raw' ? 'on' : ''} onClick={() => setTab('raw')}>
          Report
        </button>
      </div>

      {tab === 'overview' && (
        <>
          <div className="grid c4" style={{ marginBottom: 12 }}>
            <div className={`metric ${band(report.coverage.fc)}`}>
              <div className="k">Fault coverage</div>
              <div className="v">{percent(report.coverage.fc)}</div>
              <div className="sub">{count(detected)} of {count(evaluated)} faults</div>
            </div>
            <div className={`metric ${band(report.coverage.tc)}`}>
              <div className="k">Test coverage</div>
              <div className="v">{percent(report.coverage.tc)}</div>
              <div className="sub">redundant faults excluded</div>
            </div>
            <div className={`metric ${band(report.coverage.ae)}`}>
              <div className="k">ATPG effectiveness</div>
              <div className="v">{percent(report.coverage.ae)}</div>
              <div className="sub">resolved, detected or proven</div>
            </div>
            <div className={`metric ${aborted > 0 ? 'warn' : 'good'}`}>
              <div className="k">Aborted</div>
              <div className="v">{count(aborted)}</div>
              <div className="sub">{aborted === 0 ? 'every fault decided' : 'undecided faults'}</div>
            </div>
          </div>

          <div className="grid c3" style={{ marginBottom: 12 }}>
            <div className="metric"><div className="k">Detected</div><div className="v">{count(detected)}</div></div>
            <div className="metric"><div className="k">Proven undetectable</div><div className="v">{count(undetectable)}</div></div>
            <div className="metric">
              <div className="k">CPU time</div>
              <div className="v">{seconds(report.atpg.cpu_seconds)}</div>
              <div className="sub">wall {seconds(props.wallSeconds)}</div>
            </div>
          </div>

          <div className="grid c2">
            <div className="card">
              <div className="card-head">Circuit statistics</div>
              <div className="card-body">
                <dl className="kv">
                  <dt>Primary inputs</dt><dd>{count(report.circuit.primary_inputs)}</dd>
                  <dt>Primary outputs</dt><dd>{count(report.circuit.primary_outputs)}</dd>
                  <dt>Gates</dt><dd>{count(report.circuit.gates)}</dd>
                  <dt>Nets</dt><dd>{count(report.circuit.nets)}</dd>
                  <dt>Lines</dt><dd>{count(report.circuit.lines)}</dd>
                  <dt>Levels (max depth)</dt><dd>{count(report.circuit.levels_max_depth)}</dd>
                </dl>
                <div className="divider" />
                <div className="section-title">Gate types</div>
                <dl className="kv">
                  {gateTypes.map(([name, n]) => (
                    <div key={name} style={{ display: 'contents' }}>
                      <dt>{name}</dt><dd>{count(n)}</dd>
                    </div>
                  ))}
                </dl>
              </div>
            </div>

            <div className="card">
              <div className="card-head">Fault list</div>
              <div className="card-body">
                <dl className="kv">
                  <dt>Uncollapsed faults</dt><dd>{count(report.faults.uncollapsed)}</dd>
                  <dt>&nbsp;&nbsp;SA0 / SA1</dt>
                  <dd>{count(report.faults.uncollapsed_sa0)} / {count(report.faults.uncollapsed_sa1)}</dd>
                  <dt>Collapsing method</dt><dd>{report.faults.collapsing_method}</dd>
                  <dt>Collapsed faults</dt><dd>{count(report.faults.collapsed)}</dd>
                  <dt>&nbsp;&nbsp;SA0 / SA1</dt>
                  <dd>{count(report.faults.collapsed_sa0)} / {count(report.faults.collapsed_sa1)}</dd>
                  <dt>Evaluated list</dt><dd>{report.faults.evaluated_list}</dd>
                </dl>
                <div className="divider" />
                <div className="section-title">
                  {props.faultsimMode ? 'Simulation' : 'Test pattern generation'}
                </div>
                <dl className="kv">
                  <dt>Algorithm</dt><dd>{report.atpg.algorithm}</dd>
                  <dt>Seed</dt><dd>{report.atpg.seed}</dd>
                  <dt>Backtrack limit</dt><dd>{count(report.atpg.backtrack_limit)}</dd>
                  <dt>Patterns before compaction</dt><dd>{count(report.atpg.patterns_before_compaction)}</dd>
                  <dt>Patterns after compaction</dt><dd>{count(report.atpg.patterns_after_compaction)}</dd>
                  <dt>SA0 / SA1 coverage</dt>
                  <dd>{percent(report.coverage.sa0)} / {percent(report.coverage.sa1)}</dd>
                </dl>
              </div>
            </div>
          </div>

          <div className="grid c2" style={{ marginTop: 12 }}>
            <div className="card">
              <div className="card-head">Coverage by driver type</div>
              <div className="card-body"><Bars data={report.coverage.by_driver_type} /></div>
            </div>
            <div className="card">
              <div className="card-head">Coverage by level</div>
              <div className="card-body" style={{ maxHeight: 320, overflowY: 'auto' }}>
                <Bars data={report.coverage.by_level} />
              </div>
            </div>
          </div>
        </>
      )}

      {tab === 'faults' && (
        <div className="card">
          <div className="card-head">
            <span>Detection table</span>
            <span style={{ display: 'flex', gap: 8 }}>
              <input
                className="control"
                style={{ width: 180 }}
                placeholder="Filter by line or id"
                value={search}
                onChange={(e) => setSearch(e.target.value)}
              />
              <select
                className="control"
                style={{ width: 150 }}
                value={statusFilter}
                onChange={(e) => setStatusFilter(e.target.value as typeof statusFilter)}
              >
                <option value="all">All statuses</option>
                <option value="Detected">Detected</option>
                <option value="Undetectable">Undetectable</option>
                <option value="Aborted">Aborted</option>
              </select>
            </span>
          </div>
          <div className="table-wrap">
            <table className="data">
              <thead>
                <tr>
                  <th>Fault id</th><th>Line</th><th>Type</th><th>Status</th>
                  <th>Detecting vector(s)</th><th>Search</th>
                </tr>
              </thead>
              <tbody>
                {rows.slice(0, 4000).map((row) => (
                  <tr key={row.fault_id}>
                    <td>{row.fault_id}</td>
                    <td>{row.line}</td>
                    <td>{row.type}</td>
                    <td><span className={`pill ${row.status.toLowerCase()}`}>{row.status}</span></td>
                    <td>{row.detecting_vectors.join(', ') || '—'}</td>
                    <td className="muted">{row.search?.termination_reason ?? '—'}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
          {rows.length > 4000 && (
            <div className="card-body muted">
              Showing the first 4,000 of {count(rows.length)} matching faults. Narrow the filter to
              see the rest, or export the report for the complete table.
            </div>
          )}
        </div>
      )}

      {tab === 'vectors' && (
        <div className="card">
          <div className="card-head">
            <span>
              Test vectors — {count(report.vectors.length)} patterns,{' '}
              {count(report.circuit.primary_inputs)} bits each
            </span>
            <button
              className="btn small"
              onClick={() =>
                props.onSave(
                  report.vectors.map((v) => v.bits).join('\n') + '\n',
                  `${report.circuit.netlist.replace(/\.bench$/, '')}.vec`
                )
              }
            >
              Export .vec
            </button>
          </div>
          <div className="vector-list">
            {report.vectors.map((v) => (
              <div className="vector-row" key={v.id}>
                <span className="vid">{v.id}</span>
                <span className="bits">{v.bits}</span>
              </div>
            ))}
            {report.vectors.length === 0 && (
              <div className="card-body muted">This run produced no vectors.</div>
            )}
          </div>
        </div>
      )}

      {tab === 'raw' && (
        <div className="card">
          <div className="card-head">
            <span>Text report</span>
            <span style={{ display: 'flex', gap: 8 }}>
              <button
                className="btn small"
                onClick={() => props.onSave(props.text, 'report.txt')}
              >
                Save .txt
              </button>
              <button
                className="btn small"
                onClick={() =>
                  props.onSave(JSON.stringify(report, null, 2) + '\n', 'report.json')
                }
              >
                Save .json
              </button>
            </span>
          </div>
          <div className="card-body">
            <pre className="raw">{props.text}</pre>
          </div>
        </div>
      )}
    </>
  )
}

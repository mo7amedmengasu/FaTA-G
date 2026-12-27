// The report and configuration shapes are defined once, in the shared engine
// core, and mirror schema/fatag-report.schema.json. They are re-exported here
// as types only, so the renderer can import them without pulling any Node code
// into its bundle.
export type {
  Algorithm,
  Bucket,
  ReportJson,
  RunConfig,
  RunFailure,
  RunResult,
  RunSuccess,
  SimAlgorithm,
  ToolError
} from '@fatag/mcp/core'

export type { AgentEvent, AgentStatus, Attachment } from './agent/types'

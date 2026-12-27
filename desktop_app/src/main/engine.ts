import { app } from 'electron'
import { resolve } from 'path'
import { locateTool as coreLocate, runTool as coreRun } from '@fatag/mcp/core'
import type { RunConfig, RunResult } from './types'

/**
 * Electron-flavoured wrappers over the shared engine core. The spawn, argv and
 * diagnostic handling live in @fatag/mcp/core so the MCP server runs exactly the
 * same code path as the Run button; only the Electron-specific directories are
 * supplied here.
 */

function searchRoots(): string[] {
  return [resolve(app.getAppPath(), '..'), resolve(app.getAppPath(), '../..')]
}

export function locateTool(override?: string): string | null {
  return coreLocate({ override, roots: searchRoots() })
}

export function runTool(
  binary: string,
  netlist: string,
  config: RunConfig,
  vectors?: string
): Promise<RunResult> {
  return coreRun({ binary, netlist, config, vectors, scratchRoot: app.getPath('temp') })
}

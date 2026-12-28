/**
 * The pieces every agent test needs: where the repository is, how to build an
 * agent against the mock model, and how to report a result.
 *
 * These were copied into each test file. Four copies of the same agent setup
 * meant a change to AgentEnvironment had to be made four times, and the first
 * one forgotten was a test that silently stopped exercising what it claimed to.
 */
import { mkdtempSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { FatagAgent } from './agent-bundle.mjs'

export const REPO = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..')

/** A counter and a printer, so a file ends with one exit code. */
export function reporter() {
  let failures = 0
  return {
    check(ok, label, detail = '') {
      console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${label}${detail ? ' :: ' + detail : ''}`)
      if (!ok) failures += 1
    },
    done() {
      console.log(failures ? `\n${failures} check(s) FAILED` : '\nall checks passed')
      process.exit(failures ? 1 : 0)
    },
    get failures() {
      return failures
    }
  }
}

/**
 * An agent wired to a mock model, with its own empty workspace.
 *
 * `overrides` reach AgentEnvironment, so a test can point at a different
 * workspace or ask for a turn log without repeating the rest.
 */
export function makeAgent({ port, model = 'gpt-4o-mini', apiKey = 'mock-key', ...overrides } = {}) {
  return FatagAgent.create(
    { apiKey, model, baseUrl: `http://127.0.0.1:${port}/v1` },
    {
      serverEntry: join(REPO, 'ai_agent/dist/server/index.js'),
      binary: join(REPO, 'build/release/fata-g'),
      benchmarkRoots: [join(REPO, 'benchmarks')],
      workspaceRoot: mkdtempSync(join(tmpdir(), 'fatag-test-')),
      ...overrides
    }
  )
}

/** Runs one turn and sorts the events into the shapes tests ask about. */
export async function drive(agent, text, { attachments = [], signal } = {}) {
  const events = []
  for await (const event of agent.send(text, attachments, signal)) events.push(event)
  return {
    events,
    answer: events.filter((e) => e.type === 'token').map((e) => e.text).join(''),
    steps: events.filter((e) => e.type === 'tool'),
    done: events.filter((e) => e.type === 'tool' && e.status === 'done').map((e) => e.name),
    failed: events.filter((e) => e.type === 'tool' && e.status === 'failed'),
    errors: events.filter((e) => e.type === 'error')
  }
}

/**
 * Messages belonging to the turn the user started.
 *
 * The agent keeps one conversation, so a script that asks "have I called this
 * tool yet?" would see work from an earlier turn and skip what it has not
 * done. Every mock script needs this, and getting it wrong is subtle: the
 * script still runs, it just answers the wrong question.
 */
export function thisTurn(messages) {
  for (let i = messages.length - 1; i >= 0; i--)
    if (messages[i].role === 'user') return messages.slice(i)
  return messages
}

/** Message content arrives as a string or as a list of blocks. */
export function flatten(content) {
  if (typeof content === 'string') return content
  if (Array.isArray(content))
    return content.map((p) => (typeof p === 'string' ? p : String(p?.text ?? ''))).join('')
  return String(content ?? '')
}

/** The most recent tool result of the current turn, parsed. */
export function lastToolResult(messages) {
  const tools = thisTurn(messages).filter((m) => m.role === 'tool')
  if (!tools.length) return null
  try {
    return JSON.parse(tools[tools.length - 1].content)
  } catch {
    return null
  }
}

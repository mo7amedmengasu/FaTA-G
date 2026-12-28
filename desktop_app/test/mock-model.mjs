/**
 * A scripted OpenAI-compatible endpoint, so the agent loop can be driven
 * without a real model and without a key.
 *
 * A script is a list of steps. Each step is chosen by how many tool results the
 * conversation already carries, and is either a tool call or a final answer.
 * Steps are functions so a call can use a handle returned by an earlier one.
 *
 * Every response gets a fresh completion id. LangGraph's message reducer merges
 * by id, so a reused id silently overwrites the previous assistant message and
 * the agent loop ends after one tool round.
 */
import { createServer } from 'node:http'

export async function startMockModel(port) {
  const state = { script: [], requests: [], toolCallsSeen: [] }
  let completion = 0

  const server = createServer((req, res) => {
    let body = ''
    req.on('data', (c) => (body += c))
    req.on('end', async () => {
      const payload = JSON.parse(body || '{}')
      state.requests.push(payload)
      const messages = payload.messages ?? []
      // Only this turn's tool results. The agent keeps one checkpointer thread,
      // so earlier turns are still in the conversation; counting those would
      // shift the script and silently run the wrong step.
      let turnStart = 0
      for (let i = messages.length - 1; i >= 0; i--)
        if (messages[i].role === 'user') { turnStart = i; break }
      const results = messages
        .slice(turnStart)
        .filter((m) => m.role === 'tool')
        .map((m) => { try { return JSON.parse(m.content) } catch { return { raw: m.content } } })

      const id = `chatcmpl-${++completion}`
      const frame = (delta, finish = null) => `data: ${JSON.stringify({
        id, object: 'chat.completion.chunk', created: Date.now(), model: payload.model,
        choices: [{ index: 0, delta, finish_reason: finish }]
      })}\n\n`

      let step = typeof state.script === 'function'
        ? await state.script(results, messages)
        : state.script[results.length]
      if (typeof step === 'function') step = await step(results, messages)
      if (!step) step = { text: 'done' }
      const reported = step.usage

      res.writeHead(200, { 'Content-Type': 'text/event-stream' })
      res.write(frame({ role: 'assistant', content: '' }))
      if (step.tool) {
        state.toolCallsSeen.push({ name: step.tool, args: step.args })
        res.write(frame({
          tool_calls: [{ index: 0, id: `call_${completion}`, type: 'function',
                         function: { name: step.tool, arguments: JSON.stringify(step.args ?? {}) } }]
        }))
        res.write(frame({}, 'tool_calls'))
      } else {
        for (const word of String(step.text).split(' ')) res.write(frame({ content: word + ' ' }))
        res.write(frame({}, 'stop'))
      }
      // Usage arrives on a final chunk, the way the API sends it when asked.
      if (reported)
        res.write(`data: ${JSON.stringify({
          id, object: 'chat.completion.chunk', created: Date.now(), model: payload.model,
          choices: [], usage: reported
        })}\n\n`)
      res.write('data: [DONE]\n\n')
      res.end()
    })
  })

  await new Promise((r) => server.listen(port, r))
  return {
    /** The tool results of the most recent turn, parsed. */
    lastTurnResults() {
      const last = state.requests[state.requests.length - 1]
      if (!last) return []
      const messages = last.messages ?? []
      let start = 0
      for (let i = messages.length - 1; i >= 0; i--)
        if (messages[i].role === 'user') { start = i; break }
      return messages.slice(start).filter((m) => m.role === 'tool')
        .map((m) => { try { return JSON.parse(m.content) } catch { return { raw: m.content } } })
    },
    /** Load a script and forget anything recorded from the previous one. */
    use(script) { state.script = script; state.requests = []; state.toolCallsSeen = [] },
    get requests() { return state.requests },
    get toolCalls() { return state.toolCallsSeen },
    get settings() {
      const last = state.requests[state.requests.length - 1] ?? {}
      return { model: last.model, temperature: last.temperature }
    },
    close() { server.close() }
  }
}

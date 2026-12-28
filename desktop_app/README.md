# FaTA-G Studio

Desktop front end for the FaTA-G fault analysis and test pattern generation tool. Electron for the
shell, React for the interface; the analysis itself is the existing `fata-g` executable, which the
main process runs and whose JSON companion it reads.

## Running it

Node is installed through nvm and is not on the default `PATH`, so export it first:

```sh
export PATH="$HOME/.nvm/versions/node/v22.24.0/bin:$PATH"
cd ai_agent && npm install && cd ../desktop_app
npm install
npm run dev
```

`npm run build` produces the bundles under `out/`, and `npm start` previews that build.

The window needs a display. On a headless machine run it under `xvfb-run`.

## Finding the engine

On startup the main process looks for `fata-g` next to the application, then in the repository's
usual build directories (`build/release`, `build/linux-release`, `build/linux`). The path it chose
is shown in the header, because the repository keeps several build directories and only some are
kept current — running a stale binary silently produces stale results. Use **Locate** in the header
to point at a different one, or set `FATAG_BINARY` before launching.

Build the engine first if it is missing:

```sh
cmake --build --preset linux-release
```

## What the interface does

**ATPG mode** takes a `.bench` netlist, runs the generator, and reports circuit statistics, the
fault list, coverage, the detection table and the generated vectors. The vectors can be exported as
a `.vec` file.

**Fault simulation mode** additionally takes a vector file and reports which faults those vectors
detect, with the same statistics. The algorithm selector is disabled in this mode because no search
runs.

A netlist or vector file can be dropped anywhere in the window; the extension decides which it is.

### Configuration

Everything in the specification's command-line contract is exposed: mode, collapsing
(`equiv`/`none`/`dominance`/`both`), X-fill, seed, backtrack limit, time limit and fault dropping.
Beyond that: algorithm (PODEM, FAN, D-algorithm, SAT), the SAT fallback toggle, and the fault
simulator strategy.

Parser errors come back as the specification's own diagnostic — error code, line number and
message — rather than a generic failure. If a run stops on the time budget rather than the
backtrack limit, the warning the tool prints is surfaced too, because fault counts are only
reproducible across machines when that has not happened.

## The assistant panel

The right-hand panel is an agent that drives the real engine. Drop a `.bench` file onto it, or name
a bundled circuit, and ask it to generate test patterns; it runs `fata-g` and reports what actually
came back.

```
ChatPanel  --ipc-->  main process  --LangGraph-->  MCP client
                                                      |  stdio
                                              ai_agent MCP server
                                                      |  spawn
                                                   fata-g
```

The model reaches the engine only through the six tools the MCP server publishes. It gets no shell,
no filesystem path and no spawn of its own — see `../ai_agent/README.md` for the tool surface and
the guards around it. The agent cannot change what the main view shows either: the Run button and
the assistant are independent front doors to the same engine, so an answer in the chat never
rewrites the panel you are reading.

### Setting it up

The assistant needs an OpenAI API key. The simplest way is a `.env` file in the repository root:

```sh
cp .env.example .env
$EDITOR .env          # put the key in OPENAI_API_KEY
```

`.env` is listed in `.gitignore` and must never be committed. `OPENAI_MODEL` and
`OPENAI_BASE_URL` can be set there too; the base URL points the assistant at any
OpenAI-compatible endpoint. The file is read once at startup, so restart after editing it.

Alternatively, open **Settings** in the panel header and paste the key there. It is then encrypted
with the operating system's credential store (Electron `safeStorage`) and written to the
application's user-data directory; if the system has no secure store it is kept in memory for the
session only and never written in the clear.

Precedence is: a real environment variable, then `.env`, then the stored key. An empty or
placeholder value in `.env` is not treated as a key, so it falls through to the stored one rather
than replacing a working credential with a string that cannot authenticate. While `.env` does
supply a key it is the one in force and the Settings field is ignored, which the panel says.
`npm run test:env` checks those cases against the built application.

### What it will and will not say

The system prompt in `src/main/agent/prompt.ts` is built from the measured results in
`reports/all_benchmarks_atpg_comparison_optimized.md`, so the model's advice about algorithm choice
reflects the benchmarks rather than its own priors. It is instructed to quote only numbers that
appear in a tool result, and the tools return summaries rather than raw reports — a full c7552
report is about 704,000 tokens, so there is nothing to be gained by handing it over and a great
deal to be lost.

The assistant never computes anything. It chooses which tool to call; the C++ engine does the
analysis. That confines any model error to flag selection and prose.

## Layout

```
src/main/        Electron main process
  types.ts       Re-exports the report shapes from the shared engine core
  engine.ts      Electron adapter over @fatag/mcp/core (locate, run, diagnostics)
  index.ts       Window creation and the IPC surface
  agent/
    graph.ts     LangGraph agent, MCP client, event stream
    host.ts      Agent lifecycle, API-key storage, agent IPC
    prompt.ts    System prompt, grounded in the measured benchmark results
    types.ts     Event and status shapes shared with the renderer
src/preload/     contextBridge bridge; the renderer gets no direct filesystem or process access
src/renderer/    React interface
  components/    ConfigPanel, Results, ChatPanel
  lib/           Shared types and formatting
```

`npm run dev` and `npm run build` both run `npm run agent:build` first, which compiles the
`ai_agent` package the main process links against.

The renderer never touches the filesystem or spawns anything. Every capability is an explicit
function on the preload surface, and the window runs with `contextIsolation` on and
`nodeIntegration` off.

Report types mirror `schema/fatag-report.schema.json` in the repository root. That schema is
enforced against the tool's output by `scripts/check_report_json.py`, so the JSON this application
parses is a checked contract rather than an assumption about the output format.

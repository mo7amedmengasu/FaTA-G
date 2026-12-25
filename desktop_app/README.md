# FaTA-G Studio

Desktop front end for the FaTA-G fault analysis and test pattern generation tool. Electron for the
shell, React for the interface; the analysis itself is the existing `fata-g` executable, which the
main process runs and whose JSON companion it reads.

## Running it

Node is installed through nvm and is not on the default `PATH`, so export it first:

```sh
export PATH="$HOME/.nvm/versions/node/v22.24.0/bin:$PATH"
cd desktop_app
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

The right-hand panel is a working chat interface with no model behind it. Everything it needs
passes through one function:

```ts
export type Responder = (question: string, report: ReportJson | null) => Promise<string>
```

`ChatPanel` takes that as its optional `respond` prop and falls back to a placeholder that explains
it is not connected. To wire up a real backend, pass your own responder from `App.tsx`:

```tsx
<ChatPanel report={outcome?.report ?? null} respond={myResponder} />
```

The current report is handed to the responder on every call, so the model can be given the actual
coverage numbers as context. Nothing else in the component needs to change.

## Layout

```
src/main/        Electron main process
  types.ts       Report shapes, mirroring schema/fatag-report.schema.json
  engine.ts      Locates the executable, builds its arguments, parses diagnostics
  index.ts       Window creation and the IPC surface
src/preload/     contextBridge bridge; the renderer gets no direct filesystem or process access
src/renderer/    React interface
  components/    ConfigPanel, Results, ChatPanel
  lib/           Shared types and formatting
```

The renderer never touches the filesystem or spawns anything. Every capability is an explicit
function on the preload surface, and the window runs with `contextIsolation` on and
`nodeIntegration` off.

Report types mirror `schema/fatag-report.schema.json` in the repository root. That schema is
enforced against the tool's output by `scripts/check_report_json.py`, so the JSON this application
parses is a checked contract rather than an assumption about the output format.

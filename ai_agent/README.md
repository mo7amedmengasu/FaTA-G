# FaTA-G MCP server

A [Model Context Protocol](https://modelcontextprotocol.io) server that exposes the FaTA-G
fault-analysis and test-pattern-generation engine as a set of typed tools. It is used by the
assistant inside FaTA-G Studio, and it works with any MCP client (Claude Desktop, Cursor, and
others) on its own.

The package also holds the shared engine core (`src/core`), which the desktop application's main
process imports directly. The spawn, argument construction and diagnostic parsing therefore run
through exactly the same code whether a run is started from the Run button or by the assistant.

## Build

```bash
npm install
npm run build        # tsc -> dist/
npm run smoke        # end-to-end check against the real engine
```

The smoke test loads `c432`, generates patterns, queries the report, grades the resulting vectors
and confirms that four injection attempts are refused.

## Tools

| Tool | Purpose |
|---|---|
| `list_benchmarks` | Names of the bundled circuits. |
| `load_netlist` | Parse a netlist from a benchmark name or inline text; returns a handle. |
| `generate_patterns` | Run ATPG; returns a coverage summary, a report handle and a vector file. |
| `simulate_faults` | Grade an existing test set against the fault list. |
| `compare_algorithms` | Run several search algorithms on one circuit and tabulate the results. |
| `query_report` | Read one paginated slice of a previous run. |

Two resources, `fatag://report/text` and `fatag://report/vectors`, expose the most recent run's
full text report and pattern file.

### Why results are summaries

A full report is far too large for a model's context: c432 serialises to roughly 49,000 tokens and
c7552 to about 704,000. Every tool therefore returns a fixed-size summary — the c432 summary is
around 350 tokens — together with a handle. Bulk data stays on disk and is read back a page at a
time through `query_report`, or fetched as a resource.

### Safety

The model never supplies a filesystem path. `load_netlist` accepts a benchmark *name*, validated
against `^[A-Za-z0-9._-]+$` and resolved only inside the configured benchmark directories, or
netlist *text*, which is written into the workspace. Every later tool takes a handle resolved
through an in-process table, so a hallucinated handle is a lookup miss rather than a file read.
Arguments are validated and assembled into an argv array — nothing reaches a shell. Time and
backtrack budgets are clamped (120 s and 100,000 respectively) and a wall-clock kill switch stops
a wedged child.

## Configuration

| Variable | Meaning |
|---|---|
| `FATAG_BINARY` | Full path to the `fata-g` executable. Searched automatically if unset. |
| `FATAG_BENCHMARKS` | Colon-separated directories of `.bench` files. |
| `FATAG_WORKSPACE` | Where netlists, reports and vector files are kept. |

## Use from another MCP client

Build the engine and this package, then register the server. For Claude Desktop, add to
`claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "fatag": {
      "command": "node",
      "args": ["/absolute/path/to/FaTA-G/ai_agent/dist/server/index.js"],
      "env": {
        "FATAG_BINARY": "/absolute/path/to/FaTA-G/build/release/fata-g",
        "FATAG_BENCHMARKS": "/absolute/path/to/FaTA-G/benchmarks"
      }
    }
  }
}
```

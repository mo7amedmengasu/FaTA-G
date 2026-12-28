# FaTA-G

FaTA-G is a C++17 fault-analysis and test-pattern-generation tool for combinational ISCAS BENCH circuits. The target behavior is defined in `FaTA-G_spec_v2.pdf`. With the default settings it reaches 100% test coverage and 100% ATPG effectiveness with no aborted faults on every ISCAS'85 benchmark, meeting the Section 9.2 targets.

The engine is the project. Everything else here exists to use it, measure it, or
explain it.

| directory | what it is |
|---|---|
| `src/` | the engine: parser, circuit model, fault simulation, and the PODEM, FAN, D-algorithm and SAT searches |
| `benchmarks/` | the ISCAS-85 circuits |
| `scripts/` | measurement and schema-checking scripts |
| `reports/` | measurements produced by those scripts, with the analyses that cite them |
| `report/` | the written report (LaTeX) |
| `schema/` | the JSON report schema the engine's output is checked against |
| `ai_agent/` | an MCP server that exposes the engine as typed tools, usable by any MCP client |
| `desktop_app/` | a desktop interface (Electron + React) with an assistant that drives the engine through that server |
| `data/`, `experiments/` | 60 questions and the harness that compares two models on them |

Each of the last three has its own README with its own commands. Start with this
one: the rest assume a built engine.

## Build and run on Linux

Requirements: CMake 3.21 or newer, a C++17 compiler, and `make`. From the repository root:

```sh
cmake --preset linux && cmake --build --preset linux
```

For ATPG performance measurements, use the optimized build:

```sh
cmake --preset linux-release && cmake --build --preset linux-release -j 4
ctest --preset linux-release
```

Run ATPG with the specification's default PODEM, equivalence collapsing, random X-fill, seed 1, and 60-second CPU limit:

```sh
./build/linux/fata-g benchmarks/c17.bench
```

This writes `benchmarks/c17.bench.report.txt` and `benchmarks/c17.bench.report.json`. To run the D-cube or FAN strategy, or simulate supplied vectors:

```sh
./build/linux/fata-g benchmarks/c17.bench --algorithm d --out /tmp/c17-d.txt --json /tmp/c17-d.json
./build/linux/fata-g benchmarks/c17.bench --algorithm fan --out /tmp/c17-fan.txt --json /tmp/c17-fan.json
./build/linux/fata-g benchmarks/c17.bench --mode faultsim --vectors benchmarks/c17.vec --out /tmp/c17-fs.txt --json /tmp/c17-fs.json
```

The old direct logic simulation command remains available. Its vector has one `0`, `1`, or `X` per primary input in declaration order:

```sh
./build/linux/fata-g benchmarks/c17.bench 10100
```

Options include `--mode atpg|faultsim`, `--vectors`, `--out`, `--json`, `--collapse equiv|none|dominance|both`, `--fill random|zero`, `--seed`, `--backtrack-limit`, `--time-limit`, `--no-drop`, `--fault-order auto|original|output-first`, `--algorithm d|podem|fan|sat`, `--sat-fallback on|off`, and `--sim-algorithm serial|ppsf|sppf`. In faultsim mode, undetected faults are reported as aborted or unresolved; they are not proven undetectable.

Run the test suite with:

```sh
ctest --preset linux
```

The logic simulator test compares every file in `benchmarks/` against a CircuitGraph SAT reference. It checks all 32 c17 input vectors and eight deterministic vectors for each larger circuit. To create the reference environment on Linux:

```sh
python3.11 -m venv refrence_logic_simulator/logic-sim-env
refrence_logic_simulator/logic-sim-env/bin/python -m pip install circuitgraph==0.2.1 python-sat
```

The existing local environment is used automatically when present. If your reference Python is elsewhere, configure with `-DFATAG_REFERENCE_PYTHON=/path/to/python`.

The Linux preset uses CMake's Unix Makefiles generator and the system C++ compiler. The build directory is `build/linux`, separate from the Windows build directory. GCC 8 requires a separate `stdc++fs` link for the fault-generator test; CMake adds it automatically for that compiler version.

## Windows build

The existing MSYS2 MinGW-w64 preset remains available:

```sh
cmake --preset mingw64 && cmake --build --preset mingw64
ctest --preset mingw64
```

It expects MSYS2 at `C:/msys64` and Ninja installed. The VS Code default build task selects the Linux preset on Linux and the MinGW preset on Windows.

## Current code

- `src/parser`: scanner and BENCH parser with source locations and error codes.
- `src/circuit`: resolves nets, builds fanout, orders gates, and computes levels.
- `src/simulator`: two-valued and three-valued good-circuit simulation for the required gate types.
- `src/fault`: generates uncollapsed stem and fanout-branch SA0/SA1 fault sites, then optionally collapses them by structural equivalence, dominance, or both.
- `src/test`: unit and benchmark tests, including exhaustive c17 vectors and fault-site checks.

`FaultCollapser::collapse(circuit, faults, CollapseMode::Equivalence)` is the specification's required mode. `Dominance` and `Both` are optional extensions. `CollapseResult` retains original indices, equivalence representatives, dominance implications, and a mapping from every original fault to a retained fault. A dominated fault still needs independent ATPG fallback when its retained harder fault cannot be detected; collapsing alone does not determine fault status.

To cross-check the equivalence counts on every BENCH file against Atalanta, make sure the `atalanta` executable is on `PATH`, reconfigure, and run:

```sh
cmake --preset linux && cmake --build --preset linux
ctest --preset linux -R '^fault_collapser_atalanta$' -V
```

CMake registers this optional test only when it finds Atalanta. You can point it to a specific executable with `cmake --preset linux -DFATAG_ATALANTA_EXECUTABLE=/path/to/atalanta`. The comparison runs Atalanta in a temporary directory with random patterns and compaction disabled. It checks equivalence counts only: Atalanta's built-in fault list does not expose this project's separate dominance and combined modes.

The fault simulator is available as a C++ library through `src/simulator/fault/fault_simulator.hpp`. Construct `FaultSimulator` with `SimulationMode::Serial`, `SimulationMode::PPSF`, or `SimulationMode::SPPF`, then pass a circuit, fault list, and `std::vector<TestPattern>` to `simulate`. The result gives every detecting fault index per pattern, unique detected faults, undetected faults, and fault coverage. It does not drop faults or infer that an undetected fault is untestable.

All three strategies accept `0`, `1`, `x`, and `X`. Unfilled `X` is simulated conservatively: an output counts as a detection only when both good and faulty values are known and differ. The CLI's `--fill` option turns `X` bits into binary values before fault simulation.

`Serial` evaluates one fault per pattern and reuses each good-circuit response. `PPSF` evaluates up to 64 patterns per word for one fault. `SPPF` evaluates one good lane and up to 63 fault lanes per word for one pattern. The test suite compares their complete per-pattern detection tables on hand-built circuits, all 32 c17 vectors, all generated c17 faults, and reproducible samples from every larger BENCH file.

For a Release performance run, from the repository root:

```sh
cmake -S . -B build/bench -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build/bench --target fault_simulation_benchmark -j 4
./build/bench/fault_simulation_benchmark benchmarks build/bench/fault_simulation_benchmark.csv
```

The benchmark uses identical fault lists and patterns for all three algorithms, checks their detection tables before timing, performs one warm-up, and reports the median of five timed runs. Parsing, fault generation, and collapsing are outside the timed region. Pattern packing, fault-mask construction, and result extraction are inside it. The CSV contains time, speedup against serial, fault-pattern evaluations per second, and fault coverage.

Let `N` be the number of nets plus gate input pins, `F` the number of supplied faults, and `P` the number of patterns. Serial time is `O(PFN)`; PPSF time is `O(ceil(P/64)FN + PF)`; SPPF time is `O(P ceil(F/63)N + PF)`. All strategies may use `O(PF)` space for the complete detection table. SPPF additionally stores `O(ceil(F/63)N)` precomputed injection masks; serial and PPSF use `O(N)` working net values, aside from parsed patterns and fault metadata.

The ATPG search uses five-valued good/faulty implication. PODEM selects activation and propagation objectives, backtraces toward PIs, and explores both PI values. The classical D-algorithm search starts with an activation D-cube, propagates through compatible D-frontier gate covers, justifies assigned internal values through J-frontier singular covers, and restores the cube when a cover fails. It has no PI-enumeration fallback. Branch and PO-tap faults are represented by a virtual buffer during D search, leaving the source circuit unchanged. D search prioritizes propagation before justification, open X paths before blocked paths, and easier singular covers first. XOR/XNOR covers solve parity over distinct input nets, including repeated-pin cancellation. FAN (`src/atpg/fan/`) implements the published algorithm: bidirectional five-valued implication with conflict detection, a justification frontier, head-line decisions, X-path pruning, static dominator path sensitization, controllability estimates, and multiple backtrace. Values are asserted rather than derived, so a decision can land on an internal line; every assertion is intersected with what is already known and an empty intersection is a conflict, which is what lets a contradiction be found near the decision that caused it instead of at the bottom of the input tree. The free/head/bound classification is computed from circuit structure alone and is therefore only valid outside the fault's output cone: a free or head line inside the cone has to carry the fault effect, and because backtrace stops on such lines and a decision there asserts one value on both the good and the faulty side, it would rule out D and D-bar alike and report a testable fault as redundant. `FANStrategy::generate` reclassifies the cone of the current fault as bound before the search starts, which confines decisions to lines that may legitimately hold a single value. The effect is invisible on ISCAS'85, where fanout makes almost every internal line bound already, and shows up on fanout-free circuits; the `atpg` test covers them specifically.

Lines are classified in Fujiwara's sense: a line reachable from a fanout branch is bound, everything else is free, and a free line driving a bound one is a head line. The fanin cone of a free line is a fanout-free tree, so any value on it is justifiable from the primary inputs and that justification cannot conflict with anything outside the cone. The search therefore stops at head lines and justifies the free region once at the end, which keeps the entire fanout-free part of the circuit out of the decision tree. Outside the fault's output cone the good and faulty circuits are identical by construction, so only the cone carries two values -- and that is exactly the condition under which the free-line argument holds. A line inside the cone carries two values and may have to hold D or D-bar, so the classification is narrowed per fault before the search begins and the cone is treated as bound regardless of what the structural pass concluded.

The D-frontier and the justification frontier are maintained as append-only candidate pools that each read filters into an exact view. Both pools are rewound by the same mark that rewinds the value trail: a gate dropped from a frontier during a deeper decision has to be able to rejoin it after the backtrack, and treating the pools as caches that are only ever pruned silently turns a detectable fault into a false redundancy claim.

Still absent against Atalanta: dynamic unique-path sensitization and static learning. PODEM uses a separate forward-only incremental implication engine (`src/atpg/incremental_implication.hpp`): forward values are kept in place, each primary-input decision records only the nets it changed on a trail, and undoing a decision costs what that decision altered rather than a full re-simulation.

Both searches backtrack on the two standard PODEM conditions: once the fault site holds a value, an empty D-frontier, or a D-frontier with no all-X path left to any output, means the effect cannot reach an output no matter what the remaining inputs are. Without those cutoffs the search enumerates primary inputs past branches that are already dead, which is what previously left faults aborted on every benchmark larger than c17.

A fault the structural search abandons on its backtrack limit is undecided, not classified. `--sat-fallback on` (the default) hands it to the complete SAT engine in `src/atpg/sat`: a Tseitin encoding of the single-fault miter -- the good circuit beside a faulty copy of the fault's output cone, asserting a difference at some primary output -- solved by a small CDCL solver with two-watched-literal propagation, first-UIP learning, and Luby restarts. A satisfying assignment is a test pattern; unsatisfiability is a complete redundancy proof. `--algorithm sat` uses that engine on its own for every fault. Both verdicts are checked against exhaustive simulation on every fault of roughly 150 small circuits in the `atpg` test. Every generated pattern is checked with the independent fault simulator. Fault dropping simulates each new pattern against the remaining faults; deterministic compaction then preserves the detected set and rebuilds the final detection table. The automatic fault order schedules D-algorithm faults nearest to an output first, while PODEM and FAN keep the original fault order. `--fault-order` overrides this choice; `--no-drop` uses original order for independent per-fault diagnostics.

Each JSON detection-table row now includes a `search` object with the per-fault status, decision and backtrack counts, termination reason, D/J frontier choice counts, and a bounded cover trace. Aborted searches retain the most recent 2048 choices. `trace_truncated` marks omitted choices, including the normal reduction of detected searches to their last 32 choices. Use `--no-drop` to run each fault directly and retain its full bounded trace even when the fault is detected. The text report lists aborted-fault diagnostics in Appendix B.

### JSON companion schema

Section 8.4 says the official schema lives in the course repository. That repository was not
supplied, so the format FaTA-G emits is defined by
[schema/fatag-report.schema.json](schema/fatag-report.schema.json) instead. It is derived from the
section 8.2 text report rather than invented separately: **every data line of the text report has
exactly one counterpart in the JSON**, and the schema records which, in the `x-report-key`
annotation on each property.

`scripts/check_report_json.py` reads those annotations and enforces the correspondence, so the two
reports cannot drift apart. It checks three things: the JSON validates against the schema; every
section 8.2 line has the value the schema says it should have in the JSON; and the section 8.3
consistency rules hold. Three ctest cases run it (`report_schema`, `report_schema_collapse_none`,
`report_schema_sat`), and it passes on all eleven benchmarks and on every option combination
(`--collapse none|dominance|both`, `--no-drop`, `--fill zero`, each `--algorithm`,
`--sat-fallback off`, `--mode faultsim`). Run it by hand with:

```sh
python3 scripts/check_report_json.py build/release/fata-g benchmarks/c17.bench
```

Field names are the section 8.2 keys, lowercased and section-qualified:

| Text report line | JSON path |
| --- | --- |
| `Primary inputs`, `Primary outputs`, `Gates`, `Nets`, `Lines` | `circuit.primary_inputs`, `.primary_outputs`, `.gates`, `.nets`, `.lines` |
| `Gate types` | `circuit.gate_types` (object keyed by gate name) |
| `Levels (max depth)` | `circuit.levels_max_depth` |
| `Uncollapsed faults` / `SA0` / `SA1` | `faults.uncollapsed`, `.uncollapsed_sa0`, `.uncollapsed_sa1` |
| `Collapsed faults` / `SA0` / `SA1` | `faults.collapsed`, `.collapsed_sa0`, `.collapsed_sa1` |
| `Collapsing method`, `Evaluated list` | `faults.collapsing_method`, `.evaluated_list` |
| `Algorithm`, `Seed`, `Backtrack limit`, `Time limit (s)` | `atpg.algorithm`, `.seed`, `.backtrack_limit`, `.time_limit_seconds` |
| `Patterns (before/after compaction)` | `atpg.patterns_before_compaction`, `.patterns_after_compaction` |
| `Faults detected`, `Undetectable`, `Aborted`, `CPU time (s)` | `atpg.detected`, `.undetectable`, `.aborted`, `.cpu_seconds` |
| `Fault coverage (FC)` / `Test coverage (TC)` / `ATPG effectiveness (AE)` | `coverage.fc`, `.tc`, `.ae` |
| `SA0 fault coverage`, `SA1 fault coverage` | `coverage.sa0`, `coverage.sa1` |
| `Coverage by driver type`, `Coverage by level` | `coverage.by_driver_type`, `.by_level` |
| Section 5 rows | `detection_table[]` |
| `APPENDIX A` rows | `vectors[]` |

Percentages are numbers already rounded to two decimals half-up; `null` is the text report's `N/A`.
`atpg.fault_order`, `atpg.decisions`, `atpg.backtracks`, `atpg.budget_exhausted` and the per-fault
`search` object are extensions with no section 8.2 line. If the official schema does turn up, the
field names are confined to `src/report/json_reporter.cpp` and the schema file.

The content is therefore complete and self-consistent against section 8.2; what remains unverified
is only whether the grader's field *names* match these.

To compare with Atalanta and compare the three ATPG strategies:

```sh
python3 scripts/compare_atpg_atalanta.py build/linux/fata-g /home/mohamed/.local/bin/atalanta benchmarks/c17.bench benchmarks/c432.bench
python3 scripts/compare_atpg_atalanta.py build/linux/fata-g /home/mohamed/.local/bin/atalanta benchmarks/c17.bench benchmarks/c432.bench --algorithm d
python3 scripts/compare_atpg_atalanta.py build/linux/fata-g /home/mohamed/.local/bin/atalanta benchmarks/c17.bench benchmarks/c432.bench --algorithm fan
python3 scripts/compare_atpg_algorithms.py build/linux/fata-g benchmarks/c17.bench benchmarks/c432.bench benchmarks/c499.bench benchmarks/c880.bench benchmarks/c1908.bench
python3 scripts/compare_all_atpg_atalanta.py build/linux-release/fata-g /home/mohamed/.local/bin/atalanta benchmarks --output reports/all_benchmarks_atpg_comparison_optimized
```

The all-benchmark comparison reports fault coverage (FC), test coverage (TC), and ATPG effectiveness (AE) from detected, proven undetectable, and aborted counts. It resumes completed runs by default; add `--rerun` to measure every circuit again.

The Atalanta script also extracts its generated vectors and fault-simulates them with FaTA-G. Atalanta uses FAN, so vector IDs and exact patterns need not match. See `reports/c432.d.diagnosis.md` for the F402, F404, and F472 comparison against Atalanta witnesses.

### Reproducibility

Every reported line is deterministic for a fixed `--seed` except `CPU time (s)`, which measures the run and therefore varies between machines. Section 8.1 of the specification requires deterministic lines while Section 8.2 mandates this one, so a report comparison should ignore `CPU time (s)` the same way it ignores `Date`.

The backtrack limit is the primary effort control and `--time-limit` is a safety net, as Section 9.3 requires. If the time budget does stop a run, the fault counts depend on machine speed; the tool then writes a warning to stderr and sets `atpg.budget_exhausted` in the JSON. On the ISCAS'85 set with default settings that never fires -- the slowest circuit finishes in a few seconds.

The optimized comparison and before/after summary are in [reports/all_benchmarks_atpg_comparison_optimized.md](reports/all_benchmarks_atpg_comparison_optimized.md) and [reports/atpg_optimization_results.md](reports/atpg_optimization_results.md).

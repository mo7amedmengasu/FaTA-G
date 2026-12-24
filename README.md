# FaTA-G

FaTA-G is a C++17 work in progress for combinational ISCAS BENCH circuits. The target behavior is defined in `FaTA-G_spec_v2.pdf`. The executable now generates ATPG and fault simulation reports, but the ATPG coverage targets in Section 9.2 are not yet met on every benchmark.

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

Options include `--mode atpg|faultsim`, `--vectors`, `--out`, `--json`, `--collapse equiv|none|dominance|both`, `--fill random|zero`, `--seed`, `--backtrack-limit`, `--time-limit`, `--no-drop`, `--fault-order auto|original|output-first`, `--algorithm d|podem|fan`, and `--sim-algorithm serial|ppsf|sppf`. In faultsim mode, undetected faults are reported as aborted or unresolved; they are not proven undetectable.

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

The ATPG search uses five-valued good/faulty implication. PODEM selects activation and propagation objectives, backtraces toward PIs, and explores both PI values. The classical D-algorithm search starts with an activation D-cube, propagates through compatible D-frontier gate covers, justifies assigned internal values through J-frontier singular covers, and restores the cube when a cover fails. It has no PI-enumeration fallback. Branch and PO-tap faults are represented by a virtual buffer during D search, leaving the source circuit unchanged. D search prioritizes propagation before justification, open X paths before blocked paths, and easier singular covers first. XOR/XNOR covers solve parity over distinct input nets, including repeated-pin cancellation. FAN uses event-driven, reversible five-valued implication, X-path and output-distance ordering, static dominator path sensitization, controllability estimates, and multiple backtrace that combines objectives at PIs. This is a compact FAN implementation inspired by the local Atalanta reference; it does not include Atalanta's internal-value decisions, backward implication, dynamic dominators, or learning. FAN searches both PI values and exhausts remaining PIs before declaring a fault redundant. Every generated pattern is checked with the independent fault simulator. Fault dropping simulates each new pattern against the remaining faults; deterministic compaction then preserves the detected set and rebuilds the final detection table. The automatic fault order schedules D-algorithm faults nearest to an output first, while PODEM and FAN keep the original fault order. `--fault-order` overrides this choice; `--no-drop` uses original order for independent per-fault diagnostics.

Each JSON detection-table row now includes a `search` object with the per-fault status, decision and backtrack counts, termination reason, D/J frontier choice counts, and a bounded cover trace. Aborted searches retain the most recent 2048 choices. `trace_truncated` marks omitted choices, including the normal reduction of detected searches to their last 32 choices. Use `--no-drop` to run each fault directly and retain its full bounded trace even when the fault is detected. The text report lists aborted-fault diagnostics in Appendix B.

The JSON format is provisional. The project specification says the official schema is in a course repository, but that repository and schema were not supplied and could not be located by name. The JSON has the required six top-level keys and is checked for syntax and consistency; exact grader schema compatibility is unverified.

To compare with Atalanta and compare the three ATPG strategies:

```sh
python3 scripts/compare_atpg_atalanta.py build/linux/fata-g /home/mohamed/.local/bin/atalanta benchmarks/c17.bench benchmarks/c432.bench
python3 scripts/compare_atpg_atalanta.py build/linux/fata-g /home/mohamed/.local/bin/atalanta benchmarks/c17.bench benchmarks/c432.bench --algorithm d
python3 scripts/compare_atpg_atalanta.py build/linux/fata-g /home/mohamed/.local/bin/atalanta benchmarks/c17.bench benchmarks/c432.bench --algorithm fan
python3 scripts/compare_atpg_algorithms.py build/linux/fata-g benchmarks/c17.bench benchmarks/c432.bench benchmarks/c499.bench benchmarks/c880.bench benchmarks/c1908.bench
python3 scripts/compare_all_atpg_atalanta.py build/linux-release/fata-g /home/mohamed/.local/bin/atalanta benchmarks --output reports/all_benchmarks_atpg_comparison_optimized
```

The Atalanta script also extracts its generated vectors and fault-simulates them with FaTA-G. Atalanta uses FAN, so vector IDs and exact patterns need not match. With the revised D search, c17 detects all 22 collapsed faults and c432 detects 520 of 524 (99.24%), meeting the c432 Section 9.2 TC and AE targets. Atalanta reports 99.237% on c432. The remaining four faults are aborted rather than proven redundant. See `reports/c432.d.diagnosis.md` for the F402, F404, and F472 comparison against Atalanta witnesses. Other benchmark targets and redundancy classification still need verification; current tests do not establish full specification compliance.

The optimized comparison and before/after summary are in [reports/all_benchmarks_atpg_comparison_optimized.md](reports/all_benchmarks_atpg_comparison_optimized.md) and [reports/atpg_optimization_results.md](reports/atpg_optimization_results.md).

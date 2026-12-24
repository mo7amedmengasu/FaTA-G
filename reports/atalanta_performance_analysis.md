# Why Atalanta is usually faster and reaches higher coverage

This report records the original baseline and the changes it motivated. The
current optimized comparison is in
[all_benchmarks_atpg_comparison_optimized.md](all_benchmarks_atpg_comparison_optimized.md).
Release builds, incremental fault dropping, output-first D scheduling, and
event-driven forward implication in FAN have since been implemented. The
code references and measurements below describe the earlier version.

This analysis uses the cloned `Atalanta/` source. Its `fan.cpp`, `atalanta.cpp`,
and `ppsfp.cpp` match the installed source files byte for byte. The measured
comparison is [all_benchmarks_atpg_comparison.md](all_benchmarks_atpg_comparison.md).
The comparison uses Atalanta `-r 0 -N -b 1000 -B 0 -s 1` and FaTA-G's default
60-second total ATPG budget and 1000 backtracks per fault.

## What the measurements say

| Circuit | FaTA-G FAN FC | Atalanta FC | FaTA-G FAN backtracks | Atalanta backtracks |
|---|---:|---:|---:|---:|
| c1908 | 96.38% | 99.521% | 90,587 | 1,124 |
| c432 | 96.18% | 99.237% | 24,001 | 3,022 |
| c499 | 98.94% | 98.945% | 8,004 | 221 |

The tools may count individual backtracks differently, but the large gaps
support a search-order and implication problem. Atalanta also proves redundant
faults that FaTA-G leaves aborted: on c499 it proves 8 and aborts 0, while
FaTA-G FAN proves 0 and aborts 8. Atalanta does not win every FC comparison:
FaTA-G FAN detects 99.51% on c6288 versus Atalanta's 99.380%, but Atalanta's
ATPG effectiveness remains higher because it proves 34 redundant faults.

An independent Release build experiment shows how much compilation matters:

| Circuit and strategy | Existing `build/linux` CPU s | Release `-O3` CPU s | FC in both |
|---|---:|---:|---:|
| c1355 PODEM | 12.14 | 1.50 | 98.60% |
| c1908 FAN | 53.18 | 6.59 | 96.38% |
| c432 D | 1.11 | 0.15 | 99.24% |
| c499 FAN | 2.24 | 0.27 | 98.94% |

These are each tool's internal FaTA-G CPU readings, with the same input and
strategy. `build/linux/CMakeCache.txt` has an empty `CMAKE_BUILD_TYPE`, so that
build has no optimization flags. `Atalanta/makefile` uses `-O`. A Release build
removes much of the time gap, but not the coverage gap.

## Causes in the code

1. **Atalanta does less search per fault.** `Atalanta/fan.cpp` uses internal
   line assignments, backward and forward implication, HEAD/BOUND/FREE line
   types, fanout objective merging, X-path pruning, and unique-path
   sensitization. `Atalanta/io.cpp` precomputes fanout dominators and paths,
   including reconvergent fanout. FaTA-G's compact
   `src/atpg/strategies/fan_strategy.cpp` works mainly through PI-cube choices,
   has no internal decision trail or backward implication, and follows a
   unique path only when a net has exactly one fanout. It consequently burns
   more backtracks and proves less redundancy.

2. **FaTA-G recomputes the entire circuit for each PI decision.**
   `src/atpg/implication.cpp` creates a fresh `ImplicationState` and visits
   every gate in topological order on every search node. It also allocates an
   input vector for each gate evaluation. Atalanta's `fan.cpp` schedules only
   changed gates by level and restores assignments through a decision trail.
   Its `initNetAndFreach()` also identifies the fault-reachable cone.

3. **FaTA-G repeats fault simulation over all earlier vectors.** After every
   new ATPG vector, `src/atpg/atpg_engine.cpp` calls the fault simulator with
   *all* evaluated faults and the *entire* growing vector list. With 74
   generated vectors on c432 D, those calls revisit 1 + ... + 74 = 2,775
   vector positions before the final simulations. Atalanta's `testgen()` calls
   `tgen_sim()` for the current pattern and drops detected faults from its
   active list. Its default FSIM uses event propagation and fanout-free-region
   and dominator information (`Atalanta/ppsfp.cpp`). FaTA-G's default SPPF
   packs 63 fault lanes per word, but that packing does not offset repeated
   full-history simulation.

4. **The D and PODEM implementations have additional search cost.** The D
   strategy copies the whole circuit when normalizing each fault, copies a
   search state for candidate covers, and explores many good/faulty cover
   combinations. PODEM's backtrace picks the first available input and falls
   back to PI enumeration when it has no objective. On c1908, a 2-second
   Release diagnostic tried multiple early D faults and the first five each
   hit 1000 backtracks; repeated aborts in ascending fault order used the
   total budget without detecting a fault. Atalanta's `testgen()` selects
   faults in reverse list order, so its fault dropping follows a different
   path through the list.

5. **The benchmark settings are not identical.** The comparison disables
   Atalanta's random-pattern phase, second FAN phase (`-B 0`), and pattern
   compaction (`-N`). Learning (`-L`) and HOPE fault simulation (`-H`) are also
   off. These features cannot explain Atalanta's measured advantage here.
   Atalanta has no 60-second total ATPG cap in this run. Atalanta's default
   X-fill is zero; FaTA-G's is random. Matching FaTA-G's c432 D X-fill to zero
   changed its generated pattern count from 74 to 100, but FC remained 99.24%.
   FaTA-G always compacts at the end and builds a detailed JSON detection
   table, which adds work but preserves the detected set.

6. **Atalanta's printed Linux CPU time is inaccurate on this machine.**
   `Atalanta/io.cpp::getTime()` divides `times()` ticks by 60, while
   `getconf CLK_TCK` returns 100 here. It also rounds short runs to zero.
   The comparison table uses external user + system process CPU time, measured
   by the same method for both tools. Its CSV retains both tools' own reported
   CPU times for inspection.

## Best next changes

1. Benchmark FaTA-G in Release mode and state the X-fill, total-time, and
   per-fault backtrack settings with every comparison.
2. Make fault dropping incremental: simulate only the newly generated vector
   against active faults, retain detection rows for final reporting, and run
   compaction once at the end.
3. Give FAN a reversible internal assignment trail with event-driven forward
   and backward implication. Add static dominators and fanout-head objectives
   before considering Atalanta's optional dynamic phase.
4. Order faults by estimated difficulty or expected fault dropping benefit,
   and avoid spending the global budget on a long prefix of aborting faults.
5. Re-run the same all-benchmark table after each change; compare FC, fault
   efficiency, backtracks, and process CPU separately.

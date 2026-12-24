# ATPG optimization results

The complete per-benchmark FC, TC, AE, and process CPU tables are in
[all_benchmarks_atpg_comparison_optimized.md](all_benchmarks_atpg_comparison_optimized.md).
The [earlier comparison](all_benchmarks_atpg_comparison.md) used the unoptimized
Linux build and the earlier ATPG implementation. These before/after numbers
therefore measure the combined effect of compiling in Release mode and the
code changes, not the isolated contribution of any one change.

The changes are incremental fault dropping, output-distance fault ordering for
the D strategy, event-driven reversible forward implication in FAN, and static
dominator path objectives in FAN. PODEM and FAN retain the original fault order
by default. The new `linux-release` CMake preset builds and tests the optimized
binary.

| Strategy | Detected faults before/after | Weighted FC before/after | Weighted TC before/after | Weighted AE before/after | Total process CPU s before/after |
|---|---:|---:|---:|---:|---:|
| D | 21,799 / 29,865 | 67.04% / 91.84% | 67.04% / 91.88% | 67.05% / 91.88% | 451.54 / 286.74 |
| PODEM | 28,906 / 31,644 | 88.89% / 97.31% | 88.89% / 97.31% | 88.89% / 97.31% | 369.06 / 157.56 |
| FAN | 28,912 / 31,209 | 88.91% / 95.97% | 88.91% / 95.97% | 88.91% / 95.97% | 407.64 / 9.25 |
| Atalanta | 31,989 / 31,989 | 98.37% / 98.37% | 99.67% / 99.67% | 99.67% / 99.67% | 2.98 / 2.78 |

Each run covers the same 32,518 collapsed faults across 11 ISCAS'85 BENCH
circuits. Weighted FC, TC, and AE use the specification's formulas after
summing detected, proven undetectable, and aborted faults across circuits.
Percentages use two decimal half-up rounding. CPU is external user plus system process time, summed over circuits;
Atalanta's printed Linux timer is inaccurate on this host. All runs use a
1000-backtrack limit per fault. FaTA-G has a 60-second ATPG CPU budget per
circuit, random X-fill, and seed 1. Atalanta's random phase, second FAN phase,
and pattern compaction are disabled in this comparison. Atalanta has no matching
total CPU limit.

The D strategy improved particularly on c1908 (0.00% to 93.61%), c3540
(43.09% to 91.60%), and c7552 (41.22% to 85.67%). FAN gained on c2670
(84.93% to 92.61%), c3540 (68.26% to 89.47%), and c7552 (80.38% to
95.67%). FAN's coverage decreased on c1355 (95.36% to 95.11%), c1908
(96.38% to 95.69%), and c6288 (99.51% to 99.38%). D decreased on c880
(96.92% to 96.50%).

FAN is now much closer in run time, but it still detects 780 fewer faults than
Atalanta over this set and proves none of the faults Atalanta classifies as
redundant. The compact FAN search still lacks Atalanta's internal-value
decisions, backward implication, dynamic dominators, and learning; the
remaining AE gap should not be described as solved. D on c6288 and c7552
reached the 60-second CPU cutoff, so their detected counts can vary between
runs as available CPU time changes.

Reproduce the optimized comparison from the repository root:

```sh
cmake --preset linux-release
cmake --build --preset linux-release -j 4
ctest --preset linux-release
python3 scripts/compare_all_atpg_atalanta.py build/linux-release/fata-g /home/mohamed/.local/bin/atalanta benchmarks --output reports/all_benchmarks_atpg_comparison_optimized
```

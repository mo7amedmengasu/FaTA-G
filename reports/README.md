# Measurements

Results produced by the tool, kept because they are referenced from the write-up
or from a test. Everything here is regenerable; see the command at the top of
each analysis.

| file | what it is |
|---|---|
| `all_benchmarks_atpg_comparison.md` / `.csv` / `.json` | FaTA-G against Atalanta on every ISCAS-85 circuit, four algorithms |
| `all_benchmarks_atpg_comparison_optimized.*` | the same after the search optimisations |
| `atpg_atalanta_two_configurations.*` | structural search only, and best configuration against best, five runs each |
| `atalanta_performance_analysis.md` | where Atalanta is faster, and why |
| `atpg_optimization_results.md` | what each optimisation changed |
| `c432.d.diagnosis.md` | why three c432 faults hit the backtrack limit under the D-algorithm |
| `c17.report.txt` / `.json` | a small reference report, used by `scripts/test_atpg_reporting.py` and the write-up |

Per-run engine dumps are not kept: they are large, they are outputs rather than
findings, and any of them can be reproduced in seconds from the command in the
analysis that cites it.

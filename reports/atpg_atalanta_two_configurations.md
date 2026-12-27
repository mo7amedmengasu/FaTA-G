# FaTA-G versus Atalanta: two configurations

D = detected, U = proven undetectable, A = aborted, T = D + U + A. FC = D / T; TC = D / (T - U); AE = (D + U) / T. All percentages use two decimal half-up rounding; a zero denominator is N/A.

Column headings name the whole configuration. A FaTA-G column labelled "FAN" alone would be misleading: the same search reports very different undetectable and aborted counts depending on whether the SAT fallback is behind it, and the same holds for Atalanta with and without its second FAN phase.

Both tools are fixed to a 1000-backtrack limit, seed 1 and zero X-fill, with Atalanta's random-pattern phase (-r 0) and test-pattern compaction (-N) disabled. FaTA-G is given a 60-second ATPG CPU budget per run; final simulation, compaction and reporting can take additional time. Every configuration was run 5 times on the same machine from the same release build. CPU columns are the median whole-process user + system CPU time from one external timer applied identically to both tools; the CSV also carries the minimum, the maximum and each tool's internally reported CPU time.

Full command lines for every measurement are recorded in the JSON companion, under each benchmark's tool entry.

## A. Structural search only

FaTA-G with the SAT fallback off, against Atalanta with its second FAN phase off (-B 0). Neither tool has a complete procedure behind its structural search, so faults abandoned on the backtrack limit are reported as aborted by both.

PODEM, no SAT fallback:

```
/home/mohamed/FaTA-G/FaTA-G/build/release/fata-g /home/mohamed/FaTA-G/FaTA-G/benchmarks/c1355.bench --algorithm podem --sat-fallback off --fill zero --seed 1 --backtrack-limit 1000 --time-limit 60 --out /tmp/fatag-compare-structural-c1355-76rxnx5x/podem-off.txt --json /tmp/fatag-compare-structural-c1355-76rxnx5x/podem-off.json
```

FAN, no SAT fallback:

```
/home/mohamed/FaTA-G/FaTA-G/build/release/fata-g /home/mohamed/FaTA-G/FaTA-G/benchmarks/c1355.bench --algorithm fan --sat-fallback off --fill zero --seed 1 --backtrack-limit 1000 --time-limit 60 --out /tmp/fatag-compare-structural-c1355-76rxnx5x/fan-off.txt --json /tmp/fatag-compare-structural-c1355-76rxnx5x/fan-off.json
```

Atalanta -b 1000 -B 0:

```
/home/mohamed/FaTA-G/FaTA-G/Atalanta/atalanta -r 0 -N -s 1 -b 1000 -B 0 -t /tmp/fatag-compare-structural-c1355-76rxnx5x/atalanta.test /home/mohamed/FaTA-G/FaTA-G/benchmarks/c1355.bench
```

### PODEM, no SAT fallback versus Atalanta -b 1000 -B 0

| Benchmark | Faults FaTA-G/Atalanta | PODEM, no SAT fallback D/U/A | Atalanta -b 1000 -B 0 D/U/A | PODEM, no SAT fallback FC | Atalanta -b 1000 -B 0 FC | PODEM, no SAT fallback TC | Atalanta -b 1000 -B 0 TC | PODEM, no SAT fallback AE | Atalanta -b 1000 -B 0 AE | PODEM, no SAT fallback CPU s | Atalanta -b 1000 -B 0 CPU s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| c1355 | 1574/1574 | 1566/0/8 | 1566/8/0 | 99.49% | 99.49% | 99.49% | 100.00% | 99.49% | 100.00% | 0.050 | 0.010 |
| c17 | 22/22 | 22/0/0 | 22/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.001 | 0.002 |
| c1908 | 1879/1879 | 1870/6/3 | 1870/9/0 | 99.52% | 99.52% | 99.84% | 100.00% | 99.84% | 100.00% | 0.072 | 0.046 |
| c2670 | 2747/2747 | 2618/64/65 | 2630/90/27 | 95.30% | 95.74% | 97.58% | 98.98% | 97.63% | 99.02% | 0.418 | 0.391 |
| c3540 | 3428/3428 | 3264/83/81 | 3291/137/0 | 95.22% | 96.00% | 97.58% | 100.00% | 97.64% | 100.00% | 0.962 | 0.037 |
| c432 | 524/524 | 515/0/9 | 520/1/3 | 98.28% | 99.24% | 98.28% | 99.43% | 98.28% | 99.43% | 0.022 | 0.010 |
| c499 | 758/758 | 750/0/8 | 750/8/0 | 98.94% | 98.94% | 98.94% | 100.00% | 98.94% | 100.00% | 0.026 | 0.005 |
| c5315 | 5350/5350 | 5286/53/11 | 5291/59/0 | 98.80% | 98.90% | 99.79% | 100.00% | 99.79% | 100.00% | 0.942 | 0.063 |
| c6288 | 7744/7744 | 7702/32/10 | 7696/34/14 | 99.46% | 99.38% | 99.87% | 99.82% | 99.87% | 99.82% | 0.434 | 0.359 |
| c7552 | 7550/7550 | 7366/62/122 | 7411/77/62 | 97.56% | 98.16% | 98.37% | 99.17% | 98.38% | 99.18% | 1.894 | 1.909 |
| c880 | 942/942 | 942/0/0 | 942/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.030 | 0.006 |

### FAN, no SAT fallback versus Atalanta -b 1000 -B 0

| Benchmark | Faults FaTA-G/Atalanta | FAN, no SAT fallback D/U/A | Atalanta -b 1000 -B 0 D/U/A | FAN, no SAT fallback FC | Atalanta -b 1000 -B 0 FC | FAN, no SAT fallback TC | Atalanta -b 1000 -B 0 TC | FAN, no SAT fallback AE | Atalanta -b 1000 -B 0 AE | FAN, no SAT fallback CPU s | Atalanta -b 1000 -B 0 CPU s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| c1355 | 1574/1574 | 1566/0/8 | 1566/8/0 | 99.49% | 99.49% | 99.49% | 100.00% | 99.49% | 100.00% | 0.073 | 0.010 |
| c17 | 22/22 | 22/0/0 | 22/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.001 | 0.002 |
| c1908 | 1879/1879 | 1870/6/3 | 1870/9/0 | 99.52% | 99.52% | 99.84% | 100.00% | 99.84% | 100.00% | 0.075 | 0.046 |
| c2670 | 2747/2747 | 2630/53/64 | 2630/90/27 | 95.74% | 95.74% | 97.62% | 98.98% | 97.67% | 99.02% | 0.519 | 0.391 |
| c3540 | 3428/3428 | 3289/106/33 | 3291/137/0 | 95.95% | 96.00% | 99.01% | 100.00% | 99.04% | 100.00% | 0.568 | 0.037 |
| c432 | 524/524 | 520/0/4 | 520/1/3 | 99.24% | 99.24% | 99.24% | 99.43% | 99.24% | 99.43% | 0.019 | 0.010 |
| c499 | 758/758 | 750/0/8 | 750/8/0 | 98.94% | 98.94% | 98.94% | 100.00% | 98.94% | 100.00% | 0.039 | 0.005 |
| c5315 | 5350/5350 | 5290/53/7 | 5291/59/0 | 98.88% | 98.90% | 99.87% | 100.00% | 99.87% | 100.00% | 0.834 | 0.063 |
| c6288 | 7744/7744 | 7698/34/12 | 7696/34/14 | 99.41% | 99.38% | 99.84% | 99.82% | 99.85% | 99.82% | 2.596 | 0.359 |
| c7552 | 7550/7550 | 7417/52/81 | 7411/77/62 | 98.24% | 98.16% | 98.92% | 99.17% | 98.93% | 99.18% | 1.429 | 1.909 |
| c880 | 942/942 | 942/0/0 | 942/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.025 | 0.006 |

## B. Best against best

FaTA-G with the SAT fallback on, against Atalanta with its second FAN phase and static learning on (-B 1000 -L). Each tool is run as it is meant to be used, so this compares complete configurations rather than one search against another.

PODEM + SAT:

```
/home/mohamed/FaTA-G/FaTA-G/build/release/fata-g /home/mohamed/FaTA-G/FaTA-G/benchmarks/c1355.bench --algorithm podem --sat-fallback on --fill zero --seed 1 --backtrack-limit 1000 --time-limit 60 --out /tmp/fatag-compare-best-c1355-isbggui0/podem-on.txt --json /tmp/fatag-compare-best-c1355-isbggui0/podem-on.json
```

FAN + SAT:

```
/home/mohamed/FaTA-G/FaTA-G/build/release/fata-g /home/mohamed/FaTA-G/FaTA-G/benchmarks/c1355.bench --algorithm fan --sat-fallback on --fill zero --seed 1 --backtrack-limit 1000 --time-limit 60 --out /tmp/fatag-compare-best-c1355-isbggui0/fan-on.txt --json /tmp/fatag-compare-best-c1355-isbggui0/fan-on.json
```

Atalanta -b 1000 -B 1000 -L:

```
/home/mohamed/FaTA-G/FaTA-G/Atalanta/atalanta -r 0 -N -s 1 -b 1000 -B 1000 -L -t /tmp/fatag-compare-best-c1355-isbggui0/atalanta.test /home/mohamed/FaTA-G/FaTA-G/benchmarks/c1355.bench
```

### PODEM + SAT versus Atalanta -b 1000 -B 1000 -L

| Benchmark | Faults FaTA-G/Atalanta | PODEM + SAT D/U/A | Atalanta -b 1000 -B 1000 -L D/U/A | PODEM + SAT FC | Atalanta -b 1000 -B 1000 -L FC | PODEM + SAT TC | Atalanta -b 1000 -B 1000 -L TC | PODEM + SAT AE | Atalanta -b 1000 -B 1000 -L AE | PODEM + SAT CPU s | Atalanta -b 1000 -B 1000 -L CPU s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| c1355 | 1574/1574 | 1566/8/0 | 1566/8/0 | 99.49% | 99.49% | 100.00% | 100.00% | 100.00% | 100.00% | 0.061 | 0.010 |
| c17 | 22/22 | 22/0/0 | 22/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.001 | 0.002 |
| c1908 | 1879/1879 | 1870/9/0 | 1870/9/0 | 99.52% | 99.52% | 100.00% | 100.00% | 100.00% | 100.00% | 0.069 | 0.048 |
| c2670 | 2747/2747 | 2630/117/0 | 2630/90/27 | 95.74% | 95.74% | 100.00% | 98.98% | 100.00% | 99.02% | 0.439 | 0.801 |
| c3540 | 3428/3428 | 3291/137/0 | 3291/137/0 | 96.00% | 96.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.810 | 0.040 |
| c432 | 524/524 | 520/4/0 | 520/1/3 | 99.24% | 99.24% | 100.00% | 99.43% | 100.00% | 99.43% | 0.021 | 0.016 |
| c499 | 758/758 | 750/8/0 | 750/8/0 | 98.94% | 98.94% | 100.00% | 100.00% | 100.00% | 100.00% | 0.027 | 0.006 |
| c5315 | 5350/5350 | 5291/59/0 | 5291/59/0 | 98.90% | 98.90% | 100.00% | 100.00% | 100.00% | 100.00% | 0.882 | 0.065 |
| c6288 | 7744/7744 | 7710/34/0 | 7696/34/14 | 99.56% | 99.38% | 100.00% | 99.82% | 100.00% | 99.82% | 0.434 | 0.729 |
| c7552 | 7550/7550 | 7419/131/0 | 7416/77/57 | 98.26% | 98.23% | 100.00% | 99.24% | 100.00% | 99.25% | 1.776 | 3.217 |
| c880 | 942/942 | 942/0/0 | 942/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.031 | 0.007 |

### FAN + SAT versus Atalanta -b 1000 -B 1000 -L

| Benchmark | Faults FaTA-G/Atalanta | FAN + SAT D/U/A | Atalanta -b 1000 -B 1000 -L D/U/A | FAN + SAT FC | Atalanta -b 1000 -B 1000 -L FC | FAN + SAT TC | Atalanta -b 1000 -B 1000 -L TC | FAN + SAT AE | Atalanta -b 1000 -B 1000 -L AE | FAN + SAT CPU s | Atalanta -b 1000 -B 1000 -L CPU s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| c1355 | 1574/1574 | 1566/8/0 | 1566/8/0 | 99.49% | 99.49% | 100.00% | 100.00% | 100.00% | 100.00% | 0.084 | 0.010 |
| c17 | 22/22 | 22/0/0 | 22/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.001 | 0.002 |
| c1908 | 1879/1879 | 1870/9/0 | 1870/9/0 | 99.52% | 99.52% | 100.00% | 100.00% | 100.00% | 100.00% | 0.074 | 0.048 |
| c2670 | 2747/2747 | 2630/117/0 | 2630/90/27 | 95.74% | 95.74% | 100.00% | 98.98% | 100.00% | 99.02% | 0.546 | 0.801 |
| c3540 | 3428/3428 | 3291/137/0 | 3291/137/0 | 96.00% | 96.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.577 | 0.040 |
| c432 | 524/524 | 520/4/0 | 520/1/3 | 99.24% | 99.24% | 100.00% | 99.43% | 100.00% | 99.43% | 0.019 | 0.016 |
| c499 | 758/758 | 750/8/0 | 750/8/0 | 98.94% | 98.94% | 100.00% | 100.00% | 100.00% | 100.00% | 0.044 | 0.006 |
| c5315 | 5350/5350 | 5291/59/0 | 5291/59/0 | 98.90% | 98.90% | 100.00% | 100.00% | 100.00% | 100.00% | 0.906 | 0.065 |
| c6288 | 7744/7744 | 7710/34/0 | 7696/34/14 | 99.56% | 99.38% | 100.00% | 99.82% | 100.00% | 99.82% | 1.029 | 0.729 |
| c7552 | 7550/7550 | 7419/131/0 | 7416/77/57 | 98.26% | 98.23% | 100.00% | 99.24% | 100.00% | 99.25% | 1.549 | 3.217 |
| c880 | 942/942 | 942/0/0 | 942/0/0 | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 100.00% | 0.026 | 0.007 |

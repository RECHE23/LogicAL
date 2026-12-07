# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-07 11:49 UTC
- **Host:** Linux-7.0.14-32-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 60 s, repetitions = 3 (median), smoke = False, sat-group = main, graph-group = main
- **Detected tools:**
  - `boost`: Boost.Graph (graph_boost_runner)
  - `cadical`: 2.1.3
  - `chuffed`: /opt/minizinc/bin/fzn-chuffed
  - `cp-sat`: /opt/minizinc/bin/fzn-cp-sat (1 thread)
  - `gecode`: /opt/minizinc/bin/fzn-gecode (1 thread)
  - `igraph`: 1.0.0 (/opt/oracles/bin/python)
  - `kissat`: 4.0.3-2
  - `lemon`: LEMON (graph_lemon_runner)
  - `logical`: runners in build/compete/compete
  - `minisat`: WARNING: for repeatability, setting FPU to use double precision
  - `minizinc`: MiniZinc to FlatZinc converter, version 2.11.0, build 44217507450
  - `networkit`: 11.3 (/opt/oracles/bin/python)
  - `networkx`: 3.7 (/opt/oracles/bin/python)
  - `souffle`: ----------------------------------------------------------------------------
  - `swipl`: SWI-Prolog version 9.2.9 for x86_64-linux

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| csp | 25 | 24/25 | gecode, chuffed, cp-sat | 1.11x | 0 | 4 |

## Constraints (MiniZinc Challenge 2022–2025)

Flattening (`minizinc -c`) is excluded for every solver alike: each model is flattened once per solver library, then each FlatZinc executable is timed on its `.fzn`. `gecode` (`-p 1`) and `cp-sat` (`--threads=1`) run single-threaded. `T/O (<obj>)` records the best incumbent objective found before the timeout.

| Instance | Answer | logical | gecode | chuffed | cp-sat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `2022/rws/e-90-s-2` | `SAT` | 1.167 s | 70.40 ms | TIMEOUT | 19.043 s | 16.58x | 45.9 MiB | ok |
| `2023/chessboard/chessboard4` | `OPTIMAL(25)` | 1.045 s | 3.868 s | 1.651 s | 8.204 s | 0.63x | 12.6 MiB | ok |
| `2023/kidney-exchange/3_20_0.15_3` | `OPTIMAL(815)` | 22.04 ms | 99.61 ms | 11.540 s | 118.67 ms | 0.22x | 5.2 MiB | ok |
| `2023/kidney-exchange/3_20_0.30_4` | `OPTIMAL(1494)` | 4.104 s | 4.332 s | 2.754 s | 1.364 s | 3.01x | 11.3 MiB | ok |
| `2023/mrcpsp/j30_33_5` | `OPTIMAL(48)` | 1.828 s | 5.605 s | 506.29 ms | 1.780 s | 3.61x | 53.2 MiB | ok |
| `2023/pennies-opt/n5` | `OPTIMAL(5)` | 5.21 ms | 11.22 ms | 11.34 ms | 154.47 ms | 0.46x | 5.7 MiB | ok |
| `2023/pennies-opt/n7` | `OPTIMAL(7)` | 8.283 s | 695.10 ms | 3.462 s | 4.934 s | 11.92x | 15.7 MiB | ok |
| `2023/roster/dataset_10` | `OPTIMAL(18)` | 9.10 ms | 68.43 ms | 580.34 ms | 36.008 s | 0.13x | 7.1 MiB | ok |
| `2023/roster/dataset_9` | `OPTIMAL(13)` | 7.64 ms | 880.78 ms | 38.87 ms | TIMEOUT | 0.20x | 6.8 MiB | ok |
| `2023/speck-opt/easy_1` | `OPTIMAL(1)` | 2.89 ms | 12.08 ms | 6.61 ms | 26.18 ms | 0.44x | 5.3 MiB | ok |
| `2023/sudoku_fixed/p48` | `SAT` | 1.88 ms | 10.58 ms | 5.57 ms | 6.83 ms | 0.34x | 4.6 MiB | ok |
| `2023/table-layout/p1000_m3_r100_c10` | `OPTIMAL(8137)` | 130.26 ms | 3.614 s | 2.282 s | 5.955 s | 0.06x | 13.9 MiB | ok |
| `2024/compression/bin_7` | `OPTIMAL(25)` | 10.27 ms | 7.750 s | 10.18 ms | 72.08 ms | 1.01x | 5.1 MiB | ok |
| `2024/neighbours/new-2` | `OPTIMAL(17)` | 2.16 ms | 10.30 ms | 2.62 ms | 9.51 ms | 0.83x | 4.4 MiB | ok |
| `2024/peacable_queens/pq_n7` | `OPTIMAL(7)` | T/O (7) | 1.098 s | 4.495 s | 14.149 s | — | 110.8 MiB | ok |
| `2024/portal/random_10_9_10` | `OPTIMAL(9)` | 135.31 ms | 138.12 ms | 44.69 ms | 3.456 s | 3.03x | 6.8 MiB | ok |
| `2024/word-eq/track_123` | `UNSAT` | 972 us | 8.91 ms | 1.12 ms | 2.47 ms | 0.87x | 4.2 MiB | ok |
| `2024/word-eq/track_140` | `OPTIMAL(3)` | 12.39 ms | 697.18 ms | 156.10 ms | 474.68 ms | 0.08x | 8.8 MiB | ok |
| `2025/atsp/inst1_0p05` | `OPTIMAL(657504)` | 20.33 ms | 11.41 ms | 2.883 s | 17.27 ms | 1.78x | 20.2 MiB | ok |
| `2025/fbd1/FBDk04` | `OPTIMAL(46)` | 31.96 ms | 25.69 ms | 48.91 ms | 92.90 ms | 1.24x | 4.7 MiB | ok |
| `2025/fbd1/FBDk06` | `OPTIMAL(103)` | 27.625 s | 11.410 s | 29.930 s | T/O (103) | 2.42x | 20.3 MiB | ok |
| `2025/hitori/h5-1` | `OPTIMAL(17)` | 31.84 ms | 3.598 s | 2.68 ms | 66.06 ms | 11.88x | 5.1 MiB | ok |
| `2025/is/vWQp9idqMs` | `OPTIMAL(71168)` | 125.62 ms | 65.60 ms | 62.24 ms | 180.13 ms | 2.02x | 102.3 MiB | ok |
| `2025/mondoku/8-8-4` | `OPTIMAL(0)` | 25.79 ms | 17.26 ms | 14.08 ms | 1.131 s | 1.83x | 6.4 MiB | ok |
| `2025/mondoku/10-10-6` | `OPTIMAL(1)` | 391.77 ms | 248.35 ms | 37.31 ms | 3.399 s | 10.50x | 9.4 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [csp] 2022/rws/e-90-s-2 / chuffed: TIMEOUT
- [csp] 2023/roster/dataset_9 / cp-sat: TIMEOUT
- [csp] 2024/peacable_queens/pq_n7 / logical: SAT(7)
- [csp] 2025/fbd1/FBDk06 / cp-sat: SAT(103)

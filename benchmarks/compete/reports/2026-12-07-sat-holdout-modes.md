# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-07 01:58 UTC
- **Host:** Linux-7.0.14-32-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 120 s, repetitions = 1 (median), smoke = False, sat-group = holdout, graph-group = main
- **Detected tools:**
  - `boost`: Boost.Graph (graph_boost_runner)
  - `cadical`: 2.1.3
  - `chuffed`: /opt/minizinc/bin/fzn-chuffed
  - `cp-sat`: /opt/minizinc/bin/fzn-cp-sat (1 thread)
  - `gecode`: /opt/minizinc/bin/fzn-gecode (1 thread)
  - `igraph`: 1.0.0 (/opt/oracles/bin/python)
  - `kissat`: 4.0.3-2
  - `lemon`: LEMON (graph_lemon_runner)
  - `logical`: runners in /root/satab2/new/build/compete/compete
  - `minisat`: WARNING: for repeatability, setting FPU to use double precision
  - `minizinc`: MiniZinc to FlatZinc converter, version 2.11.0, build 44217507450
  - `networkit`: 11.3 (/opt/oracles/bin/python)
  - `networkx`: 3.7 (/opt/oracles/bin/python)
  - `souffle`: ----------------------------------------------------------------------------
  - `swipl`: SWI-Prolog version 9.2.9 for x86_64-linux

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| sat | 37 | 37/37 | kissat, cadical, minisat | 1.03x | 0 | 0 |

## Satisfiability (SAT)

| Instance | Answer | logical | kissat | cadical | minisat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `uf200/uf200-01` | `SAT` | 33.15 ms | 821.34 ms | 101.81 ms | 94.70 ms | 0.35x | 4.6 MiB | ok |
| `uf200/uf200-02` | `SAT` | 29.00 ms | 83.80 ms | 187.14 ms | 70.75 ms | 0.41x | 4.6 MiB | ok |
| `uf200/uf200-03` | `SAT` | 8.63 ms | 83.90 ms | 16.51 ms | 2.96 ms | 2.91x | 4.5 MiB | ok |
| `uf200/uf200-04` | `SAT` | 32.83 ms | 82.36 ms | 117.12 ms | 149.47 ms | 0.40x | 4.6 MiB | ok |
| `uuf200/uuf200-01` | `UNSAT` | 110.35 ms | 650.90 ms | 310.51 ms | 136.51 ms | 0.81x | 4.7 MiB | ok |
| `uuf200/uuf200-02` | `UNSAT` | 139.25 ms | 824.78 ms | 527.28 ms | 172.96 ms | 0.81x | 5.0 MiB | ok |
| `uuf200/uuf200-03` | `UNSAT` | 56.43 ms | 541.02 ms | 156.73 ms | 73.86 ms | 0.76x | 4.7 MiB | ok |
| `uuf200/uuf200-04` | `UNSAT` | 366.22 ms | 2.441 s | 787.59 ms | 478.30 ms | 0.77x | 5.8 MiB | ok |
| `flat150/flat150-1` | `SAT` | 10.64 ms | 20.02 ms | 4.53 ms | 5.64 ms | 2.35x | 4.6 MiB | ok |
| `flat150/flat150-2` | `SAT` | 12.40 ms | 27.58 ms | 10.20 ms | 4.00 ms | 3.10x | 4.6 MiB | ok |
| `flat150/flat150-3` | `SAT` | 1.54 ms | 16.43 ms | 1.79 ms | 3.22 ms | 0.86x | 4.3 MiB | ok |
| `ais/ais6` | `SAT` | 1.22 ms | 1.35 ms | 1.29 ms | 1.95 ms | 0.95x | 4.2 MiB | ok |
| `ais/ais8` | `SAT` | 1.40 ms | 1.61 ms | 1.48 ms | 2.62 ms | 0.95x | 4.3 MiB | ok |
| `ais/ais10` | `SAT` | 2.56 ms | 2.08 ms | 1.92 ms | 3.86 ms | 1.33x | 4.6 MiB | ok |
| `ais/ais12` | `SAT` | 2.69 ms | 2.79 ms | 2.38 ms | 4.83 ms | 1.13x | 4.8 MiB | ok |
| `bw_large/bw_large.a` | `SAT` | 2.44 ms | 48.28 ms | 2.79 ms | 3.83 ms | 0.88x | 4.7 MiB | ok |
| `bw_large/bw_large.b` | `SAT` | 5.60 ms | 68.33 ms | 6.37 ms | 8.37 ms | 0.88x | 5.9 MiB | ok |
| `bw_large/bw_large.c` | `SAT` | 29.56 ms | 251.11 ms | 45.54 ms | 26.37 ms | 1.12x | 10.4 MiB | ok |
| `bw_large/bw_large.d` | `SAT` | 79.14 ms | 1.241 s | 142.96 ms | 73.35 ms | 1.08x | 21.0 MiB | ok |
| `qg/qg1-07` | `SAT` | 20.96 ms | 153.75 ms | 14.39 ms | 10.27 ms | 2.04x | 9.9 MiB | ok |
| `qg/qg1-08` | `SAT` | 261.45 ms | 1.401 s | 184.53 ms | 219.52 ms | 1.42x | 18.1 MiB | ok |
| `qg/qg2-07` | `SAT` | 17.43 ms | 15.35 ms | 13.46 ms | 10.20 ms | 1.71x | 9.9 MiB | ok |
| `qg/qg2-08` | `SAT` | 222.11 ms | 990.97 ms | 327.45 ms | 40.88 ms | 5.43x | 18.2 MiB | ok |
| `hanoi/hanoi4` | `SAT` | 4.99 ms | 66.63 ms | 31.84 ms | 21.94 ms | 0.23x | 4.9 MiB | ok |
| `hanoi/hanoi5` | `SAT` | 173.19 ms | 1.205 s | 435.20 ms | 326.24 ms | 0.53x | 7.8 MiB | ok |
| `ii/ii16a1` | `SAT` | 5.79 ms | 7.31 ms | 7.75 ms | 12.76 ms | 0.79x | 6.6 MiB | ok |
| `ii/ii16b1` | `SAT` | 8.00 ms | 227.70 ms | 9.23 ms | 15.08 ms | 0.87x | 7.3 MiB | ok |
| `ii/ii16c1` | `SAT` | 5.41 ms | 6.96 ms | 6.55 ms | 12.84 ms | 0.83x | 6.4 MiB | ok |
| `jnh/jnh1` | `SAT` | 1.73 ms | 44.73 ms | 1.87 ms | 2.44 ms | 0.92x | 4.3 MiB | ok |
| `jnh/jnh2` | `UNSAT` | 1.36 ms | 2.70 ms | 1.59 ms | 2.33 ms | 0.85x | 4.1 MiB | ok |
| `jnh/jnh3` | `UNSAT` | 1.67 ms | 10.21 ms | 1.97 ms | 2.48 ms | 0.85x | 4.1 MiB | ok |
| `ssa/ssa0432-003` | `UNSAT` | 1.52 ms | 5.99 ms | 1.87 ms | 2.38 ms | 0.82x | 4.2 MiB | ok |
| `ssa/ssa2670-130` | `UNSAT` | 2.89 ms | 20.62 ms | 3.47 ms | 4.56 ms | 0.83x | 4.6 MiB | ok |
| `bf/bf0432-007` | `UNSAT` | 5.05 ms | 13.08 ms | 6.62 ms | 6.75 ms | 0.76x | 4.7 MiB | ok |
| `bf/bf1355-075` | `UNSAT` | 3.74 ms | 12.89 ms | 4.14 ms | 6.27 ms | 0.90x | 5.2 MiB | ok |
| `dubois/dubois20` | `UNSAT` | 2.82 ms | 1.68 ms | 1.19 ms | 1.54 ms | 2.36x | 4.1 MiB | ok |
| `dubois/dubois21` | `UNSAT` | 5.38 ms | 1.64 ms | 1.23 ms | 1.53 ms | 4.37x | 4.3 MiB | ok |

## Failures, Timeouts, and Disagreements

None — every run completed within the timeout and all tool answers/certificates agreed.

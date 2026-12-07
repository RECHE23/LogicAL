# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-07 01:52 UTC
- **Host:** Linux-7.0.14-32-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 120 s, repetitions = 1 (median), smoke = False, sat-group = main, graph-group = main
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
| sat | 55 | 55/55 | kissat, cadical, minisat | 1.19x | 0 | 0 |

## Satisfiability (SAT)

| Instance | Answer | logical | kissat | cadical | minisat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `uf250/uf250-01` | `SAT` | 75.10 ms | 88.24 ms | 313.59 ms | 231.80 ms | 0.85x | 5.0 MiB | ok |
| `uf250/uf250-02` | `SAT` | 1.531 s | 2.123 s | 322.14 ms | 4.418 s | 4.75x | 7.4 MiB | ok |
| `uf250/uf250-03` | `SAT` | 399.93 ms | 87.80 ms | 1.191 s | 540.53 ms | 4.56x | 5.8 MiB | ok |
| `uf250/uf250-04` | `SAT` | 43.25 ms | 90.28 ms | 136.48 ms | 163.00 ms | 0.48x | 4.9 MiB | ok |
| `uf250/uf250-05` | `SAT` | 594.87 ms | 959.39 ms | 3.128 s | 603.56 ms | 0.99x | 6.2 MiB | ok |
| `uf250/uf250-06` | `SAT` | 281.65 ms | 45.39 ms | 317.98 ms | 242.30 ms | 6.20x | 5.3 MiB | ok |
| `uf250/uf250-07` | `SAT` | 568.09 ms | 2.475 s | 4.705 s | 3.492 s | 0.23x | 6.4 MiB | ok |
| `uf250/uf250-08` | `SAT` | 166.16 ms | 250.29 ms | 152.23 ms | 240.68 ms | 1.09x | 5.3 MiB | ok |
| `uf250/uf250-09` | `SAT` | 293.65 ms | 2.722 s | 311.86 ms | 558.56 ms | 0.94x | 5.3 MiB | ok |
| `uf250/uf250-010` | `SAT` | 137.93 ms | 652.14 ms | 327.39 ms | 253.08 ms | 0.54x | 5.0 MiB | ok |
| `uf250/uf250-011` | `SAT` | 1.715 s | 12.183 s | 5.194 s | 1.033 s | 1.66x | 7.4 MiB | ok |
| `uf250/uf250-012` | `SAT` | 214.78 ms | 836.70 ms | 309.76 ms | 515.76 ms | 0.69x | 5.5 MiB | ok |
| `uf250/uf250-013` | `SAT` | 352.02 ms | 87.93 ms | 151.11 ms | 387.91 ms | 4.00x | 5.7 MiB | ok |
| `uf250/uf250-014` | `SAT` | 124.97 ms | 88.59 ms | 305.64 ms | 15.32 ms | 8.16x | 5.4 MiB | ok |
| `uf250/uf250-015` | `SAT` | 31.53 ms | 82.82 ms | 68.40 ms | 50.84 ms | 0.62x | 4.7 MiB | ok |
| `uf250/uf250-016` | `SAT` | 58.93 ms | 87.44 ms | 105.90 ms | 218.07 ms | 0.67x | 5.0 MiB | ok |
| `uf250/uf250-017` | `SAT` | 365.87 ms | 97.24 ms | 139.29 ms | 301.68 ms | 3.76x | 5.7 MiB | ok |
| `uf250/uf250-018` | `SAT` | 679.82 ms | 882.63 ms | 755.23 ms | 444.65 ms | 1.53x | 6.4 MiB | ok |
| `uf250/uf250-019` | `SAT` | 17.95 ms | 87.70 ms | 13.68 ms | 537.58 ms | 1.31x | 4.6 MiB | ok |
| `uf250/uf250-020` | `SAT` | 685.68 ms | 88.93 ms | 311.33 ms | 714.13 ms | 7.71x | 6.3 MiB | ok |
| `flat200/flat200-1` | `SAT` | 12.52 ms | 35.89 ms | 10.04 ms | 7.52 ms | 1.66x | 4.7 MiB | ok |
| `flat200/flat200-2` | `SAT` | 26.52 ms | 32.65 ms | 24.23 ms | 5.93 ms | 4.47x | 4.8 MiB | ok |
| `flat200/flat200-3` | `SAT` | 31.76 ms | 24.10 ms | 24.99 ms | 12.83 ms | 2.48x | 4.8 MiB | ok |
| `flat200/flat200-4` | `SAT` | 16.28 ms | 31.62 ms | 4.35 ms | 5.40 ms | 3.74x | 4.7 MiB | ok |
| `flat200/flat200-5` | `SAT` | 50.75 ms | 181.43 ms | 41.01 ms | 5.88 ms | 8.64x | 4.9 MiB | ok |
| `flat200/flat200-6` | `SAT` | 9.50 ms | 51.28 ms | 44.69 ms | 7.70 ms | 1.23x | 4.5 MiB | ok |
| `flat200/flat200-7` | `SAT` | 25.47 ms | 55.85 ms | 22.82 ms | 16.27 ms | 1.57x | 4.8 MiB | ok |
| `flat200/flat200-8` | `SAT` | 2.77 ms | 33.28 ms | 16.72 ms | 6.91 ms | 0.40x | 4.5 MiB | ok |
| `flat200/flat200-9` | `SAT` | 3.33 ms | 47.31 ms | 4.70 ms | 4.47 ms | 0.75x | 4.6 MiB | ok |
| `flat200/flat200-10` | `SAT` | 22.47 ms | 31.48 ms | 19.16 ms | 15.67 ms | 1.43x | 4.8 MiB | ok |
| `logistics/logistics.a` | `SAT` | 4.18 ms | 54.15 ms | 4.80 ms | 6.64 ms | 0.87x | 5.1 MiB | ok |
| `logistics/logistics.b` | `SAT` | 3.89 ms | 55.76 ms | 7.11 ms | 7.15 ms | 0.55x | 5.1 MiB | ok |
| `logistics/logistics.c` | `SAT` | 6.28 ms | 67.14 ms | 8.93 ms | 9.70 ms | 0.70x | 5.6 MiB | ok |
| `logistics/logistics.d` | `SAT` | 8.57 ms | 161.97 ms | 11.67 ms | 23.64 ms | 0.73x | 7.5 MiB | ok |
| `bmc/bmc-ibm-1` | `SAT` | 45.67 ms | 516.76 ms | 57.74 ms | 81.10 ms | 0.79x | 12.6 MiB | ok |
| `bmc/bmc-ibm-3` | `SAT` | 70.48 ms | 415.77 ms | 118.19 ms | 106.38 ms | 0.66x | 15.4 MiB | ok |
| `bmc/bmc-ibm-4` | `SAT` | 133.07 ms | 507.08 ms | 81.51 ms | 134.40 ms | 1.63x | 26.0 MiB | ok |
| `bmc/bmc-ibm-6` | `SAT` | 141.29 ms | 5.160 s | 211.01 ms | 365.27 ms | 0.67x | 60.1 MiB | ok |
| `bmc/bmc-ibm-11` | `SAT` | 265.84 ms | 856.44 ms | 794.27 ms | 240.85 ms | 1.10x | 30.9 MiB | ok |
| `bmc/bmc-ibm-13` | `SAT` | 752.05 ms | 1.484 s | 556.86 ms | 1.340 s | 1.35x | 16.5 MiB | ok |
| `pigeonhole/hole6` | `UNSAT` | 2.86 ms | 6.93 ms | 5.59 ms | 4.37 ms | 0.65x | 4.1 MiB | ok |
| `pigeonhole/hole7` | `UNSAT` | 7.60 ms | 39.34 ms | 39.99 ms | 40.87 ms | 0.19x | 4.2 MiB | ok |
| `pigeonhole/hole8` | `UNSAT` | 35.45 ms | 173.59 ms | 240.88 ms | 263.57 ms | 0.20x | 4.6 MiB | ok |
| `pigeonhole/hole9` | `UNSAT` | 219.68 ms | 606.16 ms | 2.346 s | 5.610 s | 0.36x | 5.9 MiB | ok |
| `pigeonhole/hole10` | `UNSAT` | 1.294 s | 6.026 s | 38.335 s | 93.546 s | 0.21x | 8.9 MiB | ok |
| `parity/par16-1-c` | `SAT` | 19.30 ms | 31.39 ms | 43.22 ms | 50.79 ms | 0.61x | 4.7 MiB | ok |
| `parity/par16-2-c` | `SAT` | 14.15 ms | 108.73 ms | 38.14 ms | 64.74 ms | 0.37x | 4.5 MiB | ok |
| `parity/par16-3-c` | `SAT` | 13.53 ms | 113.67 ms | 24.95 ms | 11.68 ms | 1.16x | 4.6 MiB | ok |
| `parity/par16-4-c` | `SAT` | 12.82 ms | 87.53 ms | 50.60 ms | 14.08 ms | 0.91x | 4.6 MiB | ok |
| `parity/par16-5-c` | `SAT` | 54.14 ms | 37.50 ms | 52.66 ms | 23.81 ms | 2.27x | 4.8 MiB | ok |
| `sgen/s57-100` | `UNSAT` | 412.83 ms | 2.380 s | 1.487 s | 1.219 s | 0.34x | 6.0 MiB | ok |
| `sgen/s61-100` | `UNSAT` | 436.08 ms | 3.032 s | 2.587 s | 3.190 s | 0.17x | 6.2 MiB | ok |
| `sgen/sgen1-sat-100-100` | `SAT` | 668.99 ms | 3.564 s | 112.95 ms | 178.31 ms | 5.92x | 6.4 MiB | ok |
| `sgen/sgen1-sat-120-100` | `SAT` | 2.170 s | 18.933 s | 10.923 s | 9.11 ms | 238.17x | 7.7 MiB | ok |
| `sgen/sgen1-unsat-73-100` | `UNSAT` | 5.979 s | 24.814 s | 33.623 s | 23.067 s | 0.26x | 12.2 MiB | ok |

## Failures, Timeouts, and Disagreements

None — every run completed within the timeout and all tool answers/certificates agreed.

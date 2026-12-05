# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-05 01:47 UTC
- **Host:** Linux-7.0.14-30-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 60 s, repetitions = 3 (median), smoke = False
- **Detected tools:**
  - `cadical`: 2.1.3
  - `igraph`: 1.0.0 (/opt/oracles/bin/python)
  - `kissat`: 4.0.3-2
  - `logical`: runners in build/compete/compete
  - `minisat`: WARNING: for repeatability, setting FPU to use double precision
  - `networkit`: 11.3 (/opt/oracles/bin/python)
  - `networkx`: 3.7 (/opt/oracles/bin/python)
  - `souffle`: ----------------------------------------------------------------------------
  - `swipl`: SWI-Prolog version 9.2.9 for x86_64-linux

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| sat | 55 | 55/55 | kissat, cadical, minisat | 1.33x | 0 | 1 |
| datalog | 10 | 10/10 | souffle, souffle-compiled, py-seminaive | 0.71x | 0 | 0 |

## Satisfiability (SAT)

| Instance | Answer | logical | kissat | cadical | minisat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `uf250/uf250-01` | `SAT` | 40.34 ms | 88.04 ms | 313.10 ms | 238.49 ms | 0.46x | 4.7 MiB | ok |
| `uf250/uf250-02` | `SAT` | 1.583 s | 2.145 s | 321.83 ms | 4.418 s | 4.92x | 7.2 MiB | ok |
| `uf250/uf250-03` | `SAT` | 79.63 ms | 88.78 ms | 1.142 s | 549.18 ms | 0.90x | 4.8 MiB | ok |
| `uf250/uf250-04` | `SAT` | 64.90 ms | 90.98 ms | 136.89 ms | 164.12 ms | 0.71x | 5.0 MiB | ok |
| `uf250/uf250-05` | `SAT` | 613.85 ms | 978.82 ms | 3.148 s | 605.89 ms | 1.01x | 5.6 MiB | ok |
| `uf250/uf250-06` | `SAT` | 41.18 ms | 45.49 ms | 319.51 ms | 244.73 ms | 0.91x | 4.7 MiB | ok |
| `uf250/uf250-07` | `SAT` | 228.68 ms | 2.554 s | 4.857 s | 3.482 s | 0.09x | 5.2 MiB | ok |
| `uf250/uf250-08` | `SAT` | 19.64 ms | 240.05 ms | 153.12 ms | 240.27 ms | 0.13x | 4.6 MiB | ok |
| `uf250/uf250-09` | `SAT` | 313.45 ms | 2.747 s | 304.47 ms | 550.46 ms | 1.03x | 5.3 MiB | ok |
| `uf250/uf250-010` | `SAT` | 712.81 ms | 671.26 ms | 324.26 ms | 248.34 ms | 2.87x | 5.8 MiB | ok |
| `uf250/uf250-011` | `SAT` | 506.77 ms | 12.134 s | 5.151 s | 1.020 s | 0.50x | 5.5 MiB | ok |
| `uf250/uf250-012` | `SAT` | 163.25 ms | 843.09 ms | 300.30 ms | 520.07 ms | 0.54x | 5.0 MiB | ok |
| `uf250/uf250-013` | `SAT` | 176.25 ms | 88.49 ms | 151.49 ms | 387.79 ms | 1.99x | 5.0 MiB | ok |
| `uf250/uf250-014` | `SAT` | 424.47 ms | 96.99 ms | 311.66 ms | 14.86 ms | 28.56x | 5.7 MiB | ok |
| `uf250/uf250-015` | `SAT` | 72.91 ms | 83.16 ms | 73.40 ms | 50.43 ms | 1.45x | 4.8 MiB | ok |
| `uf250/uf250-016` | `SAT` | 397.97 ms | 87.94 ms | 108.43 ms | 218.56 ms | 4.53x | 5.8 MiB | ok |
| `uf250/uf250-017` | `SAT` | 572.60 ms | 88.34 ms | 123.93 ms | 290.63 ms | 6.48x | 6.0 MiB | ok |
| `uf250/uf250-018` | `SAT` | 247.27 ms | 906.23 ms | 766.96 ms | 443.97 ms | 0.56x | 5.5 MiB | ok |
| `uf250/uf250-019` | `SAT` | 26.31 ms | 88.05 ms | 13.83 ms | 538.93 ms | 1.90x | 4.7 MiB | ok |
| `uf250/uf250-020` | `SAT` | 331.43 ms | 89.54 ms | 307.70 ms | 727.66 ms | 3.70x | 5.3 MiB | ok |
| `flat200/flat200-1` | `SAT` | 10.39 ms | 35.78 ms | 10.33 ms | 7.32 ms | 1.42x | 4.7 MiB | ok |
| `flat200/flat200-2` | `SAT` | 34.43 ms | 32.80 ms | 24.51 ms | 5.91 ms | 5.82x | 4.9 MiB | ok |
| `flat200/flat200-3` | `SAT` | 20.69 ms | 24.16 ms | 25.76 ms | 13.44 ms | 1.54x | 4.8 MiB | ok |
| `flat200/flat200-4` | `SAT` | 29.39 ms | 32.07 ms | 4.44 ms | 5.34 ms | 6.62x | 4.8 MiB | ok |
| `flat200/flat200-5` | `SAT` | 9.38 ms | 183.10 ms | 40.49 ms | 5.85 ms | 1.60x | 4.7 MiB | ok |
| `flat200/flat200-6` | `SAT` | 10.25 ms | 52.34 ms | 44.64 ms | 7.87 ms | 1.30x | 4.7 MiB | ok |
| `flat200/flat200-7` | `SAT` | 23.00 ms | 55.39 ms | 22.54 ms | 16.46 ms | 1.40x | 4.8 MiB | ok |
| `flat200/flat200-8` | `SAT` | 2.44 ms | 33.87 ms | 15.85 ms | 7.14 ms | 0.34x | 4.6 MiB | ok |
| `flat200/flat200-9` | `SAT` | 3.22 ms | 47.71 ms | 4.86 ms | 4.50 ms | 0.72x | 4.6 MiB | ok |
| `flat200/flat200-10` | `SAT` | 18.27 ms | 30.73 ms | 18.99 ms | 14.45 ms | 1.26x | 4.7 MiB | ok |
| `logistics/logistics.a` | `SAT` | 4.46 ms | 53.81 ms | 4.61 ms | 6.24 ms | 0.97x | 5.1 MiB | ok |
| `logistics/logistics.b` | `SAT` | 4.98 ms | 54.62 ms | 6.34 ms | 7.16 ms | 0.79x | 5.2 MiB | ok |
| `logistics/logistics.c` | `SAT` | 5.76 ms | 65.75 ms | 8.92 ms | 9.72 ms | 0.65x | 5.7 MiB | ok |
| `logistics/logistics.d` | `SAT` | 8.12 ms | 160.62 ms | 11.30 ms | 23.61 ms | 0.72x | 7.6 MiB | ok |
| `bmc/bmc-ibm-1` | `SAT` | 52.37 ms | 503.84 ms | 57.88 ms | 79.10 ms | 0.90x | 12.8 MiB | ok |
| `bmc/bmc-ibm-3` | `SAT` | 60.53 ms | 424.05 ms | 120.40 ms | 91.10 ms | 0.66x | 15.5 MiB | ok |
| `bmc/bmc-ibm-4` | `SAT` | 69.89 ms | 496.90 ms | 81.79 ms | 131.51 ms | 0.85x | 26.5 MiB | ok |
| `bmc/bmc-ibm-6` | `SAT` | 183.23 ms | 5.196 s | 207.77 ms | 344.79 ms | 0.88x | 60.5 MiB | ok |
| `bmc/bmc-ibm-11` | `SAT` | 180.63 ms | 822.44 ms | 787.51 ms | 248.26 ms | 0.73x | 28.1 MiB | ok |
| `bmc/bmc-ibm-13` | `SAT` | 1.224 s | 1.497 s | 555.08 ms | 1.344 s | 2.21x | 18.6 MiB | ok |
| `pigeonhole/hole6` | `UNSAT` | 4.05 ms | 6.88 ms | 5.50 ms | 4.28 ms | 0.95x | 4.2 MiB | ok |
| `pigeonhole/hole7` | `UNSAT` | 19.71 ms | 39.42 ms | 42.69 ms | 42.69 ms | 0.50x | 4.5 MiB | ok |
| `pigeonhole/hole8` | `UNSAT` | 116.10 ms | 174.50 ms | 242.31 ms | 262.77 ms | 0.67x | 5.2 MiB | ok |
| `pigeonhole/hole9` | `UNSAT` | 1.017 s | 607.83 ms | 2.351 s | 5.633 s | 1.67x | 7.9 MiB | ok |
| `pigeonhole/hole10` | `UNSAT` | 33.994 s | 5.979 s | 38.302 s | TIMEOUT | 5.69x | 27.4 MiB | ok |
| `parity/par16-1-c` | `SAT` | 57.81 ms | 30.96 ms | 42.95 ms | 48.45 ms | 1.87x | 4.7 MiB | ok |
| `parity/par16-2-c` | `SAT` | 30.21 ms | 105.12 ms | 37.64 ms | 62.61 ms | 0.80x | 4.7 MiB | ok |
| `parity/par16-3-c` | `SAT` | 41.18 ms | 112.33 ms | 24.89 ms | 11.69 ms | 3.52x | 4.7 MiB | ok |
| `parity/par16-4-c` | `SAT` | 23.07 ms | 90.95 ms | 54.46 ms | 15.18 ms | 1.52x | 4.6 MiB | ok |
| `parity/par16-5-c` | `SAT` | 45.46 ms | 37.31 ms | 52.22 ms | 23.99 ms | 1.90x | 4.7 MiB | ok |
| `sgen/s57-100` | `UNSAT` | 305.00 ms | 2.367 s | 1.503 s | 1.189 s | 0.26x | 5.3 MiB | ok |
| `sgen/s61-100` | `UNSAT` | 526.65 ms | 3.088 s | 2.600 s | 3.132 s | 0.20x | 5.6 MiB | ok |
| `sgen/sgen1-sat-100-100` | `SAT` | 482.50 ms | 3.592 s | 113.72 ms | 175.67 ms | 4.24x | 5.7 MiB | ok |
| `sgen/sgen1-sat-120-100` | `SAT` | 12.236 s | 18.956 s | 10.963 s | 9.12 ms | 1341.55x | 11.0 MiB | ok |
| `sgen/sgen1-unsat-73-100` | `UNSAT` | 4.341 s | 24.326 s | 33.568 s | 23.561 s | 0.18x | 8.9 MiB | ok |

## Datalog (SNAP + Soufflé)

| Instance | Answer | logical | souffle | souffle-compiled | py-seminaive | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `snap_tc_ca_grqc_dag` | `tuples=185972` | 68.58 ms | 96.35 ms | 74.34 ms | 105.76 ms | 0.92x | 36.2 MiB | ok |
| `snap_tc_ca_grqc_cyc400` | `tuples=160000` | 74.97 ms | 120.99 ms | 74.92 ms | 201.67 ms | 1.00x | 30.7 MiB | ok |
| `snap_tc_epinions_dag500` | `tuples=110595` | 108.29 ms | 227.72 ms | 146.54 ms | 301.11 ms | 0.74x | 24.1 MiB | ok |
| `snap_tc_stanford_dag600` | `tuples=50810` | 22.30 ms | 38.39 ms | 24.40 ms | 41.50 ms | 0.91x | 12.9 MiB | ok |
| `snap_sg_ca_grqc_200` | `tuples=38408` | 72.84 ms | 186.11 ms | 128.69 ms | 190.62 ms | 0.57x | 10.6 MiB | ok |
| `snap_sg_epinions_150` | `tuples=22195` | 197.24 ms | 473.61 ms | 323.31 ms | 515.58 ms | 0.61x | 8.1 MiB | ok |
| `snap_sg_stanford_250` | `tuples=53648` | 64.32 ms | 128.46 ms | 87.52 ms | 132.68 ms | 0.73x | 12.5 MiB | ok |
| `souffle_pointsto` | `tuples=14649` | 109.88 ms | 390.29 ms | 282.09 ms | 454.29 ms | 0.39x | 8.6 MiB | ok |
| `souffle_orbits` | `tuples=2390` | 11.83 ms | 33.56 ms | 24.41 ms | 29.03 ms | 0.48x | 6.7 MiB | ok |
| `souffle_family` | `tuples=40928` | 31.31 ms | 46.33 ms | 28.55 ms | 47.39 ms | 1.10x | 10.9 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [sat] pigeonhole/hole10 / minisat: TIMEOUT

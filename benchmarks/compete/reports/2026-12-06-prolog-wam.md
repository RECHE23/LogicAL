# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-06 14:24 UTC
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
| prolog | 18 | 18/18 | swipl | 0.52x | 0 | 0 |

## Prolog (van Roy / SWI bench)

| Instance | Answer | logical | swipl | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| `nreverse` | `solutions=1` | 5.38 ms | 6.60 ms | 0.82x | 4.1 MiB | ok |
| `qsort` | `solutions=1` | 3.50 ms | 6.61 ms | 0.53x | 4.1 MiB | ok |
| `queens_8` | `solutions=1` | 17.89 ms | 50.85 ms | 0.35x | 4.1 MiB | ok |
| `crypt` | `solutions=1` | 6.09 ms | 20.70 ms | 0.29x | 4.1 MiB | ok |
| `derive` | `solutions=1` | 2.19 ms | 3.91 ms | 0.56x | 4.1 MiB | ok |
| `times10` | `solutions=1` | 2.11 ms | 3.15 ms | 0.67x | 4.1 MiB | ok |
| `poly_10` | `solutions=1` | 6.36 ms | 14.47 ms | 0.44x | 4.8 MiB | ok |
| `primes` | `solutions=1` | 1.86 ms | 5.82 ms | 0.32x | 4.2 MiB | ok |
| `tak` | `solutions=1` | 30.44 ms | 55.22 ms | 0.55x | 17.6 MiB | ok |
| `query` | `solutions=1` | 4.54 ms | 14.22 ms | 0.32x | 4.1 MiB | ok |
| `zebra` | `solutions=1` | 12.39 ms | 15.38 ms | 0.81x | 4.1 MiB | ok |
| `sendmore` | `solutions=1` | 12.29 ms | 40.58 ms | 0.30x | 4.1 MiB | ok |
| `mu` | `solutions=1` | 4.74 ms | 7.60 ms | 0.62x | 4.1 MiB | ok |
| `fast_mu` | `solutions=1` | 6.10 ms | 12.09 ms | 0.50x | 4.1 MiB | ok |
| `prover` | `solutions=1` | 6.43 ms | 8.44 ms | 0.76x | 4.1 MiB | ok |
| `meta_qsort` | `solutions=1` | 3.90 ms | 4.81 ms | 0.81x | 4.2 MiB | ok |
| `serialise` | `solutions=1` | 6.53 ms | 8.63 ms | 0.76x | 4.1 MiB | ok |
| `eval` | `solutions=1` | 1.35 ms | 2.61 ms | 0.52x | 4.2 MiB | ok |

## Failures, Timeouts, and Disagreements

None — every run completed within the timeout and all tool answers/certificates agreed.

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
| prolog | 6 | 6/6 | swipl | 0.70x | 0 | 0 |

## Prolog (van Roy / SWI bench)

| Instance | Answer | logical | swipl | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| `chat_parser` | `solutions=1` | 49.93 ms | 73.75 ms | 0.68x | 4.6 MiB | ok |
| `browse` | `solutions=1` | 51.63 ms | 55.09 ms | 0.94x | 4.2 MiB | ok |
| `boyer` | `solutions=1` | 21.17 ms | 24.79 ms | 0.85x | 8.2 MiB | ok |
| `nand` | `solutions=1` | 19.46 ms | 18.24 ms | 1.07x | 4.5 MiB | ok |
| `fib` | `solutions=1` | 21.38 ms | 39.05 ms | 0.55x | 7.4 MiB | ok |
| `perfect` | `solutions=1` | 17.97 ms | 49.15 ms | 0.37x | 4.1 MiB | ok |

## Failures, Timeouts, and Disagreements

None — every run completed within the timeout and all tool answers/certificates agreed.

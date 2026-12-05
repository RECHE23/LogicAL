# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-05 01:13 UTC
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

> Graph and Prolog sections of the first run. Its SAT and Datalog sections were superseded (SATLIB files unreadable by the competitors, LogicAL timed in-process): see 2026-12-05-sat-datalog.md.

## Graphs (SNAP)

| Instance | Answer | logical | networkx | igraph | networkit | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `ca-GrQc:bfs` | `reached=4158,dist_sum=17675` | 110 us | 2.48 ms | 1.08 ms | 816 us | 0.13x | 5.8 MiB | ok |
| `ca-GrQc:scc` | `count=355,max_size=4158` | 263 us | 6.38 ms | 1.81 ms | 500 us | 0.53x | 5.8 MiB | ok |
| `ca-GrQc:wcc` | `count=355,max_size=4158` | 141 us | 3.56 ms | 793 us | 508 us | 0.28x | 5.8 MiB | ok |
| `ca-GrQc:cc` | `count=355,max_size=4158` | 105 us | 2.34 ms | 704 us | 355 us | 0.30x | 5.8 MiB | ok |
| `ca-GrQc:dijkstra` | `reached=4158,dist_sum=448364` | 786 us | 10.18 ms | 2.26 ms | 1.24 ms | 0.63x | 5.8 MiB | ok |
| `ca-GrQc:mst` | `edges=4887,weight=148879` | 1.15 ms | 22.45 ms | 2.76 ms | — | 0.42x | 5.8 MiB | ok |
| `ca-GrQc:bridges` | `bridges=1142` | 344 us | 64.93 ms | 2.02 ms | — | 0.17x | 5.8 MiB | ok |
| `ca-GrQc:maxflow` | `flow=3300` | 4.91 ms | 97.04 ms | 2.25 ms | 18.76 ms | 2.18x | 6.5 MiB | ok |
| `ca-GrQc:matching` | `size=2329` | 12.81 ms | 5.148 s | — | — | 0.00x | 5.8 MiB | ok |
| `ca-GrQc:bipartite_matching` | `size=4825` | 1.04 ms | 48.50 ms | 2.67 ms | — | 0.39x | 5.8 MiB | ok |
| `soc-Epinions1:bfs` | `reached=47676` | 1.48 ms | 33.18 ms | 13.76 ms | 11.20 ms | 0.13x | 37.5 MiB | ok |
| `soc-Epinions1:scc` | `count=42176,max_size=32223` | 4.29 ms | 113.89 ms | 27.40 ms | 15.43 ms | 0.28x | 37.5 MiB | ok |
| `soc-Epinions1:wcc` | `count=2,max_size=75877` | 2.22 ms | 64.48 ms | 16.15 ms | 6.49 ms | 0.34x | 37.4 MiB | ok |
| `soc-Epinions1:cc` | `count=2,max_size=75877` | 1.95 ms | 44.98 ms | 11.17 ms | 3.60 ms | 0.54x | 39.9 MiB | ok |
| `soc-Epinions1:dijkstra` | `reached=47676` | 12.93 ms | 172.87 ms | 34.19 ms | 19.48 ms | 0.66x | 37.5 MiB | ok |
| `soc-Epinions1:mst` | `edges=75877,weight=2701128` | 40.14 ms | 695.28 ms | 70.95 ms | — | 0.57x | 39.9 MiB | ok |
| `soc-Epinions1:bridges` | `bridges=38679` | 6.95 ms | 1.792 s | 42.42 ms | — | 0.16x | 39.8 MiB | ok |
| `soc-Epinions1:maxflow` | `flow=16157` | 91.76 ms | 5.425 s | 115.84 ms | 4.276 s | 0.79x | 50.7 MiB | ok |
| `soc-Epinions1:bipartite_matching` | `size=34252` | 26.00 ms | 1.311 s | 42.14 ms | — | 0.62x | 37.5 MiB | ok |
| `web-Stanford:bfs` | `reached=218048` | 12.32 ms | 218.34 ms | 65.36 ms | 60.89 ms | 0.20x | 163.0 MiB | ok |
| `web-Stanford:scc` | `count=29914,max_size=150532` | 31.42 ms | 527.82 ms | 154.00 ms | 77.74 ms | 0.40x | 162.9 MiB | ok |
| `web-Stanford:wcc` | `count=365,max_size=255265` | 12.50 ms | 407.91 ms | 101.79 ms | 48.89 ms | 0.26x | 163.0 MiB | ok |
| `web-Stanford:cc` | `count=365,max_size=255265` | 10.71 ms | 294.04 ms | 79.86 ms | 30.65 ms | 0.35x | 175.7 MiB | ok |
| `web-Stanford:dijkstra` | `reached=218048` | 69.42 ms | 927.52 ms | 205.33 ms | 106.96 ms | 0.65x | 163.0 MiB | ok |
| `web-Stanford:mst` | `edges=281538,weight=5548504` | 342.34 ms | 4.033 s | 1.442 s | — | 0.24x | 177.7 MiB | ok |
| `web-Stanford:bridges` | `bridges=27344` | 50.91 ms | 9.188 s | 317.85 ms | — | 0.16x | 175.7 MiB | ok |
| `web-Stanford:maxflow` | `flow=5` | 212.46 ms | 14.145 s | 472.73 ms | 234.33 ms | 0.91x | 221.7 MiB | ok |
| `web-Stanford:bipartite_matching` | `size=192557` | 218.47 ms | 48.457 s | 360.07 ms | — | 0.61x | 163.0 MiB | ok |

## Prolog (van Roy / SWI bench)

| Instance | Answer | logical | swipl | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| `nreverse` | `solutions=1` | 38.58 ms | 6.57 ms | 5.87x | 4.4 MiB | ok |
| `qsort` | `solutions=1` | 26.05 ms | 6.42 ms | 4.06x | 4.3 MiB | ok |
| `queens_8` | `solutions=1` | 153.53 ms | 49.92 ms | 3.08x | 4.2 MiB | ok |
| `crypt` | `solutions=1` | 35.98 ms | 19.82 ms | 1.82x | 4.2 MiB | ok |
| `derive` | `solutions=1` | 11.69 ms | 3.96 ms | 2.95x | 4.8 MiB | ok |
| `times10` | `solutions=1` | 10.34 ms | 3.10 ms | 3.33x | 5.5 MiB | ok |
| `poly_10` | `solutions=1` | 41.77 ms | 14.08 ms | 2.97x | 18.7 MiB | ok |
| `primes` | `solutions=1` | 17.65 ms | 5.67 ms | 3.11x | 7.9 MiB | ok |
| `tak` | `solutions=1` | 190.78 ms | 56.04 ms | 3.40x | 58.3 MiB | ok |
| `query` | `solutions=1` | 28.08 ms | 14.16 ms | 1.98x | 4.2 MiB | ok |
| `zebra` | `solutions=1` | 49.91 ms | 15.12 ms | 3.30x | 4.2 MiB | ok |
| `sendmore` | `solutions=1` | 96.36 ms | 39.79 ms | 2.42x | 4.2 MiB | ok |
| `mu` | `solutions=1` | 28.89 ms | 7.45 ms | 3.88x | 4.2 MiB | ok |
| `fast_mu` | `solutions=1` | 42.04 ms | 11.46 ms | 3.67x | 4.3 MiB | ok |
| `prover` | `solutions=1` | 28.90 ms | 8.23 ms | 3.51x | 4.3 MiB | ok |
| `meta_qsort` | `solutions=1` | 23.75 ms | 4.67 ms | 5.08x | 5.5 MiB | ok |
| `serialise` | `solutions=1` | 36.45 ms | 8.30 ms | 4.39x | 4.3 MiB | ok |
| `eval` | `solutions=1` | 7.45 ms | 2.61 ms | 2.86x | 4.6 MiB | ok |


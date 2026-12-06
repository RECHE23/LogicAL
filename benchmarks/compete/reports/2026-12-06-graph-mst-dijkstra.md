# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-06 21:50 UTC
- **Host:** Linux-7.0.14-32-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 120 s, repetitions = 3 (median), smoke = False, sat-group = main, graph-group = all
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
| graph | 55 | 55/55 | boost, lemon, networkx, igraph, networkit | 0.45x | 0 | 3 |

## Graphs (SNAP)

| Instance | Answer | logical | boost | lemon | networkx | igraph | networkit | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `ca-GrQc:bfs` | `reached=4158,dist_sum=17675` | 118 us | 181 us | 255 us | 2.12 ms | 1.12 ms | 831 us | 0.65x | 5.7 MiB | ok |
| `ca-GrQc:scc` | `count=355,max_size=4158` | 279 us | 522 us | 712 us | 6.61 ms | 1.84 ms | 515 us | 0.54x | 5.7 MiB | ok |
| `ca-GrQc:wcc` | `count=355,max_size=4158` | 145 us | 267 us | 407 us | 3.79 ms | 791 us | 3.52 ms | 0.55x | 5.7 MiB | ok |
| `ca-GrQc:cc` | `count=355,max_size=4158` | 103 us | 321 us | 272 us | 2.46 ms | 746 us | 391 us | 0.38x | 5.7 MiB | ok |
| `ca-GrQc:dijkstra` | `reached=4158,dist_sum=448364` | 451 us | 580 us | 661 us | 9.67 ms | 2.31 ms | 1.26 ms | 0.78x | 5.7 MiB | ok |
| `ca-GrQc:mst` | `edges=4887,weight=148879` | 233 us | 2.24 ms | 871 us | 23.09 ms | 2.74 ms | — | 0.27x | 5.7 MiB | ok |
| `ca-GrQc:bridges` | `bridges=1142` | 459 us | 1.09 ms | 754 us | 68.36 ms | 2.06 ms | — | 0.61x | 5.7 MiB | ok |
| `ca-GrQc:maxflow` | `flow=3300` | 643 us | 2.17 ms | 726 us | 101.80 ms | 2.25 ms | — | 0.89x | 5.9 MiB | ok |
| `ca-GrQc:matching` | `size=2329` | 503 us | 4.61 ms | 1.03 ms | 5.240 s | — | — | 0.49x | 5.7 MiB | ok |
| `ca-GrQc:bipartite_matching` | `size=4825` | 1.06 ms | 14.99 ms | 1.90 ms | 48.85 ms | 2.67 ms | — | 0.56x | 5.7 MiB | ok |
| `soc-Epinions1:bfs` | `reached=47676` | 1.49 ms | 3.31 ms | 4.18 ms | 33.30 ms | 13.98 ms | 11.05 ms | 0.45x | 37.4 MiB | ok |
| `soc-Epinions1:scc` | `count=42176,max_size=32223` | 4.64 ms | 9.20 ms | 18.29 ms | 111.68 ms | 27.30 ms | 15.15 ms | 0.50x | 37.4 MiB | ok |
| `soc-Epinions1:wcc` | `count=2,max_size=75877` | 2.18 ms | 3.29 ms | 15.35 ms | 65.92 ms | 16.23 ms | 6.48 ms | 0.66x | 37.4 MiB | ok |
| `soc-Epinions1:cc` | `count=2,max_size=75877` | 1.84 ms | 7.13 ms | 10.21 ms | 44.07 ms | 11.20 ms | 3.64 ms | 0.51x | 39.8 MiB | ok |
| `soc-Epinions1:dijkstra` | `reached=47676` | 7.06 ms | 12.57 ms | 11.11 ms | 161.25 ms | 33.25 ms | 19.29 ms | 0.63x | 37.4 MiB | ok |
| `soc-Epinions1:mst` | `edges=75877,weight=2701128` | 8.01 ms | 173.44 ms | 33.75 ms | 706.61 ms | 74.76 ms | — | 0.24x | 39.8 MiB | ok |
| `soc-Epinions1:bridges` | `bridges=38679` | 10.77 ms | 45.71 ms | 27.56 ms | 1.771 s | 42.69 ms | — | 0.39x | 39.7 MiB | ok |
| `soc-Epinions1:maxflow` | `flow=16157` | 36.00 ms | 194.37 ms | 433.57 ms | 5.411 s | 115.68 ms | — | 0.31x | 37.9 MiB | ok |
| `soc-Epinions1:bipartite_matching` | `size=34252` | 25.46 ms | 639.21 ms | 23.89 ms | 1.319 s | 41.83 ms | — | 1.07x | 37.4 MiB | ok |
| `web-Stanford:bfs` | `reached=218048` | 12.38 ms | 26.96 ms | 36.21 ms | 221.75 ms | 65.49 ms | 61.29 ms | 0.46x | 162.8 MiB | ok |
| `web-Stanford:scc` | `count=29914,max_size=150532` | 31.56 ms | 62.35 ms | 137.98 ms | 537.20 ms | 153.66 ms | 69.80 ms | 0.51x | 162.9 MiB | ok |
| `web-Stanford:wcc` | `count=365,max_size=255265` | 12.41 ms | 21.13 ms | 120.85 ms | 413.59 ms | 102.72 ms | 49.52 ms | 0.59x | 162.8 MiB | ok |
| `web-Stanford:cc` | `count=365,max_size=255265` | 10.89 ms | 48.56 ms | 83.05 ms | 298.94 ms | 81.33 ms | 31.36 ms | 0.35x | 175.6 MiB | ok |
| `web-Stanford:dijkstra` | `reached=218048` | 42.01 ms | 81.46 ms | 80.76 ms | 951.42 ms | 204.65 ms | 106.15 ms | 0.52x | 162.9 MiB | ok |
| `web-Stanford:mst` | `edges=281538,weight=5548504` | 40.59 ms | 1.396 s | 275.03 ms | 4.082 s | 1.503 s | — | 0.15x | 176.3 MiB | ok |
| `web-Stanford:bridges` | `bridges=27344` | 89.92 ms | 254.11 ms | 199.25 ms | 9.221 s | 311.48 ms | — | 0.45x | 175.6 MiB | ok |
| `web-Stanford:maxflow` | `flow=5` | 61.40 ms | 542.44 ms | 40.096 s | 16.530 s | 472.45 ms | — | 0.13x | 162.9 MiB | ok |
| `web-Stanford:bipartite_matching` | `size=192557` | 214.99 ms | TIMEOUT | 301.58 ms | 48.322 s | 355.76 ms | — | 0.71x | 162.9 MiB | ok |
| `roadNet-CA:bfs` | `reached=1957027` | 56.47 ms | 112.87 ms | 98.48 ms | 1.094 s | 433.72 ms | 334.97 ms | 0.57x | 412.9 MiB | ok |
| `roadNet-CA:scc` | `count=2638,max_size=1957027` | 84.75 ms | 222.21 ms | 242.68 ms | 2.061 s | 696.49 ms | 176.45 ms | 0.48x | 413.0 MiB | ok |
| `roadNet-CA:wcc` | `count=2638,max_size=1957027` | 46.14 ms | 71.16 ms | 116.69 ms | 1.534 s | 287.71 ms | 165.25 ms | 0.65x | 413.0 MiB | ok |
| `roadNet-CA:cc` | `count=2638,max_size=1957027` | 36.78 ms | 166.91 ms | 78.28 ms | 961.59 ms | 250.25 ms | 103.90 ms | 0.47x | 413.0 MiB | ok |
| `roadNet-CA:dijkstra` | `reached=1957027` | 154.98 ms | 403.02 ms | 345.92 ms | 3.834 s | 1.129 s | 649.24 ms | 0.45x | 412.9 MiB | ok |
| `roadNet-CA:mst` | `edges=1962568` | 106.72 ms | 2.202 s | 489.66 ms | 8.900 s | 2.938 s | — | 0.22x | 412.9 MiB | ok |
| `roadNet-CA:bridges` | `bridges=376517` | 122.62 ms | 525.11 ms | 231.01 ms | 18.853 s | 708.64 ms | — | 0.53x | 413.0 MiB | ok |
| `roadNet-CA:maxflow` | `flow=338` | 138.34 ms | 908.96 ms | 220.87 ms | 26.148 s | 557.59 ms | — | 0.63x | 418.2 MiB | ok |
| `roadNet-CA:bipartite_matching` | `size=1913589` | 1.266 s | TIMEOUT | 2.234 s | 48.493 s | 2.654 s | — | 0.57x | 412.8 MiB | ok |
| `web-Google:bfs` | `reached=600493` | 50.53 ms | 76.62 ms | 110.89 ms | 641.33 ms | 224.50 ms | 182.38 ms | 0.66x | 361.6 MiB | ok |
| `web-Google:scc` | `count=371764,max_size=434818` | 129.88 ms | 197.66 ms | 395.02 ms | 1.686 s | 562.95 ms | 342.59 ms | 0.66x | 361.5 MiB | ok |
| `web-Google:wcc` | `count=2746,max_size=855802` | 44.44 ms | 76.65 ms | 307.16 ms | 1.371 s | 336.61 ms | 185.37 ms | 0.58x | 361.5 MiB | ok |
| `web-Google:cc` | `count=2746,max_size=855802` | 40.04 ms | 164.04 ms | 256.48 ms | 1.003 s | 278.11 ms | 125.76 ms | 0.32x | 388.5 MiB | ok |
| `web-Google:dijkstra` | `reached=600493` | 137.85 ms | 261.79 ms | 227.88 ms | 3.229 s | 662.18 ms | 343.57 ms | 0.60x | 361.5 MiB | ok |
| `web-Google:mst` | `edges=872967,weight=20665980` | 99.83 ms | 3.443 s | 836.22 ms | 11.190 s | 13.466 s | — | 0.12x | 388.4 MiB | ok |
| `web-Google:bridges` | `bridges=164659` | 311.40 ms | 843.07 ms | 657.91 ms | 23.885 s | 1.132 s | — | 0.47x | 388.5 MiB | ok |
| `web-Google:maxflow` | `flow=80` | 305.78 ms | 2.435 s | 18.465 s | 53.361 s | 2.156 s | — | 0.14x | 361.5 MiB | ok |
| `web-Google:bipartite_matching` | `size=453105` | 571.97 ms | TIMEOUT | 906.93 ms | 34.596 s | 869.80 ms | — | 0.66x | 361.5 MiB | ok |
| `com-Youtube:bfs` | `reached=156626` | 4.96 ms | 8.77 ms | 15.02 ms | 76.63 ms | 136.63 ms | 62.99 ms | 0.57x | 217.4 MiB | ok |
| `com-Youtube:scc` | `count=1134890,max_size=1` | 70.91 ms | 118.71 ms | 99.12 ms | 1.687 s | 467.32 ms | 669.85 ms | 0.72x | 217.4 MiB | ok |
| `com-Youtube:wcc` | `count=1,max_size=1134890` | 24.79 ms | 37.14 ms | 169.90 ms | 1.004 s | 194.04 ms | 120.27 ms | 0.67x | 217.4 MiB | ok |
| `com-Youtube:cc` | `count=1,max_size=1134890` | 24.69 ms | 135.53 ms | 171.61 ms | 799.66 ms | 186.73 ms | 70.48 ms | 0.35x | 240.2 MiB | ok |
| `com-Youtube:dijkstra` | `reached=156626` | 16.55 ms | 34.66 ms | 28.88 ms | 290.10 ms | 152.97 ms | 79.22 ms | 0.57x | 217.4 MiB | ok |
| `com-Youtube:mst` | `edges=1134889` | 74.18 ms | 2.353 s | 488.27 ms | 7.389 s | 2.095 s | — | 0.15x | 275.9 MiB | ok |
| `com-Youtube:bridges` | `bridges=667090` | 235.10 ms | 654.21 ms | 543.41 ms | 18.485 s | 843.69 ms | — | 0.43x | 240.2 MiB | ok |
| `com-Youtube:maxflow` | `flow=5175` | 58.54 ms | 389.92 ms | 236.01 ms | 18.291 s | 364.69 ms | — | 0.25x | 226.5 MiB | ok |
| `com-Youtube:bipartite_matching` | `size=342059` | 169.88 ms | 43.604 s | 428.05 ms | 9.109 s | 598.56 ms | — | 0.40x | 217.4 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [graph] web-Stanford:bipartite_matching / boost: TIMEOUT
- [graph] roadNet-CA:bipartite_matching / boost: TIMEOUT
- [graph] web-Google:bipartite_matching / boost: TIMEOUT

# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-06 01:51 UTC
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
| graph | 55 | 55/55 | boost, lemon, networkx, igraph, networkit | 0.78x | 0 | 3 |

## Graphs (SNAP)

| Instance | Answer | logical | boost | lemon | networkx | igraph | networkit | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `ca-GrQc:bfs` | `reached=4158,dist_sum=17675` | 111 us | 178 us | 253 us | 2.16 ms | 1.09 ms | 779 us | 0.62x | 5.7 MiB | ok |
| `ca-GrQc:scc` | `count=355,max_size=4158` | 304 us | 473 us | 697 us | 6.27 ms | 1.83 ms | 498 us | 0.64x | 5.7 MiB | ok |
| `ca-GrQc:wcc` | `count=355,max_size=4158` | 143 us | 233 us | 418 us | 3.60 ms | 825 us | 494 us | 0.61x | 5.7 MiB | ok |
| `ca-GrQc:cc` | `count=355,max_size=4158` | 105 us | 298 us | 263 us | 2.63 ms | 762 us | 350 us | 0.40x | 5.7 MiB | ok |
| `ca-GrQc:dijkstra` | `reached=4158,dist_sum=448364` | 827 us | 592 us | 643 us | 9.29 ms | 2.33 ms | 1.24 ms | 1.40x | 5.7 MiB | ok |
| `ca-GrQc:mst` | `edges=4887,weight=148879` | 1.11 ms | 2.24 ms | 863 us | 22.18 ms | 2.79 ms | — | 1.29x | 5.7 MiB | ok |
| `ca-GrQc:bridges` | `bridges=1142` | 454 us | 1.10 ms | 754 us | 65.73 ms | 2.08 ms | — | 0.60x | 5.7 MiB | ok |
| `ca-GrQc:maxflow` | `flow=3300` | 5.16 ms | 2.25 ms | 700 us | 97.20 ms | 2.22 ms | — | 7.38x | 6.3 MiB | ok |
| `ca-GrQc:matching` | `size=2329` | 13.53 ms | 5.11 ms | 1.09 ms | 5.121 s | — | — | 12.44x | 5.7 MiB | ok |
| `ca-GrQc:bipartite_matching` | `size=4825` | 1.06 ms | 15.38 ms | 1.96 ms | 48.99 ms | 2.67 ms | — | 0.54x | 5.7 MiB | ok |
| `soc-Epinions1:bfs` | `reached=47676` | 1.57 ms | 3.32 ms | 4.22 ms | 33.41 ms | 15.29 ms | 11.08 ms | 0.47x | 37.4 MiB | ok |
| `soc-Epinions1:scc` | `count=42176,max_size=32223` | 4.32 ms | 9.04 ms | 18.22 ms | 112.66 ms | 27.97 ms | 15.33 ms | 0.48x | 37.4 MiB | ok |
| `soc-Epinions1:wcc` | `count=2,max_size=75877` | 2.18 ms | 3.33 ms | 15.14 ms | 64.35 ms | 16.18 ms | 6.43 ms | 0.66x | 37.4 MiB | ok |
| `soc-Epinions1:cc` | `count=2,max_size=75877` | 1.86 ms | 7.02 ms | 11.86 ms | 44.37 ms | 11.22 ms | 3.55 ms | 0.52x | 39.8 MiB | ok |
| `soc-Epinions1:dijkstra` | `reached=47676` | 13.01 ms | 12.49 ms | 10.95 ms | 161.03 ms | 33.39 ms | 19.10 ms | 1.19x | 37.4 MiB | ok |
| `soc-Epinions1:mst` | `edges=75877,weight=2701128` | 40.84 ms | 174.26 ms | 34.13 ms | 702.63 ms | 70.89 ms | — | 1.20x | 39.8 MiB | ok |
| `soc-Epinions1:bridges` | `bridges=38679` | 10.66 ms | 45.88 ms | 25.78 ms | 1.775 s | 42.86 ms | — | 0.41x | 39.8 MiB | ok |
| `soc-Epinions1:maxflow` | `flow=16157` | 93.90 ms | 199.83 ms | 432.71 ms | 5.363 s | 113.93 ms | — | 0.82x | 45.4 MiB | ok |
| `soc-Epinions1:bipartite_matching` | `size=34252` | 26.27 ms | 669.59 ms | 23.80 ms | 1.314 s | 42.47 ms | — | 1.10x | 37.4 MiB | ok |
| `web-Stanford:bfs` | `reached=218048` | 12.36 ms | 26.79 ms | 37.04 ms | 225.26 ms | 65.44 ms | 60.43 ms | 0.46x | 162.9 MiB | ok |
| `web-Stanford:scc` | `count=29914,max_size=150532` | 31.50 ms | 61.85 ms | 138.79 ms | 532.02 ms | 151.41 ms | 73.70 ms | 0.51x | 162.9 MiB | ok |
| `web-Stanford:wcc` | `count=365,max_size=255265` | 12.96 ms | 22.18 ms | 121.19 ms | 417.63 ms | 103.68 ms | 49.26 ms | 0.58x | 162.9 MiB | ok |
| `web-Stanford:cc` | `count=365,max_size=255265` | 10.86 ms | 47.66 ms | 82.32 ms | 294.68 ms | 80.63 ms | 30.83 ms | 0.35x | 175.6 MiB | ok |
| `web-Stanford:dijkstra` | `reached=218048` | 70.13 ms | 81.72 ms | 80.03 ms | 963.46 ms | 207.13 ms | 106.02 ms | 0.88x | 162.9 MiB | ok |
| `web-Stanford:mst` | `edges=281538,weight=5548504` | 348.61 ms | 1.411 s | 280.32 ms | 4.014 s | 1.455 s | — | 1.24x | 175.6 MiB | ok |
| `web-Stanford:bridges` | `bridges=27344` | 73.56 ms | 259.95 ms | 200.86 ms | 9.190 s | 310.89 ms | — | 0.37x | 175.6 MiB | ok |
| `web-Stanford:maxflow` | `flow=5` | 208.50 ms | 543.62 ms | 39.966 s | 14.206 s | 473.19 ms | — | 0.44x | 190.2 MiB | ok |
| `web-Stanford:bipartite_matching` | `size=192557` | 214.44 ms | TIMEOUT | 305.83 ms | 48.780 s | 353.09 ms | — | 0.70x | 162.9 MiB | ok |
| `roadNet-CA:bfs` | `reached=1957027` | 55.06 ms | 124.05 ms | 113.90 ms | 1.035 s | 433.54 ms | 331.10 ms | 0.48x | 413.0 MiB | ok |
| `roadNet-CA:scc` | `count=2638,max_size=1957027` | 86.54 ms | 221.36 ms | 238.52 ms | 2.050 s | 683.94 ms | 176.10 ms | 0.49x | 413.0 MiB | ok |
| `roadNet-CA:wcc` | `count=2638,max_size=1957027` | 45.82 ms | 71.04 ms | 116.13 ms | 1.540 s | 289.03 ms | 165.40 ms | 0.64x | 413.0 MiB | ok |
| `roadNet-CA:cc` | `count=2638,max_size=1957027` | 36.57 ms | 165.05 ms | 78.84 ms | 922.56 ms | 246.76 ms | 103.84 ms | 0.46x | 413.0 MiB | ok |
| `roadNet-CA:dijkstra` | `reached=1957027` | 303.54 ms | 405.56 ms | 343.52 ms | 3.789 s | 1.188 s | 650.89 ms | 0.88x | 413.0 MiB | ok |
| `roadNet-CA:mst` | `edges=1962568` | 581.14 ms | 2.208 s | 489.02 ms | 8.918 s | 2.864 s | — | 1.19x | 413.0 MiB | ok |
| `roadNet-CA:bridges` | `bridges=376517` | 121.18 ms | 524.72 ms | 226.08 ms | 18.803 s | 709.78 ms | — | 0.54x | 413.0 MiB | ok |
| `roadNet-CA:maxflow` | `flow=338` | 22.636 s | 911.37 ms | 221.64 ms | 26.271 s | 554.34 ms | — | 102.13x | 485.7 MiB | ok |
| `roadNet-CA:bipartite_matching` | `size=1913589` | 1.275 s | TIMEOUT | 2.225 s | 48.474 s | 2.682 s | — | 0.57x | 412.9 MiB | ok |
| `web-Google:bfs` | `reached=600493` | 59.57 ms | 93.54 ms | 109.58 ms | 642.84 ms | 227.04 ms | 181.95 ms | 0.64x | 361.6 MiB | ok |
| `web-Google:scc` | `count=371764,max_size=434818` | 128.53 ms | 194.82 ms | 400.20 ms | 1.673 s | 560.46 ms | 348.94 ms | 0.66x | 361.6 MiB | ok |
| `web-Google:wcc` | `count=2746,max_size=855802` | 43.59 ms | 74.77 ms | 299.89 ms | 1.369 s | 332.46 ms | 190.01 ms | 0.58x | 361.6 MiB | ok |
| `web-Google:cc` | `count=2746,max_size=855802` | 42.53 ms | 165.01 ms | 255.78 ms | 997.57 ms | 282.05 ms | 118.75 ms | 0.36x | 388.6 MiB | ok |
| `web-Google:dijkstra` | `reached=600493` | 234.78 ms | 266.42 ms | 223.88 ms | 3.161 s | 646.42 ms | 347.30 ms | 1.05x | 361.6 MiB | ok |
| `web-Google:mst` | `edges=872967,weight=20665980` | 888.88 ms | 3.402 s | 840.03 ms | 11.109 s | 13.332 s | — | 1.06x | 388.6 MiB | ok |
| `web-Google:bridges` | `bridges=164659` | 303.99 ms | 842.93 ms | 652.49 ms | 24.079 s | 1.126 s | — | 0.47x | 388.6 MiB | ok |
| `web-Google:maxflow` | `flow=80` | 1.259 s | 2.414 s | 18.260 s | 53.062 s | 2.159 s | — | 0.58x | 425.1 MiB | ok |
| `web-Google:bipartite_matching` | `size=453105` | 561.21 ms | TIMEOUT | 905.23 ms | 34.348 s | 864.42 ms | — | 0.65x | 361.5 MiB | ok |
| `com-Youtube:bfs` | `reached=156626` | 4.91 ms | 8.84 ms | 14.85 ms | 85.33 ms | 139.47 ms | 61.65 ms | 0.56x | 217.5 MiB | ok |
| `com-Youtube:scc` | `count=1134890,max_size=1` | 71.19 ms | 116.59 ms | 98.74 ms | 1.699 s | 466.79 ms | 663.74 ms | 0.72x | 217.5 MiB | ok |
| `com-Youtube:wcc` | `count=1,max_size=1134890` | 24.93 ms | 37.03 ms | 167.34 ms | 984.70 ms | 189.95 ms | 116.52 ms | 0.67x | 217.5 MiB | ok |
| `com-Youtube:cc` | `count=1,max_size=1134890` | 25.17 ms | 134.34 ms | 170.04 ms | 770.00 ms | 186.08 ms | 71.82 ms | 0.35x | 240.3 MiB | ok |
| `com-Youtube:dijkstra` | `reached=156626` | 29.99 ms | 33.93 ms | 29.01 ms | 282.27 ms | 152.46 ms | 77.97 ms | 1.03x | 217.5 MiB | ok |
| `com-Youtube:mst` | `edges=1134889` | 596.27 ms | 2.361 s | 482.29 ms | 7.294 s | 2.093 s | — | 1.24x | 240.3 MiB | ok |
| `com-Youtube:bridges` | `bridges=667090` | 225.75 ms | 645.12 ms | 524.72 ms | 18.446 s | 842.76 ms | — | 0.43x | 240.3 MiB | ok |
| `com-Youtube:maxflow` | `flow=5175` | 207.37 ms | 385.83 ms | 233.23 ms | 18.299 s | 357.93 ms | — | 0.89x | 264.0 MiB | ok |
| `com-Youtube:bipartite_matching` | `size=342059` | 168.73 ms | 38.579 s | 339.10 ms | 8.825 s | 586.07 ms | — | 0.50x | 217.5 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [graph] web-Stanford:bipartite_matching / boost: TIMEOUT
- [graph] roadNet-CA:bipartite_matching / boost: TIMEOUT
- [graph] web-Google:bipartite_matching / boost: TIMEOUT

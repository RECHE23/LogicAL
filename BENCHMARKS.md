# Benchmarks

Timings of LogicAL's Python binding against PySAT and networkx, measured in one process on the same instances, every
answer checked against the others (`benchmarks/py_bench_compare.py`). They inform; they never gate. The C++ benchmarks
(`make bench`) and the driver-based comparisons (`make bench-compare`) are separate.

- **Date:** 2026-12-03
- **Machine:** AMD Ryzen 5 2600 (6 cores, 12 threads), 16 GB, Ubuntu 26.04, Linux 7.0; other builds were running on
  the machine during the measurement, so single numbers can be off by tens of percent.
- **Compiler:** GCC 15.2 (`-O2`, the flags of `setup.py`), the abi3 extension built by `make python`.
- **Python:** CPython 3.14.4; PySAT 1.9.dev25 (CaDiCaL 1.5.3, MiniSat 2.2), networkx 3.7.

Reproduce with `PYTHONPATH=python .venv/bin/python benchmarks/py_bench_compare.py` (`--quick` for smaller instances).

## Satisfiability

Each time counts loading the clauses into a new solver and solving; random 3-SAT at the threshold ratio 4.26.

| SAT workload | LogicAL | PySAT CaDiCaL 1.5.3 | PySAT MiniSat 2.2 |
| --- | ---: | ---: | ---: |
| random 3-SAT n=150, 10 formulas (5 SAT) | 184.3 ms | 341.2 ms | 96.9 ms |
| random 3-SAT n=200, 10 formulas (6 SAT) | 1.26 s | 1.40 s | 1.06 s |
| random 3-SAT n=250, 10 formulas (3 SAT) | 14.61 s | 28.28 s | 29.03 s |
| pigeonhole PHP(9, 8) (UNSAT) | 176.6 ms | 305.7 ms | 136.9 ms |
| pigeonhole PHP(10, 9) (UNSAT) | 1.45 s | 5.99 s | 3.99 s |
| 200 solves under assumptions, n=200 (127 SAT) | 6.81 s | 20.94 s | 3.04 s |

On these small, hard random and pigeonhole formulas LogicAL's solver is in the same range as MiniSat and CaDiCaL:
ahead on the hardest ones measured, behind MiniSat on the easier ones and on incremental solving under assumptions
(about twice MiniSat's time there). CaDiCaL's strength (inprocessing, large industrial formulas) is not exercised by
these instances; nothing here says LogicAL competes with it on those.

## Graphs

A random G(n, m) with m = 4n and integer weights in [1, 100]; each library on its own graph type, built beforehand.
LogicAL's best of three runs, networkx's one run.

| Graph workload | LogicAL | networkx | speed-up |
| --- | ---: | ---: | ---: |
| build Graph + DiGraph, n=100000, m=400000 | 335.7 ms | | |
| convert a networkx Graph, n=100000 | 1.35 s | | |
| BFS (vertices reached), n=100000, m=400000 | 55.7 ms | 989.9 ms | 18x |
| connected components, n=100000, m=400000 | 18.9 ms | 470.0 ms | 25x |
| strongly connected components, n=100000, m=400000 | 52.1 ms | 767.4 ms | 15x |
| Dijkstra, one source, n=100000, m=400000 | 98.9 ms | 1.25 s | 13x |
| Bellman-Ford, one source, n=100000, m=400000 | 118.1 ms | 2.27 s | 19x |
| minimum spanning tree (weight), n=100000, m=400000 | 309.0 ms | 3.37 s | 11x |
| maximum flow value, n=100000, m=400000 | 317.9 ms | 7.37 s | 23x |
| bridges, n=100000, m=400000 | 90.0 ms | 4.91 s | 55x |
| articulation points, n=100000, m=400000 | 36.1 ms | 1.15 s | 32x |
| greedy colouring (largest first), n=100000, m=400000 | 72.2 ms | 555.8 ms | 8x |
| transitive closure, n=2000, m=6000 | 302.0 ms | 65.86 s | 218x |
| maximum matching (blossom), n=3000, m=9000 | 11.0 ms | 8.26 s | 748x |
| bipartite matching (Hopcroft-Karp), 20000 + 20000, m=80000 | 68.6 ms | 1.67 s | 24x |
| maximum clique, G(200, 0.3) | 6.4 ms | 218.1 ms | 34x |

The algorithm times include turning the answer into Python objects (a dict of 100 000 distances, say). Passing a
networkx graph to a `logical.graph` function converts it on every call, which costs more than most algorithms: build a
`Graph` once (`Graph(nx_graph)`) and reuse it.

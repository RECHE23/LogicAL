# Benchmarks

Timings of LogicAL's Python binding against PySAT, networkx, OR-Tools CP-SAT and plain Python, measured in one process on the same instances, every
answer checked against the others (`benchmarks/py_bench_compare.py`). They inform; they never gate. The C++ benchmarks
(`make bench`) and the driver-based comparisons (`make bench-compare`) are separate.

- **Date:** 2026-12-03
- **Machine:** AMD Ryzen 5 2600 (6 cores, 12 threads), 16 GB, Ubuntu 26.04, Linux 7.0; other builds were running on
  the machine during the measurement, so single numbers can be off by tens of percent.
- **Compiler:** GCC 15.2 (`-O2`, the flags of `setup.py`), the abi3 extension built by `make python`.
- **Python:** CPython 3.14.4; PySAT 1.9.dev25 (CaDiCaL 1.5.3, MiniSat 2.2), networkx 3.7, OR-Tools CP-SAT (one
  worker).

Reproduce with `PYTHONPATH=python .venv/bin/python benchmarks/py_bench_compare.py` (`--quick` for smaller instances,
`--only sat|graph|csp|logic` for one family).

## Native head-to-head (standard instances)

LogicAL's C++ against the reference native tools of each field, on standard instance sets, every answer checked
(SAT models verified, Prolog solution counts, graph results, Datalog relation hashes, CSP statuses and objectives): `make compete` in
`benchmarks/compete/` (see its README). The full tables are in `benchmarks/compete/reports/`. Two opt-in groups go
further: 30 SAT Competition 2022–2024 instances (`--sat-group competition`) and three larger SNAP graphs
(`--graph-group large`).

- **Date:** 2026-12-05, unless a row gives its own. **Machine:** Intel i7-9700T, 4 cores of an LXC container, 8 GB, Linux 7.0; GCC 15 `-O2`.
- **Method:** median of 3 runs, 60 s timeout (graphs 120 s). SAT and Datalog: wall clock of each process (parse, solve, output) for
  every tool. Graphs: the algorithm alone, the graph already loaded, for every tool. Prolog: the query alone, the
  program already consulted, for both. Soufflé is measured twice: interpreted, and compiled to C++ ahead of time
  (compilation not timed). CSP: each solver's FlatZinc executable on its own flattened model (flattening not timed),
  Gecode and CP-SAT on one thread.

| Domain | Instances | Competitors | LogicAL / best (geomean) | Disagreements |
| --- | ---: | --- | ---: | ---: |
| SAT: SATLIB uf250, flat200, logistics, bmc, pigeonhole, parity, sgen (2026-12-26, 120 s, 1 run) | 55 | Kissat 4.0.3, CaDiCaL 2.1.3, MiniSat 2.2 | 0.99x | 0 |
| SAT: 11 held-out SATLIB families (uf200, uuf200, flat150, ais, bw_large, qg, hanoi, ii, jnh, ssa, bf, dubois; 2026-12-26) | 37 | the same | 1.25x | 0 |
| SAT Competition 2022–2024 (opt-in group, 2026-12-26), 120 s timeout, 1 run | 30 | the same | 27 solved (Kissat 22, CaDiCaL 20, MiniSat 11) | 0 |
| SAT Competition, the same 30: 4-thread `sat::portfolio` against one LogicAL solver (2026-12-25) | 30 | LogicAL, 1 thread | 29 solved (27) | 0 |
| MaxSAT Evaluation 2023 exact track, 249-instance sample, 60 s (2026-12-25) | 249 | RC2 (PySAT 1.9) | 161 optima (RC2 168); 0.84x on the 159 both prove | 0 |
| Pseudo-Boolean Competition 2025 OPT-LIN, 60 s (2026-12-16) | 315 | RoundingSat | 67 optima (61); 0.58x on the 49 both prove | 0 |
| Pseudo-Boolean Competition 2025 DEC-LIN, 60 s (2026-12-14) | 267 | RoundingSat | 101 solved (70); 0.29x on the 69 both solve | 0 |
| ASP Competition 2015 and 2017: the 3 smallest instances of each family, 60 s (2026-12-26) | 87 | clingo 5.8.3 | 55 solved (clingo 57); 1.01x on the 53 both solve | 0 |
| ASP Competition 2015 and 2017: the instances at 50, 75 and 95 % of each family's size order, 120 s (2026-12-27) | 87 | clingo 5.8.3 | 33 solved (clingo 25); 0.57x on the 25 both solve | 0 |
| Graphs: SNAP ca-GrQc, soc-Epinions1, web-Stanford; 10 algorithms | 28 | Boost.Graph 1.90, LEMON 1.3.1, igraph 1.0, networkit 11.3, networkx 3.7 | 0.47x | 0 |
| Graphs: SNAP roadNet-CA, web-Google, com-Youtube (opt-in group); 9 algorithms | 27 | the same | 0.43x | 0 |
| Prolog: van Roy / SWI bench suite | 18 | SWI-Prolog 9.2.9 | 0.52x | 0 |
| Prolog: 6 held-out programs of the same suite (chat_parser, browse, boyer, nand, fib, perfect) | 6 | SWI-Prolog 9.2.9 | 0.70x | 0 |
| Datalog: transitive closure, same generation on SNAP; Soufflé examples | 10 | Soufflé 2.5 (interpreted and compiled) | 0.71x | 0 |
| CSP: MiniZinc Challenge 2022–2025, 25 instances of 19 problems (2026-12-28) | 25 | Gecode 6.6, Chuffed 0.14, OR-Tools CP-SAT 9.15 | 1.20x (24 solved) | 0 |
| CSP: 16 held-out MiniZinc Challenge instances (first 4 other problems of each year; 2026-12-28) | 16 | the same | 0.29x (6 solved; Gecode 4, Chuffed 6, CP-SAT 6) | 0 |

Below 1 LogicAL is faster than the best competitor. What the numbers say:

- **SAT:** 0.99x the best solver's time on the main SATLIB suite (1.19x on 2026-12-07, 1.47x before the
  focused/stable modes and tiered learnt clauses became the default): ahead of every solver on pigeonhole (hole10
  1.7 s against Kissat's 6.1 s), sgen UNSAT and 15 of the 20 random uf250 formulas, behind on parity and on
  satisfiable sgen, whose times vary widely from one solver to the next (sgen1-sat-120: MiniSat 10 ms, LogicAL
  4.3 s). On the held-out families, each solved by LogicAL in under 0.4 s, 1.25x (1.03x on 2026-12-07): at these
  millisecond times a single run is mostly noise, and the A/B runs of each change use the median of several.
- **SAT Competition:** selected beforehand as instances Kissat solves in 1–60 s on the competition hardware.
  LogicAL now solves 27 of 30 in 120 s (17 on 2026-12-07, 13 before), ahead of Kissat (22), CaDiCaL (20) and
  MiniSat (11); PAR-2 1447 s against 2655 s, 2891 s and 5105 s; 0.90x the best time per instance. It is the fastest
  of the four on the hardware miters (0.10–0.20x Kissat), clique and knights tour, and behind on production
  planning (PRP_20_40, 15x CaDiCaL), two argumentation instances and automata synchronisation; it does not solve
  satcoin-genesis (CaDiCaL 0.6 s) nor the Ascon instance (MiniSat 72 s). These 30 instances have guided the SAT
  work since 2026-12-07, so they are no longer a held-out measure; the 2027 SAT Competition will be one. The 4-thread
  portfolio (`sat::portfolio`, `sat_runner --threads 4`) solves 29 against 27 for one solver, PAR-2 864 s against
  1460 s, 0.72x the time on the 26 both solve, at up to three times the memory (each member copies the formula).
- **MaxSAT:** the core-guided OLL solver (`maxsat_solver`) proves 161 optima of the 249-instance sample against
  RC2's 168, no cost differing, 0.84x RC2's time on the 159 both prove (most take under 0.1 s; 0.93x with times
  floored at 0.1 s). It alone proves CircuitDebugging wb-debug and a metro instance; RC2 alone proves nine, among
  them CircuitTraceCompaction (two), protein (three) and drmx geffe.
- **Pseudo-Boolean:** on the linear optimisation instances of the 2025 competition, the hybrid search proves 67
  optima against RoundingSat's 61, about 1.7x faster on those both prove, and finds a model for 205 against 183,
  the better objective on 93 against 74; where both have a model, LogicAL's objective is still 1.26x RoundingSat's
  in geometric mean. On the decision instances, native PB propagation solves 101 against 70, 0.29x the time on the
  69 both solve, PAR-2 20 725 s against 24 269 s.
- **ASP:** the grounder and solver of `logical::asp` against clingo on the 2015 and 2017 competition encodings,
  each process capped at 4 GiB of address space (clingo 6 GiB on the smallest instances). On those, 55 solved
  against clingo's 57, level in time (1.01x) on the 53 both solve (clingo's times measured on 2026-12-23, same
  machine). On the medium and large ones, the better of the linear
  and core-guided searches (the two that `minimise_race` and Python's `optimum(strategy="race")` run side by side;
  30 for the linear one alone) solves 33 against clingo's 25, 0.57x clingo's time on the 25 both solve: ahead on
  MaxSAT encodings, graph colouring, partner units and crossing minimisation, behind on combined configuration,
  graceful graphs and Sokoban. The 10 it cannot attempt exceed the default grounding size (`max_size`, raised by
  the caller). Since 2026-12-25, a leaner translation and ground rules held in one array have removed the memory
  failures on Nomistery 0029 and a SteinerTree instance, which now time out as they do in clingo; since
  2026-12-27, disjunctions with the same heads share one shifting, as in clasp, and the three
  QualitativeSpatialReasoning instances that ran out of memory solve (0103 in 16 s against clingo's 42 s, 0125 in
  34 s against 26 s, 0154 in 55 s where clingo times out), at a third of the former peak.
- **Graphs:** against the native C++ libraries too, LogicAL is faster on traversal, components, bridges and
  spanning trees (wcc 0.6x Boost, BFS 0.5x). Since 2026-12-06 (radix-sorted Kruskal, radix-heap Dijkstra), MST
  takes 0.12–0.27x the best of Boost and LEMON and Dijkstra 0.45–0.78x, on all six graphs (roadNet-CA: 107 ms and
  155 ms, against LEMON's 490 ms and 346 ms). Max-flow (FIFO push-relabel since
  2026-12-06) is the fastest of the six tools on all six graphs, 0.82x LEMON on ca-GrQc and 0.6x on roadNet-CA (135 ms;
  22.6 s with the former Dinic). Edmonds matching (union-find blossoms
  since 2026-12-06) is faster than LEMON and Boost on every graph, from 0.5x LEMON on ca-GrQc to 0.15x on web-Google;
  measured apart on all six graphs, since the suite runs it on ca-GrQc only. Boost and LEMON have no Hopcroft–Karp, so they are left out of `bipartite_matching`; networkit is left out
  of max-flow, its EdmondsKarp being wrong on digraphs with antiparallel arcs
  ([networkit#1702](https://github.com/networkit/networkit/issues/1702)).
- **Prolog:** 0.52x SWI-Prolog's time since the engine compiles clauses to a WAM-style bytecode (2026-12-06; 1.84x
  before, 3.29x before the work of 2026-12-05): faster than SWI on all 18 programs, from 0.82x (nreverse) to
  0.29x (crypt). On six programs of the suite set aside before that work and adapted only where the engine lacks a
  builtin (functor/arg, tabling, dynamic), it is 0.70x SWI, level on nand (1.07x) and faster on the five others.
- **Datalog:** faster than compiled Soufflé on 8 of 10 programs (0.39–0.92x), level on one (1.0x), behind on one
  (family, 1.1x), and 1.4–3.5x faster than interpreted Soufflé.
- **Constraints (MiniZinc Challenge):** through the FlatZinc front-end (`minizinc --solver logical`, i.e. `csp_runner`
  with its default options), measured on 2026-12-28 at be40a10, with the large neighbourhood search that `csp_runner`
  now runs by default (`--no-lns` turns it off); the competitors' times are those of 2026-12-07, on the same machine
  with the same versions. Lazy clause generation with 1-UIP learning and activity-based search, compact-table,
  Hall-set pruning in all_different, domain-consistent binary linear equalities and FlatZinc search annotations (since
  2026-12-06): LogicAL proves 24 of 25 instances, Gecode 25, Chuffed 24, CP-SAT 23; 1.20x the best of the three per
  instance (median of 3 runs; 1.11x on 2026-12-07). Against each solver alone, on the instances both solve (geomean):
  0.33x Gecode, 0.52x Chuffed, 0.15x CP-SAT. It finds but does not prove the optimum of peacable_queens n7, and stays
  behind the best on rotating workforce (25x Gecode; 17x on 2026-12-07, before the rarer restarts under search
  annotations of 2026-12-08), mondoku 10-10-6 (14x Chuffed), hitori (12x) and portal (4.6x). Large neighbourhood
  search gives dives 1/256 of the failures until one improves the solution: proofs it does not help barely change,
  while pennies-opt n7 (8.3 s to 2.0 s) and kidney-exchange (4.1 s to 2.9 s) gain, and table-layout (0.13 s to 0.23 s)
  loses, where dives improve on early solutions and take a quarter of the failures.
  On 16 held-out instances, picked by a fixed rule before that work, it proves 6 (Gecode 4, Chuffed 6, CP-SAT 6),
  0.29x the best on the 5 that a competitor also proves (0.51x on 2026-12-07): black-hole 33 s to 4.1 s,
  arithmetic-target 11.5 s to 3.8 s (Chuffed, the only other solver to prove it, takes 23 s); evm-super-compilation,
  which no other solver proves within 60 s, in 33 s (27 s before). Of the 8 that none proves, it has the best
  objective of the four on 7, now further ahead with large neighbourhood search: cable-tree-wiring 5.15 M (5.69 M
  before; Chuffed 11.4 M), carpet-cutting 1270 (1450; Chuffed and CP-SAT 1530), cgt -181834 (-147768; CP-SAT 15428),
  aircraft-disassembly, both accap instances and gametes, the only solution found. On the eighth, blocks-world, no
  solver has a solution; LogicAL had one before the rarer restarts of 2026-12-08 and finds one with `--restart-scale
  100`, which loses elsewhere (black-hole 4.5 s to 43 s). Full tables:
  `benchmarks/compete/reports/2026-12-28-csp-lns.md` and `2026-12-28-csp-lns-heldout.md`.
  Since 2026-12-07, domains wider than 2^24 values are kept as an interval with holes (values up to ±2^52), so models
  with large costs or horizons load (aircraft-disassembly, cable-tree-wiring, community-detection, arithmetic-target
  were refused before), at no measurable cost on narrow domains (1.009x in a paired run).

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
| maximum matching (blossom), n=3000, m=9000 | 0.8 ms | 3.96 s | 5061x |
| bipartite matching (Hopcroft-Karp), 20000 + 20000, m=80000 | 68.6 ms | 1.67 s | 24x |
| maximum clique, G(200, 0.3) | 6.4 ms | 218.1 ms | 34x |

The algorithm times include turning the answer into Python objects (a dict of 100 000 distances, say). Passing a
networkx graph to a `logical.graph` function converts it on every call, which costs more than most algorithms: build a
`Graph` once (`Graph(nx_graph)`) and reuse it.

## Constraints

Each model is written the same way in `logical.csp` and CP-SAT (the N-queens diagonals as `all_different` with
offsets, SEND+MORE as one linear equality, the sudoku as 27 `all_different`, the Golomb ruler with one difference
variable per pair, `all_different` over them and one symmetry-breaking constraint); CP-SAT on one worker. Each time
counts building the model and solving; LogicAL's best of three runs. Measured on 2026-12-03, before the lazy
clause generation of 2026-12-06.

| Constraint workload | LogicAL | CP-SAT (1 worker) | speed-up |
| --- | ---: | ---: | ---: |
| 20-queens, a first solution | 2.3 ms | 21.0 ms | 8.97x |
| 50-queens, a first solution | 26.2 ms | 152.8 ms | 5.84x |
| 100-queens, a first solution | 95.5 ms | 874.0 ms | 9.15x |
| 8-queens, all 92 solutions | 9.1 ms | 36.9 ms | 4.03x |
| 10-queens, all 724 solutions | 151.4 ms | 403.3 ms | 2.66x |
| 11-queens, all 2680 solutions | 673.0 ms | 1.76 s | 2.62x |
| SEND+MORE=MONEY | 0.1 ms | 1.1 ms | 9.38x |
| sudoku (AI Escargot) | 2.0 ms | 15.2 ms | 7.78x |
| Golomb ruler, 7 marks (optimal length 25) | 7.2 ms | 17.8 ms | 2.46x |
| Golomb ruler, 8 marks (optimal length 34) | 80.4 ms | 59.7 ms | 0.74x |
| Golomb ruler, 9 marks (optimal length 44) | 876.3 ms | 470.8 ms | 0.54x |

On satisfaction problems that propagation solves almost alone, LogicAL's light search beats CP-SAT's start-up
(presolve, encoding to its SAT core). On optimisation, where CP-SAT's clause learning and lower bounds count, it is
ahead from Golomb 8 on, and the gap grows with the instance: LogicAL then had no learning, no lazy clause generation
and no LP relaxation (it still has no LP relaxation).

## Logic

(Measured before the WAM-style engine of 2026-12-06; the native figures above are current.) Naive reverse of a
30-element list (496 logical inferences each) run N times by `logical.logic.Program`, without an inference budget; and Datalog's transitive closure (`path(X, Y) :- path(X, Z), edge(Z, Y)`) of random graphs against
a semi-naive closure written with Python sets. SWI-Prolog is not installed on this machine, so the LIPS figure stands
alone.

| Logic workload | LogicAL | Python sets | speed-up |
| --- | ---: | ---: | ---: |
| nrev30 x 2000 (1 060 002 inferences): 0.7 M LIPS | 1.49 s | | |
| nrev30 x 20000 (10 600 002 inferences): 0.9 M LIPS | 11.33 s | | |
| Datalog transitive closure, n=200, m=595 (33 675 facts) | 40.6 ms | 19.0 ms | 0.47x |
| Datalog transitive closure, n=1000, m=2996 (884 541 facts) | 1.46 s | 1.17 s | 0.80x |

The C++ engine alone runs the same nrev loop at 1.4 M LIPS (measured on its own, one run): a query without a budget
runs in runs of fourfold budgets, so as to answer Ctrl-C between them, and rerunning costs up to that much again (the
first case falls just past a run's boundary). A WAM-based Prolog such as SWI-Prolog (not measured here) is built for
speed; this engine's strengths are that it is `constexpr`, bounded and embeddable. The Datalog evaluation is in
Python sets' range, slower on these closures, which Python's set operations handle in C.

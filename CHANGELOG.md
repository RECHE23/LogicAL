# Changelog

All notable changes to LogicAL. Versions are calendar-based (`YYYY.M.PATCH`, the patch resetting each month; PEP 440
drops leading zeros). The project holds SciForge's quality bar (its `CONVENTIONS.md`): 100 % coverage of `include/`
on every dimension, Clang and GCC, sanitizers, MISRA-oriented analysis, and comparative fuzzing against an oracle per
layer. A change that can break code is listed under **Breaking** and held for a month's first release.

## Unreleased

### Added
- **Held-out SAT set** (`benchmarks/compete`, `--sat-group holdout`): 37 instances of other SATLIB families, never
  reported, to check that a tuning holds beyond the instances it was measured on.

## 2026.12.1 — 2026-12-05

Interrupts that reach running searches, a FlatZinc front-end that makes LogicAL a MiniZinc solver, faster SLD
resolution, and the first head-to-head measurements against the reference tools of each field (`BENCHMARKS.md`).

### Added
- `logical::stop_flag` (`<logical/core/stop.hpp>`): `sat::solver::solve`, `csp::searcher::run` and `next_solution`,
  `logic::sld_engine::next` and `logic::datalog::evaluate` take an optional `const std::atomic<bool>*` that another
  thread may set; the search polls it every 256 units of work and returns as if its budget had run out, ready to
  resume. `nullptr` (the default) is never read, so constant evaluation is unaffected.
- **FlatZinc** (`<logical/csp/flatzinc.hpp>`): `csp::parse_flatzinc(text)` builds a `csp::model` and its output
  specification from FlatZinc, `constexpr` like the rest of the layer; `share/minizinc/` holds the solver
  configuration and the library of globals, so `minizinc --solver logical` runs MiniZinc models on LogicAL. Search
  annotations are read and ignored; float variables are not supported.
- **Head-to-head benchmarks** (`benchmarks/compete/`, `make compete`): LogicAL against Kissat, CaDiCaL and MiniSat,
  igraph, networkit and networkx, SWI-Prolog, Soufflé, and Gecode, Chuffed and CP-SAT on standard instance sets,
  every answer checked; results in `BENCHMARKS.md`.
- **`logical::sat` simplification controls**: `solver::freeze(var)`, `solver::melt(var)` and `solver::is_frozen(var)`
  for incremental variable protection; per-technique switches (`preprocess`, `inprocess`, `probe`, `subsume`,
  `eliminate`, `vivify`) in `solver_options`; and counters (`probed_units`, `subsumed_clauses`,
  `strengthened_clauses`, `eliminated_vars`, `vivified_clauses`) in `solver::statistics`.

### Changed
- **`logical::sat`**: added `constexpr`, iterative preprocessing (root-clause simplification with binary-watch
  promotion, bounded failed-literal probing with 1-UIP and common-implication RUP bridges, bounded occurrence-list
  subsumption and self-subsuming strengthening, and bounded variable elimination with a reconstruction stack) and
  bounded inprocessing (vivification of low-LBD learnt and irredundant clauses, learnt/irredundant subsumption and
  strengthening, and periodic BVE rounds). Variables in assumptions or post-solve `add_clause` calls are
  automatically frozen and eliminated variables are restored transitively if they reappear, keeping incremental
  solving, unsatisfiable cores and RUP proofs sound. On hard pigeonhole (`hole10`, PHP(11,10)), solve time dropped
  from 34.4 s to 13.5 s (2.55× faster, 58 % fewer conflicts); BMC-style unrolled transition systems are 1.7–2.0×
  faster.
- **Python binding**: `Ctrl-C` and the other interrupts now reach a running SAT, CSP or logic search through the stop
  flag, within milliseconds; CSP `solve()`/`solve_all()` and logic queries run on the resumable searcher and SLD
  engine, so no work is redone between slices and later answers never replay earlier ones.
- **`logical::logic`**: SLD resolution 1.5–2.5x faster (unchecked access to validated terms, clauses relocated in bulk,
  frame slots reused, arithmetic evaluated without allocation); on the van Roy suite it now takes 1.84x
  SWI-Prolog's time, from 3.29x.

## 2026.12.0 — 2026-12-04

The first release: five layers of header-only, `constexpr` C++20 (every algorithm also runs during compilation) and
their Python package.

### Added
- **`logical::sets`**: finite sets over a universe, binary relations with their properties and closures (reflexive,
  symmetric, transitive, equivalence), partial orders (Hasse diagram, linear extensions, Dilworth's chain cover),
  functions, and exact combinatorial counts.
- **`logical::graph`**: compressed graphs; traversals, strongly connected components (Tarjan), topological order,
  bipartiteness, shortest paths (BFS, Dijkstra, Bellman-Ford, Floyd-Warshall), spanning trees, maximum flow and
  minimum cut (Dinic), bipartite (Hopcroft-Karp, warm-started) and general (Edmonds' blossom) matchings, colourings
  (greedy and DSATUR), maximum clique, bridges and articulation points, Euler walks, transitive closure.
- **`logical::sat`**: a CDCL solver (two watched literals, 1-UIP learning with clause minimisation, EVSIDS, phase
  saving, Luby and Glucose-style restarts, learnt-clause reduction), incremental under assumptions with unsatisfiable
  cores, DRAT proofs and their checker, budgets and interrupts, DIMACS, cardinality encodings and generators.
- **`logical::logic`**: first-order terms and unification (with or without the occurs check), a Prolog reader with
  operators, SLD resolution with cut, negation as failure and arithmetic, resumable by inference budget; Datalog with
  stratified negation, semi-naive evaluation and column indexes; propositional formulas with their normal forms and a
  Tseitin encoding. Every reader and solver is iterative: no input overflows a 1 MiB thread stack.
- **`logical::csp`**: finite-domain variables on bitset domains with a trail, linear, reified, `all_different`
  (Régin's matching, incremental, and Hall-interval bounds), `element`, `table` (compact table), clause, `minimum`,
  `maximum`, `abs`, `times` and `count` constraints, a resumable search with first-fail, dom/wdeg and restarts, and
  branch-and-bound optimisation.
- **The core**: `logical::dynamic_bitset`, a bitset sized at run time and usable in constant evaluation;
  `logical::splitmix64`, a deterministic generator; `logical::freeze`, which carries a range computed during
  compilation into the program as a `std::array`.
- **The build**: a header-only CMake package (`find_package(logical)`, target `logical::logical`), the test suite on
  SciForge's harness, fuzz drivers and benchmarks built from `fuzz/*_driver.cpp` and `benchmarks/bench_*.cpp`, and
  the Makefile's gates (`make check-commit`, `check-push`, `check-release`).
- **The Python package** `scilang-logical` (module `logical`): an abi3 extension on SciForge's binding substrate (and a
  wheel per free-threaded CPython), with `__version__` and `get_include()`, and three typed modules (stubs and
  `py.typed`):
  - `logical.sat`: `Solver`, close to PySAT's (clauses as DIMACS integers, assumptions, cores, conflict budgets,
    `interrupt()` from another thread, DRAT proofs, `enum_models`, cardinality constraints, PySAT's method names), a
    search without the GIL that answers Ctrl-C; `solve`, `read_dimacs`, `to_dimacs`, the cardinality encodings,
    `pigeonhole`, `random_k_cnf`, `check_proof`.
  - `logical.graph`: immutable `Graph` and `DiGraph`, built from a vertex count and edges or from networkx's inputs
    (networkx graphs, adjacency dicts, labelled edge lists), whose labels the results speak; traversals, components,
    topological order, bipartiteness, shortest paths (with `NegativeCycle`), spanning trees, maximum flow and minimum
    cut, bipartite and general matchings, colourings, maximum clique, bridges and articulation points, Euler walks,
    transitive closure, under networkx's names.
  - `logical.sets`: immutable, hashable `Relation` with its properties and closures; equivalence classes; the
    partial-order functions; the counting functions, exact past 64 bits; the enumerators as Python iterators.
  - `logical.csp`: `Model`, its variables combining into linear constraints with Python's operators, every
    constraint of the layer (reified, `all_different` at both levels, `element`, `table`, clauses, `minimum`,
    `maximum`, `abs`, `times`, `count`), an objective; `solve` with its heuristics, restarts and budgets, answering
    Ctrl-C and `Model.interrupt()` (a search without a node budget runs in runs of doubling budgets, the best
    objective carried over); `solve_all` as an iterator; `propagate`.
  - `logical.logic`: `Program` (Prolog queries as lazy iterators of answers, `solve_all`, inference budgets run in
    growing steps that answer Ctrl-C and `Program.interrupt()`, a consult while a query runs leaving it on its
    version), terms as Python values (`Atom`, `Var`, `Term`, `int`, `list`) converted without recursion, `unify`,
    `Datalog`, `Formula` with its normal forms and a Tseitin `CNF` that `logical.sat` solves as is; `ParseError` is a
    `SyntaxError` with the line and the column. A long text is read on a thread whose stack is sized for it, so no
    nesting depth overflows the caller's.
  - Their test suites (`python/tests/test_{sat,graph,sets,csp,logic}.py`, compared with PySAT, networkx, itertools,
    OR-Tools CP-SAT, python-constraint and SWI-Prolog when available), binding-level fuzz campaigns
    (`fuzz/py_{sat,graph,sets,csp,logic}.py`) and in-process timings against PySAT, networkx, CP-SAT and Python
    (`benchmarks/py_bench_compare.py`, `BENCHMARKS.md`).

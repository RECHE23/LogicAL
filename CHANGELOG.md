# Changelog

All notable changes to LogicAL. Versions are calendar-based (`YYYY.M.PATCH`, the patch resetting each month; PEP 440
drops leading zeros). The project holds SciForge's quality bar (its `CONVENTIONS.md`): 100 % coverage of `include/`
on every dimension, Clang and GCC, sanitizers, MISRA-oriented analysis, and comparative fuzzing against an oracle per
layer. A change that can break code is listed under **Breaking** and held for a month's first release.

## Unreleased

### Breaking

- `logical::parse_error` moves to `<logical/core/parse_error.hpp>`: `<logical/core/error.hpp>` is now the header the
  family shares (SciForge's `core/error.hpp`), with `logical::error` and its standard types. Code that includes
  `core/error.hpp` for `parse_error` includes `core/parse_error.hpp` instead; the umbrella and layer headers include both.

### Added

- `logical::error`: every exception the library throws is one, and still the standard type it was
  (`argument_error` a `std::invalid_argument`, `index_error` a `std::out_of_range`, `size_error`, `large_error`,
  `state_error`, `run_error`), so `catch (const logical::error&)` takes them all and existing handlers still work. Only
  `std::bad_alloc` and `std::system_error` pass as they are. `parse_error` is an `argument_error`.
- Python: every exception LogicAL raises is a `logical.error` and the built-in type it was (`ValueError`, `TypeError`,
  `IndexError`, `KeyError`, `OverflowError`, `RuntimeError`), the parse errors, `GroundingError`, `PrologError`,
  `NegativeCycle` and `BudgetExhausted` included. `MemoryError` passes as it is.
- `<logical/version.hpp>`, reached by `logical.hpp`: `LOGICAL_VERSION_MAJOR`, `_MINOR`, `_PATCH`, `_STRING`, the
  constants `logical::version`, `version_year`, `version_month`, `version_patch`, and a clear error below C++20.
- `make check-layers` (each header includes only the layers below its own) and `make stubtest` (the Python stubs
  against the built modules), both in CI; `RELEASING.md`, with the correctness record.

### Changed

- `SECURITY.md` says which parts start threads (`race`, `sat::portfolio`, `asp::minimise_race`, `csp::portfolio`,
  Python's `race`) and that their answers may vary from run to run.
- The workflows are read-only by default: `release.yml` and `docs.yml` grant more only to the jobs that need it.

## 2027.1.0 — 2027-01-02

Users of 2026.12.6 should upgrade: it has five defects that this release fixes (under Fixed). Python's
`csp.solve_all` can end before the last solution without a word, or list none of a satisfiable model. `times` can make
`csp::solve` report a worse optimum as optimal, or a satisfiable model as unsatisfiable. `table` can accept a false
solution when one variable fills several of its columns, or is made equal to another by `x == y`. A thread refused by the
system after the first ends the process in `race`, `sat::portfolio`, `asp::minimise_race` and Python's
`optimum(strategy="race")`. A `#const` defined from another `#const` is left unresolved, which gives wrong answer
sets.

### Breaking

- `asp::program::rules()` no longer holds the facts whose arguments are all plain values (`edge(1,2).`): they are in
  `program::facts()` (`fact_syntax`: predicate and first argument) with their arguments in `program::fact_arguments()`.
- `asp::ground_rule` is a view (its lists are `std::span`s into the program's storage) and `ground_program::rules()`
  a `rule_list` (size, index, iteration) instead of a `std::vector<ground_rule>`: a ground program keeps all its
  rules' atoms in one array, about 40 bytes per rule instead of six vectors each.
- `core/core.hpp` no longer includes `core/race.hpp`: the umbrella headers of `graph`, `sets`, `csp` and `logic` no
  longer reach `<thread>`. Include `<logical/core/race.hpp>` to call `race` directly; the `sat` and `asp` umbrellas
  still include their portfolios, and so `race`.

### Added

- MiniZinc library (`share/minizinc/logical`): `global_cardinality_low_up` adds to the library's counts the count of
  the variables outside the cover and the sum of them all (the number of variables), so that each count is bounded by
  what the others leave, as a native propagator's reasoning on the cardinalities does; with exact counts for some
  values (rotating-workforce-scheduling's daily shifts), the library's counts alone left the rest of the variables
  free to take them. `regular` (symbols `1..S` or any set, as MiniZinc 2.10 and later call it for symbols that do not
  start at 1) and `regular_nfa` become chains of ternary tables (state, symbol, next state), domain consistent, where
  the library's decomposition (an element on a linearised index) only bounds the index; reified `regular` uses the
  same tables over a dead state, so that MiniZinc 2.9 (the Challenge image's), whose library aborts on it, accepts it
  too. The files depend on no version-specific declaration and are tested with MiniZinc 2.9.7 and 2.11.
  `tools/diff_flatzinc.py` counts every solution of ten cases against Gecode (a transition to state 0, symbols
  outside the alphabet or from 0, a sequence indexed from 0, an automaton without transitions, an NFA state without a
  move, `not` and `<->`, a cover with a repeated value), each of which fails once its file is broken on purpose, and
  `tools/mznc/build.sh` checks a reified `regular` and a cardinality in the image. Lab, 60 s on the 41 MiniZinc instances: 31 finished
  instead of 29.5, 0.92x the time on the instances both finish; peacable_queens n7 proved (40.7 s), cable-tree-wiring
  5.15 M instead of 7.23 M. With the model's search followed as written (Gecode's 8 failures), rws e-90-s-2 takes
  0.07 s instead of 1.8 s; without the cardinality sum, no solution in 60 s either way.
- `tools/mznc/Dockerfile` and `tools/mznc/build.sh`: the MiniZinc Challenge entry, `csp_runner` built statically with
  the flags of `make compete-build` (`-O3 -DNDEBUG`) and installed as MiniZinc's default solver in the Challenge image
  (`minizinc/mznc2026:latest`, linux/amd64; `MZNC_IMAGE` for the next one). The script fails unless the image's FD and
  FREE checks give a solution and an optimisation, called as the Challenge calls solvers, proves its known optimum.
- CSP: a parallel portfolio, `csp::portfolio` (`<logical/csp/portfolio.hpp>`, run time only, in the `csp` umbrella):
  several searches of one model on as many threads (seed, Luby unit ×10 or ÷10, random values), sharing the best
  objective every `slice_nodes` decisions; the first member to exhaust its search proves the portfolio's best optimal.
  It rests on `searcher::improve_on(objective, values)`, which bounds a search by a solution found elsewhere and makes
  it the centre of its dives. `csp_runner -p <n>` (and so `minizinc -p`, now in `logical.msc`'s `stdFlags`, as the
  Challenge's parallel classes call it) solves with it. Lab, 4 threads against 1 at 60 s on the 41 MiniZinc instances
  (two runs on a shared host): 30 and 31 finished instead of 29.5 (peacable_queens n7 proved in one of them,
  pennies-opt n7 in 0.9 s instead of 4 to 14 s), solutions on blocks-world (43 and 48; none with one thread), better
  objectives on cable-tree-wiring (5.15 M against 7.23 M), aircraft-disassembly and cgt. The times of the instances
  both finish are noisy (1.2x to 1.4x, satisfaction instances included, which the change of bound does not touch).
- CSP: large neighbourhood search, `solve_options::lns` (`lns_fails` failures per dive, 300 by default; Python's
  `csp.solve(lns=True)` or the failures per dive). Once an optimisation has a solution, dives start from the root, fix
  a random part of the decision variables (those of the branching groups) to their values in the best solution, then
  search on; the part fixed grows when a dive runs out of failures and shrinks when a nogood refutes its fixings.
  Dives get 1/256 of the failures until one finds a better solution, then a quarter, halved after each 128 dives in a
  row without one (both sides counted from the last change, so a restored share comes without a burst). Their nogoods
  hold everywhere, so the complete search still proves optimality, and a proof that dives do not help loses at most
  1/256 of its failures. On the 16 MiniZinc instances that time out at 60 s or whose proof it slows, over 3 seeds:
  `cable-tree-wiring` A022 5.15 M in 1 of 3 runs (7.23 M without), `carpet-cutting` 1290-1470 (1550), `cgt` -179 k to
  -182 k (-164 k), `accap` 130-131 (131), `evm-super-compilation` proved in 19-43 s (34 s without), `fbd1` FBDk06
  28-32 s (28 s), `chessboard4` 1.25 s (1.16 s). Off by default in the library; on by default in `csp_runner`, and so
  `minizinc --solver logical` (`--no-lns` turns it off). `statistics::dives` and `statistics::dive_fails` (Python's
  `stats["dives"]`, `stats["dive_fails"]`) count the dives and their failures.
- `answer_set_solver` takes a trailing stop flag, polled every 1024 rules of the translation to SAT; Python's
  `asp.Solver(text)` passes its own, so Ctrl-C now stops the translation too. The grounder polls its stop flag
  every 1024 facts of plain values as well.
- `make check-shared-core` (`tools/check_shared_core.py`) and the weekly `Shared core` workflow: `core/random.hpp`
  and `core/freeze.hpp` stay copied in AlgebraicAL, so neither library depends on the other, and the check fails as
  soon as the code of the two copies differs (comments may differ).

### Fixed

- **Python `csp.solve_all` no longer ends before the last solution**: after 32 768 decisions without a new solution, the
  iterator stopped as if every solution had been listed, with no error (it could list none of a satisfiable model).
  Since 2026.12.1. `csp.solve` and the C++ library were right. Each solution found is handed over before the search
  for the next one goes on, however long that search.
- **Ctrl-C stops Python's `csp.solve` and `csp.solve_all` at their next decision** (L-40, L-43, L-44): it was looked
  for every 32 768 decisions, and never before the end of a search with `max_nodes` (22.9 s on 40 variables and 1 500
  linear constraints, now 7 ms). The search runs on a thread of its own after its first 64 decisions. An optimisation
  whose better solutions come a few decisions apart was deaf to it until its end: `searcher::run(slice_nodes)` gave
  each better solution a new slice, so that a call could make any number of decisions (it now makes at most
  `slice_nodes`, as documented). A model of at most four variables and no constraint was searched with the GIL held
  even with an objective, deaf to Ctrl-C and to `Model.interrupt()`; with an objective it now releases it.
- `csp_runner` without `-f` (the MiniZinc Challenge's FD class, whose entries must follow the model's search
  strategy) only put the annotations' variables first, under dom/wdeg, the smallest value and saved phases: it now
  follows the annotations as written (their variable and value orders, then its own search on the variables they
  leave), with learning and restarts, which only cut subtrees without a solution, but without neighbourhood dives.
  `-f` keeps the former behaviour, the better one when free (the FREE class); `--ignore-search` ignores the
  annotations, as `-f` did. With `-p`, one member follows the annotations and the others search freely. `run.py`
  calls LogicAL with `-f`, as its figures were measured. Lab, 60 s on the 41 MiniZinc instances: without `-f`, 29
  finished (rws e-90-s-2 in 0.06 s, handball10 proved in 21 s, mondoku 10-10-6 in 0.12 s instead of 0.53 s, but
  black-hole, evm and gametes lost and worse open optimisations without dives); `-p 4`, 31 finished, 0.79x the time
  of one free search on the instances both finish.
- FlatZinc `indomain_reverse_split` was read as `indomain_min`: it is `value_selection::reverse_split` (`x > m`, then
  `x <= m`, `m` the middle of the bounds rounded down).
- `csp_runner`, and so `minizinc --solver logical`, could answer seconds past its time limit: it looked at the
  clock between slices of 1024 nodes, and a slice took up to 5 s on `aircraft-disassembly` (67.6 s for 60). A
  watchdog now raises the search's stop flag at the deadline, and `tree_search` polls that flag at every node
  rather than every 256 or so: 20.01 s for 20 there, with or without `--lns`.
- `share/minizinc/solvers/logical.msc` still said version 2026.12.0: `make release-bump` now writes it and
  `make version-check` compares it with `pyproject.toml`.
- CSP: `table` could accept a false solution when one variable fills several columns, or is made equal to another by
  `x == y` (2026.12.6 too): `table({x, x, x}, {{0, 1, 0}, {0, 0, 1}})` with x in 0..1 was satisfiable. When a column
  removed values from such a variable, the later columns of the same variable noted its new size without filtering
  the tuples on it, so that the next propagation found nothing to do. They now filter them on the next pass.
  `fuzz/csp.py` draws tables of up to six columns over one to three variables, with or without an equality between
  two of them; it fails on the former code (audit L-39).
- CSP: `times` (`z = x·y`) could learn a nogood that cut off solutions, so `solve` could report a worse optimum as
  optimal or a satisfiable model as unsatisfiable (2026.12.6 too). Its search for the lowest and highest supported
  factor skipped the holes of the factor's domain, while its explanation names only bounds: a hole left by search
  that held a support was forbidden with the rest. A hole is now skipped only if the bounds of its products with
  the other factor miss `z`'s. Found by LNS dives (2023 MiniZinc Challenge, `pennies-opt` n7: 6 proven instead of 7)
  and a brute-force comparison (2 wrong optima in 80 000 small models before, none after).
- ASP: a `#const` defined from an earlier `#const` (`#const m = 3. #const n = m. p(n).`) was left unresolved
  (`p(m)`; 2026.12.6 too): definitions now resolve among themselves in any order, as clingo, and a cycle
  (`#const a = b. #const b = a.`) is refused with `std::invalid_argument`.
- `race`, and so `sat::portfolio`, `asp::minimise_race` and Python's `optimum(strategy="race")`, ended the process
  (`std::terminate`; 2026.12.6 too) when the system refused a thread after the first: the race now goes on with the entrants
  started, and a refused first thread throws `std::system_error`.
- `asp::minimise_race` stopped by its flag before either search answered could report the search that had found no
  answer set (an empty cost vector compares below any other), so Python's `optimum(strategy="race")` returned None
  after `interrupt()` with an answer set in hand: the search that found one during the race is reported.
- The 32-bit offsets into a ground program's rule array and into the facts' arguments throw `std::length_error`
  past 2^32 entries instead of wrapping.
- The coverage build counts atomically (`-fprofile-update=atomic`): the portfolio tests run the solver on several
  threads, whose lost counter updates left some branches at 0 (or wrapped below it) and failed `coverage-gate` at
  random.
- README: the deterministic results exclude the two races, parallel search is no longer a non-goal, `optimum`
  lists `"race"` and `solve` shows `max_conflicts`.

### Changed

- SciForge v2026.12.0 (from v2026.10.7): the workflows, CMake's fetch and pyproject's `sciforge-build` floor.
- ASP memory: instance files are mostly facts of plain values, which the reader now keeps as a predicate and its
  argument values instead of a rule with term nodes, and the grounder sets true at once instead of preparing and
  instantiating a rule each. The translation to SAT writes an integrity constraint as one clause (no body variable),
  gives each head of a shifted disjunction the body's variable and the other heads (not the body's literals again),
  refers to its ground rules instead of copying their heads and bodies, and frees its body table once built. On
  MaximalClique 112 (3.9 million facts) peak memory drops from 4.2 GB to 1.5 GB and the solver is ready in 8.9 s
  instead of 15.5 s; QualitativeSpatialReasoning 0103 from 3.7 GB to 2.7 GB, Nomistery 0029 from 2.9 GB to 2.3 GB.
  With the ground rules in one array, a ground program takes half the memory (Nomistery 0029: 1.3 GB to 0.66 GB,
  peak 1.8 GB; QualitativeSpatialReasoning 0103: 0.5 GB to 0.26 GB, peak 3.2 GB; MaximalClique 112: peak 1.3 GB).
- ASP translation: disjunctions with the same heads, none of them cyclic, share one shifting, as in clasp:
  `H :- B1. H :- B2.` becomes `H :- d.` with `d` the disjunction of the bodies, so each head gets one shifted body
  per distinct set of heads instead of one per rule. A QualitativeSpatialReasoning instance of the 2015 competition
  (711 360 disjunctions, 10 374 distinct) goes from 4.8 million variables and 26.9 million clauses to 1.8 and
  7.0 million, its solver from a 3.2 GB peak to 1.2 GB and 8.8 s to 4.0 s; the three instances of the family that
  ran out of memory under 4 GiB now solve (0103 in 13 s, 0154 in 42 s, 0125 in 27 s; clingo: 39 s, over 120 s, 26 s).

## 2026.12.6 — 2026-12-25

### Added

- **Parallel SAT portfolio** (`logical::sat::portfolio`, `logical::race`): several solvers decide the same clauses on
  as many threads (`portfolio_options::threads`, the hardware's concurrency by default, at most 4), differing by seed, focused-mode
  decisions, mode alternation and reduction tiers; they share learnt units and clauses of LBD at most 2 at their
  restarts, and the first answer stops the others. `race` (`core/race.hpp`) is the generic engine: entrants polling one
  stop flag, the caller's flag forwarded, the first failure rethrown. Both are run time only (threads), beside the
  `constexpr` solvers they drive; `logical::logical` now links `Threads::Threads`. Under them, the solver gains
  `clause_exchange` and `solver::share` (a clause received over an eliminated or unknown variable is skipped, so
  sharing never changes an answer), the `solver_options::seed` diversification (a pseudo-random initial activity
  and polarity per variable; 0, the default, keeps the search unchanged) and the statistics `exported_clauses` and
  `imported_clauses`. `sat_runner --threads n` runs the portfolio. On the 30 SAT Competition instances (120 s, a
  4-core box) 4 threads solve 29 against 27 for one solver, PAR-2 864 s against 1460 s, 0.72x the time on the 26
  both solve, no answer differing (satcoin-genesis 1.2 s and combined-crypto1 4.4 s, both unsolved alone; PRP,
  clique and the large miters slower, the members contending for memory). Each member copies the formula: memory
  grows up to threefold.
- **ASP optimisation race** (`logical::asp::minimise_race`; Python `optimum(strategy="race")`): the linear and the
  core-guided search from copies of one solver on two threads, the first optimum stopping the other (or, when neither
  finishes, the cheaper answer set reported). Neither strategy wins everywhere (CrossingMinimization in 0.02 s
  core-guided against a timeout linear, MarkovNL the other way). The searches share no clauses: their auxiliary
  variables differ. `fuzz/asp.py` checks the raced optimum against clingo too (`asp_driver --race`).
- **Answer set programming** (`logical::asp`): a constexpr ASP-Core-2 grounder and stable-model solver covering
  integers, constants, strings, variables, function terms and tuples, checked 64-bit arithmetic, intervals, pools,
  normal and head-cycle-free disjunctive rules, comparisons, default and classical negation, positive recursion,
  choice rules with bounds and conditions, `#count`/`#sum`/`#sum+`/`#min`/`#max` and set aggregates (also as
  assignments), conditional literals, `#minimize`/`#maximize` and weak constraints with lexicographic priorities,
  `#const`, `#show` and answer-set enumeration. The implementation uses SAT completion, loop nogoods and native
  pseudo-Boolean constraints for aggregates, and is fuzzed against clingo 5.8. Not supported yet: aggregates in
  positive cycles, recursive assignment aggregates and choice conditions, and non-head-cycle-free disjunctions.
  Atoms under `not` in an aggregate make no positive cycle (`a :- #count{1 : not b} >= 1.`).
  Unlike clingo, whose integers are 32 bits and wrap, arithmetic is 64 bits and an overflow is undefined.
  A grounding is limited in size (`grounding_options::max_size`, 2^23 atoms, rules and conditions by default) and may
  be stopped: an infinite one (`n(X+1) :- n(X).`) throws `std::length_error` instead of filling the memory.
  Over intervals, an undefined combination (`(0..2)/(0..1)` at 0/0) drops out alone, as in clingo. Integer
  arithmetic and comparisons are evaluated without interning intermediate values. Unfounded sets are found during the
  search, as in clasp: a propagator keeps an acyclic source rule for each atom of a positive cycle, and the atoms left
  without one, split into the loops of their support, get their loop nogoods as soon as every external body is false
  (Labyrinth and MarkovNL instances of the ASP competitions from over 90 s to a few seconds).
  `benchmarks/bench_asp_compare.py` times the solver against clingo on queens, colouring, Hamiltonian cycles,
  closure, pigeonhole, knapsack and set cover. The SAT solver under it now runs with the SAT defaults (Glucose restarts, focused and stable
  modes) without the ProbSAT walk, a quarter of the time of Luby restarts on those problems, and at most one of up
  to 16 literals is written as pairwise clauses (pigeonhole with 10 holes: 67 s to 1.3 s). As in clingo, a term linear
  in one variable (unary minus, `+` and `-` with a ground operand, `*` by a ground factor) binds it by solving for it:
  `c(L,T) :- c(L,T-1), step(T)` is safe, and no longer crashes the grounder when its recursive literal comes first.
- **External propagators** (`sat::propagator`, `solver::solve(assumptions, max_conflicts, stop, propagator*)`):
  after each unit propagation without conflict and before a model is accepted, a propagator reads the trail
  (`solver::trail`, `solver::value`, `solver::complete`) and returns lemmas, which the solver adds as learnt clauses:
  a lemma false at the current level is a conflict, one left with a single unassigned literal propagates it (at the
  current level, or one level below its only literal at the highest level), and a unit lemma becomes a root fact.
  It is told when the trail shrinks. `solver::observe` keeps a variable on the trail for it, frozen and never
  replaced by an equivalent literal (an observed literal is preferred as a class's representative). Proofs are
  refused with a propagator; `solver_statistics::external_lemmas` counts the lemmas.
- **Objective coefficients beyond 64 bits** (`pb_int128`, `pb_formula::objective_exact`): `parse_opb` reads
  objective coefficients below 2^100 (PB25 OPT-NLC has 35 such instances, up to 79-bit coefficients), and 64-bit
  ones whose magnitudes sum past 64 bits, and keeps them exactly, while `objective` holds them scaled by `2^-objective_shift` so the search stays in 64 bits;
  `pb_solver::exact_objective_value` gives a model's exact value, `optimal()` is never claimed for a scaled
  objective, and `to_opb` writes the exact coefficients. `pb_runner` and the fuzz driver report exact values.
- **Pseudo-Boolean optimisation** (`pb_solver::minimise`), with three strategies (`pb_minimise_options`):
  - linear search from model to better model, each one tightening `objective <= cost - 1` until none is left. Natively
    the bound is one constraint whose degree is raised in place (`solver::add_pb_bound`, `solver::raise_pb_degree`);
    encoded, each bound is encoded anew;
  - core-guided search: OLL over the objective's terms with the constraints as native hard constraints
    (`maxsat_solver::add_hard_pb`);
  - the default hybrid: linear until a first model, then both in turn with doubling conflict budgets (the first of
    `turn_conflicts`), each offering its models to the other (`maxsat_solver::offer_model`).

  `optimal()` tells a proven optimum; a callback reports each improving model, and a stop keeps the best one.
  `minimise` and `solve` may be called again, in any order: the bounds a minimisation set are withdrawn.
  `pb_runner` minimises instances with an objective (`--decide` ignores it, `--strategy` picks one) and
  `fuzz/pb.py` checks optima against brute force. The linear search keeps searching near its best model
  (`solver::set_solution_phase`: rephasing to the best phase uses the model instead). On the 315 PB25 OPT-LIN
  instances at 60 s, the hybrid proves 67 optima against RoundingSat's 61, about 1.7x faster on the optima both
  prove, finds a model for 205 instances against 183 and the better objective on 93 against 74.
- **Python ASP binding** (`logical.asp`): stable-model enumeration and optimisation over ASP-Core-2 text via
  `Solver`, `answer_sets` and `optimum`, with `ParseError` (line/column), `GroundingError` (`max_size` exceeded),
  clingo cross-check tests and Ctrl-C interruption of parsing, grounding and solving. `Solver.status` tells an
  exhausted search from one stopped by its budget or by `Solver.interrupt()` (from another thread); the one-call
  `answer_sets` and `optimum` raise `BudgetExhausted` (the one of `logical.sat`) instead of answering as if there were
  no answer set. Enumeration runs on the calling thread in steps of 16 384 conflicts (4 096 answer sets in 0.05 s
  instead of 0.26 s, one thread no longer started for each); grounding and optimisation, which cannot resume, run on a
  thread with an 8 MiB stack (a POSIX thread's default is 128 KiB on musl, 512 KiB on macOS).
- **Native pseudo-Boolean propagation** (`solver::add_pb`): the CDCL solver keeps `sum a_i l_i >= d` as such, with
  a slack counter per constraint, instead of encoding it. Reasons and conflicts become clauses only when conflict
  analysis reads them, so learning stays clausal. `pb_solver` uses it by default (`pb_encoding_options::native`;
  `native = false` and `pb_runner --encode` restore the clausal encodings): on 267 PB25 DEC-LIN instances at 60 s it
  solves 101 against 82 encoded (RoundingSat: 70), with a fifth of the memory. The variables of native constraints are frozen, equivalent-literal
  substitution is skipped while native constraints exist, and DRAT proofs are refused (`std::logic_error`).
- **Pseudo-Boolean constraints** (`logical/sat/pb.hpp`): `pb_constraint` (`sum a_i l_i >= | <= | = bound`, 64-bit
  coefficients, overflow checked), `normalise` to `sum a_i l_i >= d` with positive coefficients saturated at `d`
  (O(n log n)), and CNF encodings chosen per constraint by `encode_pb`: one clause or a bounded totalizer for
  cardinalities; an interval-memoised BDD (Abío et al. 2012), generalised arc consistent, for other constraints;
  Eén and Sörensson's adder network and a comparator when `pb_encoding_options` limits (`totalizer_limit`,
  `bdd_node_limit`) are exceeded. `parse_opb` / `to_opb` read and write the PB competition format, linear and
  non-linear (products are shared fresh variables numbered after all others; statements may span lines);
  `pb_solver` decides a `pb_formula` and `check`s models against its constraints and products. Fuzzing
  (`fuzz/pb.py`, every encoding forced in turn, brute force and pysat oracles) and a competition runner
  (`benchmarks/compete/pb_runner.cpp`).
- `asp::answer_set_solver::next` takes a conflict budget (`max_conflicts`, after the stop flag); out of budget it
  answers `unknown`, and a later call carries on. `graph::maximum_clique` takes a stop flag (after `node_limit`), and
  in Python Ctrl-C stops `max_clique` and `max_clique_search` (KeyboardInterrupt).
- `asp`: `#min` and `#max` over terms of every kind (constants, strings, functions, `#inf`, `#sup`), compared in
  the order of symbols, with symbolic guards and assignments (`X = #min{Y : atom(Y)}` over constants). An aggregate
  element without a tuple is ignored by `#sum`, `#min` and `#max`, as in gringo. The Supertree family of the 2017 ASP
  competition now grounds and solves, to clingo's optima.
- `LOGICAL_REQUIRE_ORACLES=1` makes a fuzz campaign whose oracle is missing fail instead of skipping; CI and the weekly
  long fuzzing set it and install clingo, so the ASP campaign now runs there. They also install `python-sat[pb]` with
  `pindakaas<0.7` (0.7.0 breaks every pysat PB encoding, pysathq/pysat#255), so the PB campaign checks its large
  cases against pysat instead of skipping them; that oracle now settles trivial bounds itself and uses the adder
  encoding.
- `fuzz/py_asp.py`: logical.asp through its Python API against clingo (answer sets at once and in budgeted steps
  resumed, both optimisation strategies), and `make fuzz-python`, which runs every `fuzz/py_*.py` campaign. CI runs
  them on each push (the `fuzz-python` job) and weekly at length (`fuzz-long.yml`); until now the Python campaigns
  ran only by hand. `fuzz/py_csp.py` fails without CP-SAT when `LOGICAL_REQUIRE_ORACLES` is set, as the others do.

### Changed

- The Python extension compiles under `-Wall -Wextra -Wshadow -Wconversion -Wsign-conversion` off Windows, clean.
- Docs: docs/design.md draws the layers as they include one another (ASP added, `logic` on `core` alone) and
  describes the pseudo-Boolean constraints; the `sat` summaries name MaxSAT and pseudo-Boolean constraints; the
  package metadata names answer set programming; BENCHMARKS.md dates the constraint table from before lazy clause
  generation.
- The ASP reader keeps a term's nesting (parentheses, arguments, `|...|`) on its own stack instead of the call stack.
  The Python binding's logic readers, already iterative, no longer run on a thread with a stack sized to the text.
- `asp::answer_set_solver::minimise` takes an `asp::optimisation` strategy: `linear` (the default, as before) or
  `core_guided`, OLL over the cost terms of each priority in turn, stratified by weight, with cardinality bounds
  raised lazily; `answer_set_statistics::cores` counts the cores relaxed. On the three smallest instances of each
  optimisation family of the 2015 and 2017 ASP competitions (30, a minute each) it solves 20 where the linear search
  solves 15, though not MarkovNL. The fuzz checks both strategies against clingo.
- `asp::answer_set_options` turns congruence closure off: the AND gates it finds are the rule bodies, already
  shared. On the smallest instances of the 2015 and 2017 ASP competitions (87, a minute each) 57 are solved instead
  of 55; QualitativeSpatialReasoning (700 000 rules) takes 15 s instead of 19.
- `solver::add_pb`: a constraint whose coefficients below the degree sum to at most the degree is clausal (every
  satisfying set holds a literal of coefficient `d`, or all the smaller ones) and is added as clauses instead of a
  native constraint, as gates `a + b + c + d - 4y >= 0` are. On Fillomino-mini-8-0 (3.1 million such constraints)
  native propagations drop from 122 million to 371 thousand.
- `solver`: recursive minimisation of learnt clauses is an explicit depth-first search that marks the literals on a
  failing path, so later searches of the same conflict fail on them at once instead of exploring them again. The
  learnt clauses and the search are unchanged on pure SAT; on clauses of tens of thousands of literals from
  pseudo-Boolean instances it was most of the time. On 73 PB25 DEC-LIN instances the two changes make solving 25%
  faster (geometric mean).

- Shared foundations in `core`: one `logical::parse_error` base for the ASP, FlatZinc and Prolog/Datalog readers'
  (`core/error.hpp`; each layer's `parse_error` derives from it), FNV-1a (`core/hash.hpp`), the `unlimited` budget and
  the Luby sequence (`core/budget.hpp`, `sat::unlimited` and `csp::unlimited` naming it), and Tarjan's strongly
  connected components (`core/components.hpp`, used by the SAT solver and Datalog's stratification).
- `sat::pb_minimise_options::budget` is renamed `turn_conflicts`: it is the length of a turn, not a limit.
  `logical.sat` takes `max_conflicts`, the name of every other layer, with `conflict_limit` kept as its alias;
  docs/design.md tabulates the budget and status names of each layer.

### Fixed

- `asp`: a trailing comma is read only in a tuple, as gringo does (`p(1,)` is a syntax error, `(1,)` a tuple), and
  the extremes of an int64 are integers in `#min` and `#max`, as weights and as guards, no longer taken for `#inf`
  and `#sup` (`#min{Y : p(Y)}` over `p(9223372036854775807)` was `#sup`, and `#min{1 : a} <= 9223372036854775807`
  held with `a` false): every `#min` and `#max` set is now weighed by rank. The core-guided optimisation keeps, among answer sets
  of equal cost at a priority, the one cheapest at the priorities below.
- `asp`: a deeply nested term (`p((((...))))` or `f(f(...))`, a few thousand levels) overflowed the call stack while
  being read; 100 000 levels now read on a 1 MiB stack.
- README and MISRA.md: the release and PyPI status, the layer diagram (drawn from the actual includes), and the
  `NOLINT` suppressions and virtual interfaces, which the notes said there were none of.
- `solver`: creating a variable no longer reallocates and copies the whole trail (its capacity now grows
  geometrically). With many level-0 units, adding millions of encoding variables was quadratic: a PB25 instance
  whose constraints encode to 12 million variables went from over a minute to 7 s.
- `solver`: the search now reads its stop flag at every conflict and every decision. On large pseudo-Boolean
  instances a conflict can take tens of milliseconds, so polling every 256 conflicts overran a 60 s limit by up to
  25 s; it now stops within about a second.
- `solver`: recursive minimisation of learnt clauses scans at most `solver_options::pb_minimise` terms (65536 by
  default) of pseudo-Boolean explanations per conflict, then keeps literals implied by pseudo-Boolean constraints.
  Unbounded, it could rebuild long explanations for seconds on each conflict.
- A source holding a character past ASCII raised `UnicodeDecodeError` in `logical.logic` (`Program`, `Datalog`) and
  `logical.asp` instead of `ParseError`: the readers quoted the offending byte alone, cutting a multi-byte character.
  They now quote such a byte in hexadecimal (`unexpected character '\xc3'`, `logical::quoted_character`), and the
  binding decodes every error message with `backslashreplace`.
- `logical.asp`: a program of fewer than 256 atoms kept the GIL for its whole search, so `Solver.interrupt()` from
  another thread waited for the search to end; only the first step keeps it now. Ctrl-C now also stops the reading of
  the program (`asp::program` and `program::consult` take a stop flag), as the docstring said.
- `logical.asp`: `optimum` with an unknown strategy or budget, and `answer_sets` with a bad limit, no longer use up
  the solver: the arguments are checked before the solver commits to optimising or enumerating.
- The comparative fuzzing in CI installs SWI-Prolog, and `fuzz/logic.py` fails without it when
  `LOGICAL_REQUIRE_ORACLES` is set, instead of skipping the SLD comparison.

## 2026.12.5 — 2026-12-12

### Added

- **Weighted partial MaxSAT** (`logical::sat::wcnf`, `maxsat_solver`): a header-only core-guided OLL solver with
  RC2-style weight stratification, core minimisation and exhaustion, incremental threshold counters and model-derived
  upper bounds. MaxSAT Evaluation WCNF input/output is available in C++ and Python, with a native `maxsat_runner`
  and differential RC2 fuzzing.
- **MaxSAT at-most-one detection** (`maxsat_solver`, option `am1`, on): at the start of each weight stratum, as RC2's
  `adapt`, the objective literals the stratum assumes that exclude each other by unit propagation are grouped into
  cliques, greedily from the vertices of smallest degree, each replacing `k` soft clauses of weight `w` by a lower
  bound of `(k - 1) w` and one relaxed clause. Heavier softs hardened by then take part as hard clauses (MSE 2023
  frb_wt-frb30-15-3: 39 cliques, optimum in 0.1 s). Each detection is capped by `am1_budget` propagated literals;
  statistics `am1_constraints`, `am1_literals`.
- **SAT root propagation** (`logical::sat::solver::propagate`): the literals implied by unit propagation from a set of
  assumptions, or a conflict, without search and without changing the solver's state.

### Changed

- **SAT incremental learnt-clause cap** (`logical::sat::solver`): a new query keeps the growth earlier database
  reductions gave the learnt-clause cap, up to half the formula's clauses, instead of restarting from the base cap,
  as Glucose's reduction schedule (MaxSAT judgment ja-maxham 00049, the 36th unit core: 480k → 239k conflicts; small
  incremental formulas unchanged).
- **SAT core extraction** (`logical::sat::solver`): mapping a failed-assumption core back to the caller's assumptions
  is linear instead of a scan of the assumptions per core literal (a core of 14k literals among 810k assumptions took
  1.5 s; MaxSAT divider 37 s → 34 s, mrisc-debug 6 s → 5 s).
- **MaxSAT core minimisation** (`maxsat_solver`): as RC2, `minimise_budget` (1000) is now the conflict budget of all
  the probes minimising one core, not of each probe; their search ticks are capped too, by the new option
  `minimise_ticks` (10^7) or the ticks of the call that found the core, whichever is larger; and the core keeps its
  lightest-first order across probes. On huge plain formulas each probe is a full assignment with few conflicts
  (MSE 2023 CircuitDebugging mrisc-debug, 1.6M softs: optimum in 6 s instead of no proof in 60 s; divider 37 s).
- **MaxSAT core order** (`maxsat_solver`): assumptions are passed heaviest first and core minimisation tries the
  lightest literals first, as RC2 does, so cores tend to have a large minimum weight and raise the lower bound fast
  (MSE 2023 warehouses cap71: optimum in 0.3 s instead of no proof in 60 s, 72 cores).
- **SAT VMTF decisions in focused mode, opt-in** (`logical::sat::solver`): new option `vmtf` (off) makes focused
  mode decide by a VMTF queue (variables analysed in a conflict move to the front in the order of their previous
  enqueue stamps; trail reuse compares stamps), with Kissat's focused restarts (recent glue 10% above the long-run
  glue, after one or two conflicts, no blocking) and Kissat's random decision sequences (option `randec`, on when
  `vmtf` is: from 500 conflicts, at the first decision after a restart, `10 log10(n + 9)` conflicts of random
  decisions for the `n`-th sequence). Statistics `random_decisions`, `random_sequences`; `sat_runner --vmtf`,
  `--no-randec`. On the lab container (120 s) it solves cryptography instances out of reach otherwise
  (satcoin-genesis-SAT-4 in 1.5-3.4 s, combined-crypto1-wff in 0.9-3.7 s, both unsolved without it) and speeds up
  brent, cfi and automata instances, but as a default it lost 1 to 5 of the 27 solved competition instances
  (PRP, argumentation) and slowed combinatorial UNSAT families 2-4x, hence off by default. With `vmtf` off the
  search is unchanged.
- **SAT local search in stable mode** (`logical::sat::solver`): rephasing now follows Kissat 4's `B, W, I, B, W, O`
  schedule, where `W` runs a bounded ProbSAT walk over the irredundant clauses (and learnt binaries) and keeps its best
  assignment as the saved phases. The walk starts from a warmup assignment (the saved phases decided in EVSIDS order
  with unit propagation through conflicts, as Kissat's and CaDiCaL's `warmup`), is budgeted at 50 per mille of the
  search ticks since the last walk (a walk that its setup cost cannot afford is skipped and its budget carried over;
  a `W` that does not run becomes a `B`), and tracks its best assignment with a flip trail. New option `walk` (on;
  off keeps the previous `B, O, B, I, B, F` schedule exactly), statistics `search_ticks`, `walks`, `walk_flips`,
  `walk_warmup_props`, `sat_runner --no-walk`. On the lab container (120 s): SAT Competition sample (which has guided
  the SAT tuning since 2026-12-07, so is not held out) 27 solved instead of 23 (hgen 1.7 s, brent_51 0.07 / 0.17 / 0.28, an ascon instance), PAR-2 1343 s instead of 2205 s; main
  and held-out sets all still solved (geomean time ratio 0.85 and 0.98). Regressions: three graph-isomorphism (cfi)
  instances 2-4x slower, one automata instance 2.2x slower, and one argumentation instance solved at 110 s before
  now exceeds the limit.

### Fixed

- **MSVC build of the SAT solver** (`logical::sat::solver`): the random-decision scaling `log10(n + 9)` no longer
  calls `std::log10`, which is not `constexpr` before C++26 and which MSVC rejects in a `constexpr` function; a
  `constexpr` series gives the same values (within 3e-15, and the same truncated lengths).
- **MaxSAT on unsatisfiable hard clauses** (`maxsat_solver`): when the hard clauses are unsatisfiable but a core is
  first found from the soft assumptions alone, the refutation reached during core exhaustion or minimisation no
  longer runs exhaustion past the end of its counter (an unbounded allocation) or relaxes an empty core: the
  solver reports `unsatisfiable`.
- **SAT DRAT proofs of congruence closure** (`logical::sat::solver`): the case-split lemmas logged for an
  equivalence no longer split on a variable of the equivalence itself (such steps were tautologies, `[-9, -9, 9]`)
  and a target that repeats a literal (an `x <=> ~x` merge) is logged once. The proofs were already valid; they are
  now free of steps a strict checker rejects.

## 2026.12.4 — 2026-12-10

### Changed

- **SAT congruence closure** (`logical::sat::solver`): before the first solve, preprocessing now extracts the AND,
  XOR and if-then-else gates of the formula, merges the outputs of gates with the same inputs up to equivalence (a
  hash table and a worklist: each merge rehashes the gates using the merged variables) and adds the equivalences
  as binary clauses, which literal substitution then removes. An ITE whose branches or condition coincide is
  rewritten as the AND or XOR it is, so two encodings of one circuit still meet; each equivalence is logged in the
  DRAT proof with the case-split lemmas that make it RUP. New option `congruence` (on), statistics `congruent_vars`,
  `congruence_gates` (and per kind), `sat_runner --no-congruence`. On the lab container (120 s): SAT Competition
  group 23 solved instead of 19, PAR-2 2209 s instead of 3149 s; the three hardware miters are now refuted by
  preprocessing alone, 0 conflicts (6s111 1.9 s, oski15 3.6 s, 6s281 6.4 s, against 13 to 38 s for Kissat 4.0.3),
  PRP_20_40 is solved (43 s) and PRP_20_50 takes 40 s instead of 88 s; the main and held-out groups, all solved,
  take 1.02x and 1.03x the time. Every model checked.
- **SAT preprocessing** (`logical::sat::solver`): before the first solve, the default preprocessing now also
  substitutes equivalent literals (strongly connected components of the binary implication graph, with model
  reconstruction and DRAT steps), probes failed literals and the common implications of both polarities over binary
  clauses (`probe` is now on by default), and makes bounded variable elimination gate-aware: a variable defined by an
  AND, OR, XOR or if-then-else gate is eliminated by resolving the gate against the rest, under wider bounds. New
  options `substitute` and `gates` (both on) and statistics `substituted_vars` and `gate_eliminated_vars`;
  `sat_runner` takes `--no-substitute` and `--no-gates`. On the lab container (120 s): SAT Competition group 19
  solved instead of 18 (PRP_20_50), PAR-2 3158 s instead of 3351 s, 0.95x the time in geometric mean on the
  instances both solve (intel046 97 s to 46 s, E02F17 25 s to 15 s, velev-vliw-b8 7.4 s to 11.4 s); the main and
  held-out groups, all solved in milliseconds to seconds, take 1.06x and 1.05x the time. Every model checked.
- **Benchmark runner** (`csp_runner`): following a model's search annotations, Luby restarts now use a unit of 1000
  failures instead of 100 (free search keeps 100), and `--restart-scale` sets it. On the lab box (60 s, the 25 main
  and 16 held-out MiniZinc instances): 31 finished instead of 30 (peacable_queens n7 proved optimal), 0.78x the
  time in geometric mean on the instances both finish; pennies-opt n7 8.1 s to 2.3 s, black-hole 32.8 s to 4.1 s,
  rws 1.2 s to 1.8 s. The library's defaults do not change.

### Fixed

- **Benchmark peak RSS** (`benchmarks/compete/run.py`): the peak RSS of every tool included the RSS of `run.py` itself,
  which Linux folds into a child's `ru_maxrss` at `exec` (`wait4`, and the runners' own `getrusage`, both see it).
  `run.py` grows with the CNF files it reads to verify models, so the inflation depended on the order of the runs:
  MiniSat on flat200-1 read 837 MB after an 800 MB parent instead of 5.8 MB, and 17.7 MB even after a small one. On
  Linux the peak is now measured by GNU time, which forks the program from its own process; a timed-out program is
  killed alone so that its peak is still measured. Peak RSS in earlier reports is inflated by this amount.
- **Fuzzing oracles** (`fuzz/csp.py`, `fuzz/sat.py`): a CP-SAT run that times out before proving the optimum now
  bounds it (LogicAL's optimum must be at least as good) instead of contradicting it; CP-SAT 9.15 stalls on some
  products over wide domains. The Python RUP checker now accepts tautological lemmas, which congruence closure's
  case splits can produce (the solver's own `check_rup_proof` already did).

## 2026.12.3 — 2026-12-08

A modern default SAT search (focused/stable modes, tiered learnt clauses, bounded variable-elimination
preprocessing) and constraint-solver domains beyond 2^24 values, with values up to 2^52.

### Changed

- **SAT preprocessing is on by default** (`logical::sat::solver`): a bounded preprocessing-only
  variable-elimination pass is now the generic default; failed-literal probing, subsumption/strengthening and
  periodic inprocessing remain opt-in. Measured on the lab container (120 s timeout) against the new default search
  without it: SAT Competition group 18 solved instead of 17, PAR-2 3360 s instead of 3481 s (but 1.12x slower in
  geometric mean on the instances both solve); main group 0.85x the time, all 55 solved; held-out group 1.03x, all
  37 solved. Set `solver_options::preprocess = false` for the old search path. Code that turns on `inprocess`
  no longer gets probing and subsumption with it: set `probe` and `subsume` too. `sat_runner --simplify` still
  enables every simplification technique and inprocessing.
- **Wide domains** (`logical::csp`): a domain wider than `max_domain_width` (2^24 values) is no longer refused but
  kept as an interval with holes (or its sorted values), with bounds reasoning, and `value_limit` rises from 2^30 to
  2^52 with overflow-checked products; narrow domains keep their bitset, at no measurable cost. Four held-out
  MiniZinc Challenge models that were refused now load, and two of them are proved optimal. Over a wide domain,
  `table` and `element` reduce it to their values at the root, `abs` reasons on bounds, and `all_different` asked
  for domain consistency gives bounds consistency (no matching over millions of values).
- **Linear equalities** (`logical::csp`): one whose coefficients' gcd does not divide the constant is refuted when
  the model is compiled, instead of by bounds reasoning that shrinks the domains a few values at a time; a
  disequality in the same case is dropped, as it always holds.
- **SAT search** (`logical::sat::solver`): the focused/stable modes and the tiered learnt clauses are now on by
  default (`solver_options::modes` and `tiers` turn them off to get the classical search back), and improved:
  reluctant-doubling restarts and trail reuse in stable mode, target and best phases with diverse rephasing
  (best, original, inverted, flipped), reason-side bumping and binary-clause minimisation in conflict analysis, a
  2-bit usage counter for the core and tier-2 clauses with exact LBD recomputation, amortised root simplification,
  and propagation-budgeted vivification of core and tier-2 learnt clauses. On the lab box (120 s timeout, against
  2026.12.2): SAT Competition group 13 → 17 solved (five gained, one Ascon instance lost), PAR-2 4437 → 3476 s;
  main SATLIB group 2.8x faster in total (pigeonhole and sgen above all) and 1.47x → 1.19x the best solver's time;
  held-out group 1.43x → 1.03x the best solver's time. `sat_runner` takes `--no-modes`, `--no-tiers`,
  `--mode-interval` and `--no-vivify`.

## 2026.12.2 — 2026-12-06

Faster engines across the board: push-relabel maximum flow, a faster Edmonds matching, radix-sorted Kruskal and
Dijkstra, a lazy-clause-generation constraint solver, and SLD resolution compiled to WAM-style bytecode; arithmetic
and aggregates in Datalog; opt-in modern SAT search (focused/stable modes, tiered learnt clauses, simplification);
and harder head-to-head benchmarks (SAT Competition instances, larger graphs, Boost.Graph and LEMON).

### Added

- **Opt-in focused/stable modes and tiered learnt clauses in `logical::sat::solver`**: `solver_options::modes`
  alternates a focused mode (Glucose restarts with blocking) and a stable mode (reluctant-doubling restarts, best and
  target phases with rephasing, vivification of low-LBD learnt clauses at each entry); `solver_options::tiers`
  reduces the learnt clauses in three tiers (core, tier 2, local). Both are off by default, and the default search
  is unchanged. Measured on the lab box against the default (120 s timeout): SAT Competition group 13 → 13 solved
  (one gained, FmlaEquivChain; one lost, an Ascon instance), PAR-2 −2%; graph-isomorphism and velev instances 3–10x
  faster; the main SATLIB group 25% slower in total (random 3-SAT and sgen), the held-out group unchanged. `sat_runner`
  takes `--modes` and `--tiers`.
- **Arithmetic and aggregates in `logical::logic::datalog`**: `X is Expr` binds the value of an arithmetic
  expression over integers and already-bound variables (`+`, `-`, `*`, `//` truncating, `mod` floored, `min`,
  `max`, `abs`, unary minus; 64-bit checked, overflow and division or modulus by zero throw
  `std::invalid_argument`), and the numeric comparisons (`<`, `=<`, `>`, `>=`, `=:=`, `=\=`) take such expressions
  on both sides. A variable bound only by `is` counts as bound for the head and later literals.
  `aggregate_all(count, Goal, N)` and `aggregate_all(sum(E)/max(E)/min(E), Goal, R)` aggregate the goal's distinct
  solutions (set semantics, as Datalog relations are sets: SWI-Prolog counts duplicate proofs, we do not),
  stratified like negation; the variables of the goal bound by earlier body literals are the group, the others are
  existential, and the result variable is bound (or tested when already bound). An empty group counts and sums to
  0 and has no maximum or minimum; `sum`/`max`/`min` on an atom throw. Recursive rules whose arithmetic creates
  new constants may not terminate (as in Soufflé): the bounded `evaluate(max_rounds, stop)` path and the stop flag
  are unchanged. Programs that use neither feature run exactly as before.
- **Opt-in compete groups** (`benchmarks/compete`): `--sat-group competition` is 30 SAT Competition 2022–2024
  main/anniversary instances kissat solved in 1–60 s (selection rule and sources in the compete README), and
  `--graph-group large` is roadNet-CA, web-Google and com-Youtube. `graph_boost_runner` and `graph_lemon_runner` run
  the same graph tasks when Boost.Graph and LEMON headers are installed; otherwise they are skipped. `make compete`
  without those groups still runs the previous instances.
- **`logical::sat` simplification, opt-in**: `solver_options::preprocess` and `inprocess` (both off by default) turn
  on root simplification, bounded failed-literal probing, subsumption and self-subsuming strengthening, bounded
  variable elimination with model reconstruction, and the vivification of learnt and irredundant clauses during
  search; `probe`, `subsume`, `eliminate` and `vivify` select the techniques. Incremental use stays sound: variables
  of assumptions and of clauses added after a solve are frozen, eliminated variables that reappear are restored with
  their clauses, and cores and RUP proofs remain valid. `solver::freeze`, `melt` and `is_frozen` protect variables
  by hand; `solver::statistics` counts the work. The default search is unchanged (the same answers, conflict counts
  and decision counts on all 92 compete instances). With simplification enabled, median-of-three aggregate time is
  0.60x `main` on the main suite and 1.42x `main` on the held-out suite: it pays strongly on hard structured formulas
  (`hole10` 35.5 s to 13.8 s, `bmc-ibm-13`, `sgen1-sat-120`) but costs on easy and held-out instances.
- **Held-out SAT set** (`benchmarks/compete`, `--sat-group holdout`): 37 instances of other SATLIB families, never
  reported, to check that a tuning holds beyond the instances it was measured on.

### Changed

- **Maximum flow** (`logical::graph::max_flow`): FIFO push-relabel with gap and global relabelling, and a cycle-free
  second phase that turns the preflow into a flow, replaces Dinic's algorithm; same results, same minimum cut. On
  the SNAP benchmark graphs it is 3–150x faster than before (roadNet-CA 29.7 s to 0.20 s) and ahead of Boost and
  LEMON on all six.
- **Maximum-cardinality matching** (`logical::graph::maximum_matching`): Edmonds' algorithm keeps its alternating
  forest and labels across augmentations and contracts blossoms with union-find, where it restarted the search after
  each augmentation; same results. 29x faster on ca-GrQc, several thousand times on the large SNAP graphs, and ahead
  of LEMON and Boost on all six.
- **Minimum spanning tree and Dijkstra** (`logical::graph`): Kruskal sorts the edges with a stable radix sort on
  their integer weights, and Dijkstra uses a radix heap; same results. On the SNAP graphs MST is 3.7–8.4x faster than
  LEMON, the faster of Boost and LEMON, and Dijkstra 1.3–2.2x.
- **Constraint solver** (`logical::csp`): lazy clause generation (1-UIP conflict analysis with clause
  minimisation, activity-based search with phase saving, learnt-clause reduction), compact-table, native
  `var_element`, Hall-set pruning in `all_different`, domain-consistent binary linear equalities; the FlatZinc
  front-end follows `int_search`/`bool_search`/`seq_search` annotations (`-f` for free search). MiniZinc Challenge
  instances: 24 of 25 proved (19 before), geomean 0.98x the best of Gecode, Chuffed and CP-SAT (2.25x before).
- **SLD resolution** (`logical::logic`): clauses and queries are compiled to a WAM-style bytecode run by an
  iterative, `constexpr`-capable machine (tagged-word heap, argument indexing, last-call optimisation, environment
  trimming, shallow backtracking), instead of renaming whole clause terms at each call; same API and answers. On the
  van Roy / SWI bench suite it is 3x faster than before and 0.52x SWI-Prolog's time (0.70x on six held-out programs).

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

### Changed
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

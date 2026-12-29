# LogicAL — design

LogicAL (*Logic Algorithmic Library*) is the SciForge ecosystem's library for **discrete and logical problems**:
satisfiability, finite-domain constraints, first-order terms and resolution, finite sets and relations, and graphs. It
is a leaf, like NumericAL: a header-only C++20 library depending on nothing but the C++ standard library, with an
abi3 Python binding (`scilang-logical` on PyPI, module `logical`) built on SciForge's binding substrate.

Where NumericAL computes with numbers, LogicAL decides, searches and enumerates. SciLang reaches both through narrow
seams; LogicAL knows nothing of expressions or of any surface language.

## Layers

```
      csp          asp
       │        ┌───┴───┐
       │        │       │
     graph ─────┘      sat      logic      sets
       │                │         │          │
       └────────────────┴── core ─┴──────────┘
```

- `csp`: finite-domain variables, propagators, search with lazy clause generation, optimisation, FlatZinc;
- `asp`: ASP-Core-2 grounding and stable models, on `sat` (completion, loop nogoods) and `graph` (dependency
  components);
- `graph`: traversal, paths, spanning trees, flows, matchings, colouring, cliques;
- `sat`: CDCL satisfiability, proofs, cardinality encodings, pseudo-Boolean constraints, MaxSAT;
- `logic`: terms, unification, propositional logic to CNF, SLD resolution, Datalog with stratified negation and
  aggregates, 64-bit-checked arithmetic;
- `sets`: finite sets over a universe, binary relations and their closures, orders, combinatorics;
- `core`: `dynamic_bitset`, the `splitmix64` generator, `freeze`, the stop flag.

| Layer | Namespace | Inspired by | Oracle (fuzz) |
| --- | --- | --- | --- |
| `core` | `logical` | — | exhaustive tests |
| `sets` | `logical::sets` | set theory, relational algebra | Python `set`/`frozenset`, brute force |
| `graph` | `logical::graph` | Boost.Graph, networkx | networkx |
| `sat` | `logical::sat` | MiniSat, CaDiCaL, RC2 | PySAT (MiniSat, CaDiCaL, RC2), brute force for ≤ 20 variables |
| `logic` | `logical::logic` | Prolog, Datalog | SWI-Prolog, a naive Datalog fixpoint (arithmetic, aggregates), truth tables |
| `asp` | `logical::asp` | gringo/clasp | clingo 5.8 |
| `csp` | `logical::csp` | MiniZinc, Gecode | OR-Tools CP-SAT, python-constraint, MiniZinc |

A layer includes only the layers linked to it below (`csp` uses `graph` for matchings; `asp` uses `sat` and `graph`;
`logic`, `sets`, `graph` and `sat` only `core`). Each layer has one umbrella header, `include/logical/<layer>/<layer>.hpp`;
`<logical/logical.hpp>` includes them all.

The ASP layer grounds a finite ASP-Core-2 subset semi-naively, component by component, and solves the ground
program by Clark completion on the SAT solver plus loop nogoods. It covers terms and arithmetic, intervals and pools,
normal and head-cycle-free disjunctive rules, default and classical negation, comparisons, choice rules, aggregates
(reified as native pseudo-Boolean constraints), conditional literals, optimisation (lexicographic: by tightening bounds
under activation literals, or core-guided, OLL with stratification), `#const` and `#show`. `#min` and `#max` weigh
their elements by rank, so that constants, strings and functions compare in the order of symbols with the integer
machinery; clingo is the comparative oracle. Aggregates in positive cycles and non-head-cycle-free disjunctions remain
for later steps.

The SAT layer also exposes weighted partial MaxSAT. `wcnf` stores hard and weighted soft clauses and reads or writes
current and legacy MaxSAT Evaluation syntax. `maxsat_solver` runs core-guided OLL with RC2-style weight stratification,
deletion-based core minimisation, core exhaustion and lazily extended threshold counters. Formula additions stop at
the first solve; an interrupted solve retains its lower bound and best model for a later call.

Pseudo-Boolean constraints (`sum a_i l_i >= d`) are native in the CDCL solver (`solver::add_pb`): a slack counter per
constraint, reasons and conflicts turned into clauses only when conflict analysis reads them. `pb_solver` reads OPB and
optimises a linear objective over them; the ASP layer's aggregates are such constraints.

## The constexpr contract

Every algorithm is meant to run **during compilation** as well as at run time, from the same code:

- Every function and member function is `constexpr` (or a `constexpr` template). `consteval` only for helpers that
  exist only at compile time (`freeze`).
- Storage is `std::vector`, `std::array`, `std::string`/`std::string_view`, `std::optional`, `std::span`, `std::pair`,
  and `logical::dynamic_bitset`. **Not** `std::map`, `std::set`, `std::unordered_*`, `std::deque`, `std::list`,
  `std::function`, `std::shared_ptr`, `std::unique_ptr`, iostreams, `<random>`, `<chrono>` or threads in the
  algorithms: none of them is usable in a C++20 constant expression. Associative lookups use sorted vectors, open
  addressing over a vector, or dense indices.
- No `static` or `thread_local` variables, no `reinterpret_cast`, no `goto`, no uninitialised locals (C++20 constant
  evaluation refuses them). Virtual dispatch (constexpr since C++20) only at the three interfaces a caller implements:
  the SAT solver's external `sat::propagator`, its `sat::clause_exchange` (learnt clauses shared between solvers) and
  the clause sink of the PB encoders.
- Randomness comes from `logical::splitmix64` with an explicit seed: every result is a pure function of the input and
  the seed, on every platform.
- Errors are exceptions (`std::invalid_argument`, `std::out_of_range`, `std::length_error`) thrown from `constexpr`
  code: reached during compilation, they are a compile error carrying the message.
- Limits are explicit: a search takes a budget (conflicts, nodes, depth, inferences) and reports `unknown` when it
  runs out, never loops forever; a grounding, whose partial result would be a wrong program, throws
  `std::length_error` past its size limit.
- One part is run time only: parallelism. `logical::race` (`core/race.hpp`) runs several searches on as many threads,
  the first answer raising the stop flag the others poll. On it, `sat::portfolio` (`sat/portfolio.hpp`) races
  differently seeded solvers that share learnt clauses through `solver::share`, `asp::minimise_race`
  (`asp/portfolio.hpp`) races the strategies of an optimisation, and `csp::portfolio` (`csp/portfolio.hpp`) runs
  several searches of one model that share the best objective through `searcher::improve_on`. They use threads, locks,
  `std::function` and `std::unique_ptr`, so they stand beside the algorithms rather than in them: the solvers they
  drive stay `constexpr`, and sequential.
- Results that must survive into the program are frozen with `logical::freeze<[] { … }>()` into a `std::array`.
- Each layer's tests hold `static_assert`s that solve a non-trivial instance at compile time (a pigeonhole formula,
  the strongly connected components of a graph, a small N-queens, an ancestor query), beside its run-time tests.

## Conventions

Budgets and statuses, by layer; new code takes the name of its unit of work, prefixed `max_`, and answers with these
statuses:

| Layer | Budget | Statuses |
|---|---|---|
| `sat::solver`, `sat::portfolio` | `max_conflicts` (a parameter; `unlimited` for none) | `status`: satisfiable, unsatisfiable, unknown |
| `sat::maxsat_solver`, `sat::pb_solver::minimise` | `max_conflicts`; `pb_minimise_options::turn_conflicts` is a turn's length, not a limit | `maxsat_status`: optimal, satisfiable, unsatisfiable, unknown |
| `asp::answer_set_solver` | `max_conflicts` (a parameter) | `sat::status`, with `optimal()` after `minimise` |
| `csp::solve` | `solve_options::max_nodes`, `max_fails` | `csp::status`: satisfiable, unsatisfiable, unknown, optimal |
| `csp::portfolio` | each member's `max_nodes`, `max_fails` (per member, not for the whole) | `csp::status`, as `csp::solve` |
| `logic::sld_engine` | `sld_options::max_inferences` | `sld_status`: running, exhausted, solution_limit, inference_limit, error, paused |

In Python the same names: `max_conflicts` (`logical.sat` keeps `conflict_limit` as its alias), `max_nodes`,
`max_fails`, `max_inferences`, and the statuses as lower-case strings.

SciForge's `CONVENTIONS.md` applies: include guards named from the path (`LOGICAL_SAT_SOLVER_HPP`), `lower_snake_case`
everywhere, `CamelCase` template parameters, macros rare and `LOGICAL_`-prefixed, Doxygen on every public entity
(`\brief`, `\param`, `\return`, `\throws`; a `\file` paragraph per header), comments that state constraints rather
than history, and no process codes in delivered files.

Indices are `std::uint32_t` (variables, vertices, terms, elements); sizes are `std::size_t`.

## Quality bar

- **Tests:** SciForge's harness (`<sciforge/test/framework.hpp>`), one `tests/test_<layer>_<topic>.cpp` per topic,
  100 % coverage on every dimension (lines, functions, regions, branches), under Clang and GCC, ASan and UBSan.
- **Comparative fuzzing:** each layer has a driver, `fuzz/<layer>_driver.cpp`, reading problems on standard input
  in a plain text format and writing answers on standard output, and a Python campaign, `fuzz/<layer>.py`, that
  generates random and adversarial instances, runs the driver and the oracle, and compares. A disagreement prints the
  seed and the minimal instance. The campaign skips (with a message, never a false green) when its oracle is absent.
  Answers that have certificates are checked against them (a model satisfies every clause, a matching is a matching,
  a colouring is proper), not only compared.
- **Benchmarks:** `benchmarks/bench_<layer>.cpp` through `<sciforge/bench.hpp>` (the C++ collector), reported by
  `sciforge.bench`; comparative timings against the oracles (PySAT's CaDiCaL, networkx, OR-Tools) run in Python once
  the binding exposes the layer. Benchmarks inform; they never gate.

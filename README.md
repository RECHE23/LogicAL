# LogicAL

A pure, header-only C++20 library for **discrete and logical problems**: satisfiability, graphs, finite sets and
relations, first-order terms and resolution, and finite-domain constraints, depending on nothing but the C++ standard
library. Every algorithm is `constexpr`: the same code answers at run time and **during compilation**, where a
result can be checked by `static_assert` or carried into the program as a `std::array`. It is one of the Algorithmic
Libraries of the [SciForge](https://github.com/RECHE23/sciforge) ecosystem, beside
[NumericAL](https://github.com/RECHE23/NumericAL) and [REAL](https://github.com/RECHE23/real-regex).

Where NumericAL computes with numbers, LogicAL decides, searches and enumerates. It knows nothing of expressions or
of any surface language; the tools built on top of it own those.

**Documentation: <https://reche23.github.io/LogicAL/>** (the Doxygen reference of every header).

## Status

LogicAL is young: its core and six layers are written, tested and fuzzed in C++, and bound to Python. Releases
carry calendar versions and are published to PyPI as `scilang-logical`. The table below says what each layer holds; the
[CHANGELOG](https://github.com/RECHE23/LogicAL/blob/main/CHANGELOG.md) says what each release adds.

## Layers

```
      csp          asp
       │        ┌───┴───┐
       │        │       │
     graph ─────┘      sat      logic      sets
       │                │         │          │
       └────────────────┴── core ─┴──────────┘
```

| Layer | Namespace | Python | What it holds | Checked against | Status |
| --- | --- | --- | --- | --- | --- |
| `core` | `logical` | — | `dynamic_bitset`, the `splitmix64` generator, `freeze` | exhaustive tests | available in C++ |
| `sets` | `logical::sets` | `logical.sets` | finite sets over a universe, binary relations and their closures, combinatorics | Python `set`, itertools, brute force | available in C++ and Python |
| `graph` | `logical::graph` | `logical.graph` | traversal, shortest paths, spanning trees, flows, matchings, colouring, cliques | networkx | available in C++ and Python |
| `sat` | `logical::sat` | `logical.sat` | CNF, DIMACS, CDCL satisfiability, proofs, MaxSAT (WCNF), pseudo-Boolean constraints (OPB) | PySAT, RC2, brute force | available in C++ and Python |
| `logic` | `logical::logic` | `logical.logic` | terms, unification, propositional logic to CNF, Datalog, SLD resolution | SWI-Prolog, truth tables, a naive fixpoint | available in C++ and Python |
| `asp` | `logical::asp` | `logical.asp` | ASP-Core-2 grounding, stable models, choice rules, aggregates, optimisation | clingo 5.8 | available in C++ and Python (disjunction: head-cycle-free only) |
| `csp` | `logical::csp` | `logical.csp` | finite-domain variables, propagators, search, optimisation | OR-Tools CP-SAT, python-constraint | available in C++ and Python |

"Available" means held at 100 % coverage and against its oracles by the fuzz campaigns; the API may still change
between releases (see [CHANGELOG](https://github.com/RECHE23/LogicAL/blob/main/CHANGELOG.md)).

A layer includes only the layers it is linked to below it. Each has one umbrella header, `<logical/<layer>/<layer>.hpp>`;
`<logical/logical.hpp>` includes them all. Only the `sat`, `csp` and `asp` umbrellas reach `<thread>`, through their
portfolios; the others do not.

## Scope and non-goals

- **In scope:** exact, complete algorithms over finite structures, with explicit budgets (conflicts, nodes, depth)
  where a search can run long: a search that runs out answers *unknown*, never loops forever.
- **Deterministic:** randomness (restarts, tie-breaking) comes from `splitmix64` with an explicit seed, so a result
  is a pure function of the input and the seed, on every platform and at compile time alike. The exception is the
  three parallel races, `sat::portfolio`, `csp::portfolio` and `asp::minimise_race` (Python's
  `optimum(strategy="race")`): which model, core, solution or optimal answer set comes back depends on which thread
  answers first, and can vary between runs.
- **Non-goals:** numerical optimisation (NumericAL's), symbolic algebra, theorem proving beyond first-order
  resolution, SMT theories, distributed search, and any surface language. Parallel search is limited to the three
  races above, the only run-time-only part (threads cannot run in a constant expression).

## Install

For C++, add `include/` to the include path, or after `cmake --install`, in your `CMakeLists.txt`:

```cmake
find_package(logical CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE logical::logical) # C++20
```

`add_subdirectory` and `FetchContent` give the same target. The Python distribution is `scilang-logical` (module
`logical`):

```sh
pip install scilang-logical   # from PyPI: one cp311 abi3 wheel for CPython 3.11 and later; free-threaded 3.14t and 3.15t their own
pip install .                 # from a checkout
```

## Quick start

C++ (this is `cmake/smoke/main.cpp`, which CI builds against the installed package): the same function sieves the
primes during compilation and at run time.

```cpp
#include <cstddef>
#include <cstdio>

#include <logical/logical.hpp>

namespace {
  // The primes below `n`, by the sieve of Eratosthenes over a dynamic_bitset.
  constexpr logical::dynamic_bitset primes_below(std::size_t n)
  {
    logical::dynamic_bitset sieve {n, true};
    sieve.reset(0).reset(1);
    for (std::size_t p {2}; p * p < n; ++p) {
      if (sieve.test(p)) {
        for (std::size_t m {p * p}; m < n; m += p) {
          sieve.reset(m);
        }
      }
    }
    return sieve;
  }

  // The largest bit set in `b`, or 0 when none is.
  constexpr std::size_t largest(const logical::dynamic_bitset& b)
  {
    std::size_t last {0};
    for (std::size_t p {b.find_first()}; p != logical::dynamic_bitset::npos; p = b.find_next(p)) {
      last = p;
    }
    return last;
  }
} // namespace

int main()
{
  static_assert(primes_below(100).count() == 25 && largest(primes_below(100)) == 97);
  const logical::dynamic_bitset primes {primes_below(100)};
  std::printf("primes below 100: %zu, the largest %zu\n", primes.count(), largest(primes));
  return primes.count() == 25 && primes.test(97) ? 0 : 1;
}
```

Python: the package carries the headers and the compiled extension, and binds every layer: `sat`, `graph`, `sets`,
`csp`, `logic` and `asp`. The names follow PySAT and networkx, so that code written for them
moves over with few changes; results are plain lists, dicts, sets and tuples.

```python
import logical
logical.__version__      # the package's version, as on PyPI
logical.get_include()    # the directory holding <logical/logical.hpp>, for a C++ build

from logical import asp, csp, graph, logic, sat, sets

with sat.Solver(bootstrap_with=[[1, 2], [-1, 2], [-2, 3]]) as s:   # PySAT's Solver interface
    s.solve()                      # True
    s.model()                      # [-1, 2, 3]
    s.solve(assumptions=[-3])      # False; s.core() == [-3]
sat.at_most_k([1, 2, 3, 4], 2)     # clauses, auxiliary variables from 5
sat.read_dimacs(open("f.cnf").read())

g = graph.Graph(4, [(0, 1), (1, 2, 5), (2, 3)])     # or Graph(networkx_graph), Graph({u: [v, ...]})
graph.shortest_path_lengths(g, 0)                   # {0: 0, 1: 1, 2: 6, 3: 7}
graph.maximum_flow(g, 0, 3)                         # (1, {0: {1: 1}, ...})
graph.greedy_color(networkx_graph)                  # networkx graphs are taken directly, labels kept

order = sets.Relation(4, [(0, 1), (1, 2)]).reflexive_transitive_closure()
sets.hasse_diagram(order).pairs()                   # [(0, 1), (1, 2)]
sets.bell(30)                                       # 846749014511809332450147, exact past 64 bits
list(sets.set_partitions("abc"))                    # enumerators are iterators, as itertools'

m = csp.Model()
x, y = m.int_var(0, 9, "x"), m.int_var(0, 9, "y")
m.add(2 * x + 3 * y <= 20)                          # linear constraints from Python's operators
m.add(x != y)
m.maximize(x + y)
r = csp.solve(m)                                    # r.status == "optimal", r[x] == 9, r.objective == 9

p = logic.Program("app([], L, L). app([H|T], L, [H|R]) :- app(T, L, R).")
[a["X"] for a in p.query("app(X, [c], [a, b, c])")]  # [[Atom('a'), Atom('b')]]
logic.unify("f(X, b)", "f(a, Y)")                   # {'X': Atom('a'), 'Y': Atom('b')}
logic.Datalog("e(1, 2). e(2, 3). p(X, Y) :- e(X, Y). p(X, Y) :- e(X, Z), p(Z, Y).").query("p(1, X)")  # [(2,), (3,)]
cnf = logic.Formula.parse("(a -> b) & a & !b").tseitin()
sat.solve(cnf)                                      # None: unsatisfiable

asp.answer_sets("a :- not b. b :- not a.")         # [frozenset({'a'}), frozenset({'b'})]
```

- **`logical.sat`**: `Solver` (`add_clause`, `add_clauses`/`append_formula`, `new_var`, `solve(assumptions,
  max_conflicts=)` → `True`/`False`/`None`, `model`, `core`, `value`, `proof` (DRAT), `enum_models`, `stats`,
  `interrupt`, the cardinality constraints, PySAT's `get_model`/`get_core`/`solve_limited`/`conf_budget`…, a context
  manager); `solve(clauses)`; `read_dimacs`/`to_dimacs`; `at_most_one`, `exactly_one`, `at_most_k`, `at_least_k`,
  `exactly_k`; `pigeonhole`, `random_k_cnf`; `check_proof`. A search runs without the GIL and stops on Ctrl-C.
- **`logical.graph`**: immutable `Graph`/`DiGraph` (vertex count and edges, networkx graphs, adjacency dicts,
  labelled edge lists); `bfs`, `dfs_preorder_nodes`, `connected_components`, `strongly_connected_components`,
  `topological_sort`, `is_bipartite`, `shortest_path_lengths`/`shortest_path` (Dijkstra, Bellman–Ford, BFS),
  `all_pairs_shortest_path_lengths`, `minimum_spanning_tree`, `maximum_flow`/`minimum_cut`,
  `max_bipartite_matching`, `maximum_matching`, `greedy_color`, `max_clique`, `bridges`, `articulation_points`,
  `eulerian_circuit`/`eulerian_path`, `transitive_closure`. Weights are exact 64-bit integers.
- **`logical.sets`**: immutable, hashable `Relation` (properties, closures, composition, image, `|`, `&`),
  `equivalence_classes`, `hasse_diagram`, the order functions (extremal elements, bounds, suprema, chains,
  antichains, linear extension, Dilworth); `binomial`, `factorial`, `stirling2`, `bell`; the iterators `power_set`,
  `combinations`, `permutations`, `set_partitions`, `product`.
- **`logical.csp`**: `Model` with `int_var(lo, hi)` / `int_var(values)` / `bool_var()`, variables combining into
  linear expressions and constraints with `+ - * <= >= < > == !=`; `add`, `reify`, `imply`, `all_different`
  (Régin's filtering or value elimination, with offsets), `element`, `table`, `clause`, `minimum`, `maximum`, `abs`,
  `times`, `count`, `minimize`/`maximize`; `solve` (first-fail, dom/wdeg or input order; min, max, split or random
  values; Luby restarts; large neighbourhood search; node and failure budgets) returning a `Result` (`status`, `values`, `objective`, `stats`,
  `result[x]`), `solve_all` (an iterator), `propagate` (the root domains). A search runs without the GIL and answers
  Ctrl-C and `Model.interrupt()`.
- **`logical.logic`**: `Program` (Prolog: `consult`, `query` as a lazy iterator of answer dicts, `solve_all`, an
  inference budget, `interrupt`), terms as Python values (`int`, `Atom`, `Var`, `Term`, `list`) and `to_prolog`;
  `unify`; `Datalog` (stratified, semi-naive: `query`, `facts`); `Formula` (`parse`, operators, `evaluate`,
  `truth_table`, `satisfiable`, `tautology`, `equivalent`, `nnf`, `simplify`, `to_cnf`, `tseitin` → a `CNF` that
  `logical.sat.Solver` takes as is). A syntax error raises `ParseError` (a `SyntaxError` with line and column).
- **`logical.asp`**: `Solver(text, max_size=...)` (parse + ground once), `answer_sets()` as a generator of shown
  atoms, and `optimum(strategy="linear"|"core_guided"|"race")` (best answer set plus costs, priorities and an optimality
  flag); conveniences `answer_sets(text, ...)` and `optimum(text, ...)`; `Stats` counters. Parse errors are
  `ParseError`, grounding over `max_size` is `GroundingError`, and Ctrl-C stops parsing, grounding and solving.

Wrong types raise `TypeError`, bad values `ValueError`, vertices or elements out of range `IndexError`. Regarding
threading: multiple threads may query a shared `Program` or solve a shared `Model` concurrently (each call snapshots
the object, so searches run in parallel on independent copies); modifications (`consult`, `add_var`, `add` constraints)
and mutation of a single `Solver` or query enumerator are single-threaded (a second concurrent call raises
`RuntimeError`). A search may be stopped from another thread via `interrupt()`. On free-threaded CPython (3.14t+), the
library works without the GIL. Timings against PySAT, networkx, OR-Tools CP-SAT and Python are in
[BENCHMARKS.md](https://github.com/RECHE23/LogicAL/blob/main/BENCHMARKS.md).

## Computing during compilation

C++20 lets a constant expression allocate, a `std::vector` or a solver's whole state, as long as everything it
allocates is freed before it ends. LogicAL is written to that rule: every function is `constexpr`, its storage is
`std::vector`, `std::array`, `std::string`, `std::optional` and `dynamic_bitset` (never `std::map`, `std::function`
or iostreams), and its randomness is `splitmix64`. So a solve runs unchanged inside a `static_assert`, and a result
the compiler computed is carried into the program by `freeze`, which leaves a `std::array` owning no heap memory:

```cpp
constexpr auto primes = logical::freeze<[] {
  std::vector<std::uint32_t> out;
  const logical::dynamic_bitset sieve {primes_below(100)};
  for (std::size_t p {sieve.find_first()}; p != logical::dynamic_bitset::npos; p = sieve.find_next(p)) {
    out.push_back(static_cast<std::uint32_t>(p));
  }
  return out;
}>(); // std::array<std::uint32_t, 25>
```

An error is an exception (`std::invalid_argument`, `std::out_of_range`, `std::length_error`): thrown during
compilation, it is a compile error carrying its message. The compilers' default constant-evaluation limits bound
what fits; each layer's tests solve a non-trivial instance there (`make constexpr-check`).

## Toolchains

The code is written for GCC 14 and 15 and Clang 21, built with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion
-Wsign-conversion -Werror`; CI adds MSVC 2022 (Windows x64) and Ubuntu 24.04's GCC 13 (Linux arm64), and runs the
suite under ASan and UBSan. CMake 3.16 or newer; Python 3.11 or
newer for the binding. SciForge's quality bar holds: 100 % coverage on every dimension, both compilers, lint,
format, MISRA-oriented analysis, sanitizers, and comparative fuzzing of each layer against an independent oracle.
[CONTRIBUTING.md](https://github.com/RECHE23/LogicAL/blob/main/CONTRIBUTING.md) gives the build and the gates.

## Changes

[CHANGELOG.md](https://github.com/RECHE23/LogicAL/blob/main/CHANGELOG.md) lists what each release adds, changes and fixes.

## License

MIT — see [LICENSE](LICENSE).

## Author

René Chenard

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

LogicAL is young: its core is complete and its layers are being written. The table below says where each stands;
the [CHANGELOG](https://github.com/RECHE23/LogicAL/blob/main/CHANGELOG.md) says what each release adds. Nothing has been published to PyPI yet.

## Layers

```
            csp  ──────────┐        finite-domain variables, propagators, search, optimisation
             │             │
   logic ── sat           graph     terms, unification, propositional → CNF, Datalog, SLD resolution
     │       │             │        CDCL satisfiability; graphs: traversal, paths, flows, matching…
     └───────┴──── sets ───┘        finite sets over a universe, binary relations and their closures
                    │
                   core             dynamic_bitset, splitmix64, freeze
```

| Layer | Namespace | What it holds | Checked against | Status |
| --- | --- | --- | --- | --- |
| `core` | `logical` | `dynamic_bitset`, the `splitmix64` generator, `freeze` | exhaustive tests | available |
| `sets` | `logical::sets` | finite sets over a universe, binary relations and their closures, combinatorics | Python `set`, brute force | in development |
| `graph` | `logical::graph` | traversal, shortest paths, spanning trees, flows, matchings | networkx | in development |
| `sat` | `logical::sat` | CNF, DIMACS, CDCL satisfiability, proofs | PySAT, brute force | in development |
| `logic` | `logical::logic` | terms, unification, propositional logic to CNF, Datalog, SLD resolution | SWI-Prolog, truth tables | in development |
| `csp` | `logical::csp` | finite-domain variables, propagators, search, optimisation | OR-Tools, python-constraint, MiniZinc | planned |

A layer includes only the layers below it. Each has one umbrella header, `<logical/<layer>/<layer>.hpp>`;
`<logical/logical.hpp>` includes them all.

## Scope and non-goals

- **In scope:** exact, complete algorithms over finite structures, with explicit budgets (conflicts, nodes, depth)
  where a search can run long: a search that runs out answers *unknown*, never loops forever.
- **Deterministic:** randomness (restarts, tie-breaking) comes from `splitmix64` with an explicit seed, so a result
  is a pure function of the input and the seed, on every platform and at compile time alike.
- **Non-goals:** numerical optimisation (NumericAL's), symbolic algebra, theorem proving beyond first-order
  resolution, SMT theories, parallel search, and any surface language.

## Install

For C++, add `include/` to the include path, or after `cmake --install`, in your `CMakeLists.txt`:

```cmake
find_package(logical CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE logical::logical) # C++20
```

`add_subdirectory` and `FetchContent` give the same target. The Python distribution is `logic-al` (module
`logical`), built from a checkout for now:

```sh
pip install .        # one cp311 abi3 wheel for CPython 3.11 and later; free-threaded 3.14t and 3.15t their own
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

Python: the package carries the headers and the compiled extension; the layers' functions are **planned** and will
be bound as each layer is completed.

```python
import logical
logical.__version__      # "2026.12.0"
logical.get_include()    # the directory holding <logical/logical.hpp>, for a C++ build
```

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

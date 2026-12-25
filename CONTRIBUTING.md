# Contributing to LogicAL

LogicAL is a header-only C++20 library for discrete and logical problems, every algorithm `constexpr`, with an abi3
Python binding (`scilang-logical`). [docs/design.md](docs/design.md) is its contract: the layers, the constexpr rules, the
conventions and the quality bar. A few practices keep its answers right and its gates honest.

## Building and testing

The library needs only a C++20 compiler. The test suite, the benchmarks, the binding and the lint tooling need
[SciForge](https://github.com/RECHE23/sciforge) checked out **as a sibling** (the test harness, the bench collector,
the binding substrate, the lint configuration and the shared `make/quality.mk`):

```
Projects/
  LogicAL/         <- here
  sciforge/        <- git clone https://github.com/RECHE23/sciforge
```

The fuzz campaigns and comparative benchmarks need their oracles (python-sat, networkx, OR-Tools, z3, clingo,
python-constraint) in a virtual environment at `.venv/`, which the Makefile uses when it exists. A campaign whose
oracle is missing is skipped, unless `LOGICAL_REQUIRE_ORACLES=1` (set in CI) makes it fail:

```sh
python3 -m venv .venv && .venv/bin/pip install 'python-sat[pb]' 'pindakaas<0.7' networkx ortools z3-solver python-constraint hypothesis numpy clingo setuptools
```

Then, from `LogicAL/`:

```sh
make check-commit   # before each commit: format, version, each header alone, Doxygen, coverage at 100 % on every dimension
make check-push     # before each push: the above, workflows, pins, CI's Doxygen, MISRA, lint, the static_asserts under
                    # both compilers, the suite under GCC 14 and under ASan + UBSan, the Python suite, a short fuzzing
make check-release  # before a release: the above and the long fuzzing
```

`make help` lists the single steps. `TESTS='test_sat_*.cpp'` builds one layer's tests alone, and with
`COV_PATHS=include/logical/sat` measures that layer's coverage by its own tests.

## Adding to a layer

- **Everything `constexpr`**, within the storage docs/design.md allows (`std::vector`, `std::array`,
  `std::optional`, `dynamic_bitset`…), no `static` locals, no `reinterpret_cast`, no virtual dispatch outside the
  three interfaces docs/design.md lists. A search takes a budget, named as docs/design.md's table does, and reports
  *unknown* when it runs out. Threads only beside the algorithms, in the run-time portfolios (`core/race.hpp`).
- **Tests** in `tests/test_<layer>_<topic>.cpp` (picked up by the build's glob): every line, function, region and
  branch of the headers, the errors included, and `static_assert`s that solve a non-trivial instance during
  compilation, sized for the compilers' default limits (`make constexpr-check` runs them under Clang and GCC at -O0).
- **A fuzz driver and campaign**: `fuzz/<layer>_driver.cpp` reads problems on standard input and writes answers;
  `fuzz/<layer>.py --seed S --iterations N --driver PATH` compares it with an oracle, checks every certificate (a model
  satisfies every clause, a matching is a matching), and prints the seed and the shrunk instance of a disagreement.
  `make fuzz` builds every driver and runs every campaign. A layer bound to Python also has `fuzz/py_<layer>.py`,
  which compares the binding with an oracle through its API; `make fuzz-python` runs every one.
- **Benchmarks**: `benchmarks/bench_<layer>.cpp` on `<sciforge/bench.hpp>` (`make bench`), and
  `benchmarks/bench_<layer>_compare.py --driver PATH` against the oracle (`make bench-compare`). They inform; they never
  gate.

## Conventions the gates and the tests hold

- **A gate's green means the gate ran.** A new check is shown to fail once, with its subject broken on purpose,
  before it is trusted. A gate whose tool is missing says so and fails, or skips with a warning where CI is the
  backstop; it never passes silently.
- **An answer is checked, not only compared.** Where an algorithm returns a certificate, the tests and the fuzzers
  check the certificate itself.
- **Comments state constraints, not history.** Say why the code must be as it is (a bound, a compiler's behaviour, a
  measured cost); the history belongs in the commit message.
- **A change that can break code** is listed under **Breaking** in `CHANGELOG.md` and held for a month's first
  release.

## Reporting

Bugs and wrong answers: an issue with the input (or the seed and instance a fuzz campaign printed) and the expected
result. Security issues: see [SECURITY.md](SECURITY.md).

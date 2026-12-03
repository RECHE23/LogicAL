# Changelog

All notable changes to LogicAL. Versions are calendar-based (`YYYY.M.PATCH`, the patch resetting each month; PEP 440
drops leading zeros). The project holds SciForge's quality bar (its `CONVENTIONS.md`): 100 % coverage of `include/`
on every dimension, Clang and GCC, sanitizers, MISRA-oriented analysis, and comparative fuzzing against an oracle per
layer. A change that can break code is listed under **Breaking** and held for a month's first release.

## Unreleased

### Added
- **The core**: `logical::dynamic_bitset`, a bitset sized at run time and usable in constant evaluation;
  `logical::splitmix64`, a deterministic generator; `logical::freeze`, which carries a range computed during
  compilation into the program as a `std::array`.
- **The build**: a header-only CMake package (`find_package(logical)`, target `logical::logical`), the test suite on
  SciForge's harness, fuzz drivers and benchmarks built from `fuzz/*_driver.cpp` and `benchmarks/bench_*.cpp`, and
  the Makefile's gates (`make check-commit`, `check-push`, `check-release`).
- **The Python package** `logic-al` (module `logical`): an abi3 extension on SciForge's binding substrate, for now
  `__version__` and `get_include()`.

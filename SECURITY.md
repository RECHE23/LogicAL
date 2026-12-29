# Security Policy

## Supported versions

LogicAL ships under CalVer (`YYYY.M.PATCH`). Only the **most recent release** receives fixes; older releases do not.

| Version | Supported |
| --- | --- |
| latest release | ✅ |
| older releases | ❌ |

## Reporting a vulnerability

Please report security issues privately through GitHub's
**[Report a vulnerability](https://github.com/RECHE23/LogicAL/security/advisories/new)** (private vulnerability
reporting). Do **not** open a public issue for a security report.

## Threat model

LogicAL is a header-only C++20 library for discrete and logical problems, with an abi3 Python binding (`scilang-logical`).
Its inputs are finite structures: formulas, graphs, sets, terms and constraint models, given in memory or parsed
from text (DIMACS and the like).

**Malformed input.** A parser or a constructor given input it cannot accept (an index past its universe, a literal
of an undeclared variable, a truncated file) throws `std::invalid_argument`, `std::out_of_range` or
`std::length_error`; it never reads or writes out of bounds. A crash, an out-of-bounds access or undefined behaviour
on any input is in scope. The suite runs under AddressSanitizer and UndefinedBehaviorSanitizer, and the fuzz
campaigns feed random and adversarial instances to sanitized drivers.

**Work.** Many of the problems LogicAL decides are NP-hard or worse: their cost can grow exponentially in the input.
Every search therefore takes an explicit budget (conflicts, nodes, depth, inferences) and answers *unknown* when it
runs out; none loops forever. Bound the size of what you accept from untrusted callers, and the budgets you give,
by the time and memory you can spend. A search that exceeds its budget, or memory that grows past what the input and
budget justify, is in scope.

**Wrong answers.** A wrong *satisfiable*, *unsatisfiable*, optimum or certificate is a bug, and a serious one where an
answer is relied on for a decision; please report it as one, with the instance.

**Determinism.** Every sequential result is a pure function of the input and the seed: the library keeps no global
state, so concurrent calls on distinct objects are safe. Only the parallel parts start threads: `logical::race`
(`core/race.hpp`) and the portfolios on it (`sat::portfolio`, `asp::minimise_race`, `csp::portfolio`, Python's
`optimum(strategy="race")`). They join every thread they start before returning, and the answer they report can vary
from run to run (which member answers first), though each is a correct answer.

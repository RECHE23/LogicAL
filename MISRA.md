# MISRA C++:2023 deviations

`make misra` runs clang-tidy with the **shared SciForge profile** (`lint/clang-tidy-misra` in SciForge), which covers
a material subset of MISRA C++:2023 through the cppcoreguidelines, cert, bugprone, hicpp and misc modules. The scope
is LogicAL's own headers (`--header-filter='include/logical/.*'`; a synthetic translation unit includes
`<logical/logical.hpp>`); `make lint` runs clang-tidy over the tests as well, with this repository's `.clang-tidy`.
The profile's deviations, the checks left disabled because they conflict with idiomatic header-library choices,
apply to LogicAL as to the rest of the ecosystem and are documented in SciForge's own MISRA notes.

LogicAL disables no further check. Its constexpr contract (docs/design.md) already keeps out much of what MISRA
restricts: no `reinterpret_cast`, no `goto`, no `static` or `thread_local` state, no dynamic memory outside the
standard containers, no uninitialised locals, and virtual dispatch only at two interfaces a caller implements (the SAT
solver's external `sat::propagator`, which ASP's unfounded-set check is, and the clause sink of the PB encoders).

A suppression, where one is unavoidable, is a `NOLINT` naming its check and its reason on the line, and is listed
here by family with why it is suppressed rather than rewritten. There are three families, five lines in all:

- `hicpp-explicit-conversions`, `google-explicit-constructor` (2, `csp/model.hpp`): `linear_expr`'s constructors from
  an integer and from a variable are implicit, so that a constraint reads as written (`x + 1`, `2 * x`).
- `readability-redundant-casting` (2, `sat/pb.hpp`): `std::bit_width` returned its argument's type before LWG 3656;
  the casts to `int` are redundant only with libraries that have the fix.
- `clang-analyzer-core.NonNullParamChecker` (1, `sat/solver.hpp`): a false positive, the index being checked against
  the vector's size just before.

Every other MISRA-relevant concern is handled by keeping the check enabled and satisfying it.

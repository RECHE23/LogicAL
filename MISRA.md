# MISRA C++:2023 deviations

`make misra` runs clang-tidy with the **shared SciForge profile** (`lint/clang-tidy-misra` in SciForge), which covers
a material subset of MISRA C++:2023 through the cppcoreguidelines, cert, bugprone, hicpp and misc modules. The scope
is LogicAL's own headers (`--header-filter='include/logical/.*'`; a synthetic translation unit includes
`<logical/logical.hpp>`); `make lint` runs clang-tidy over the tests as well, with this repository's `.clang-tidy`.
The profile's deviations, the checks left disabled because they conflict with idiomatic header-library choices,
apply to LogicAL as to the rest of the ecosystem and are documented in SciForge's own MISRA notes.

LogicAL disables no further check. Its constexpr contract (docs/design.md) already keeps out much of what MISRA
restricts: no `reinterpret_cast`, no `goto`, no `static` or `thread_local` state, no virtual dispatch, no dynamic
memory outside the standard containers, no uninitialised locals.

A suppression, where one is unavoidable, is a `NOLINT` naming its check and its reason on the line, and is listed
here by family with why it is suppressed rather than rewritten. There is none yet: every MISRA-relevant concern is
handled by keeping the check enabled and satisfying it.

# Releasing LogicAL

How versions are numbered and cut, what may change between them, and the record of wrong answers that releases
shipped. The steps themselves are `make release` (SciForge's `tools/release.sh`); `CONTRIBUTING.md` holds the gates a
change passes first.

## Versions and breaking changes

Versions are calendar-based, `YEAR.MONTH.PATCH`, the patch resetting each month (`2026.12.6`, then `2027.1.0`); PEP
440 drops leading zeros. `pyproject.toml` is the one source: `make release` writes the version into
`python/logical/__init__.py`, `share/minizinc/solvers/logical.msc` and `include/logical/version.hpp`, CMake reads it,
and `make version-check` refuses any drift.

A change that can break code (a removed or renamed name, a changed signature, default or result) is listed under
**Breaking** in `CHANGELOG.md` and held for a month's first release, so that a patch release never breaks code.
Where it can, a replaced name stays as an alias of the new one (`logical.sat` keeps `conflict_limit` beside
`max_conflicts`), so that existing code keeps working.

## Release cadence

At most one release a month carries breaking changes: the first of the month. Patch releases follow when fixes or
additions justify one, a wrong answer fixed above all. `make release` cuts one from `main` only when `main` is level
with the remote and its CI (`ci.yml`) has passed on the commit to tag; it files `## Unreleased` under the new version,
annotates the tag with that section, and pushes the commit and the tag together. The tag publishes: the Release
workflow builds the wheels and the sdist, uploads them to PyPI and creates the GitHub release. `make release
DRY_RUN=1` rehearses every guard without committing, tagging or pushing.

Before a release, new features wait on a branch: what ships is what was reviewed. The release notes name every
defect of the previous release that the new one fixes, wrong answers first.

## Stable surface

LogicAL is Alpha (`Development Status :: 3 - Alpha`). What the breaking-change rule above covers:

- the C++ names of `include/logical/` in the namespaces `logical`, `logical::sat`, `logical::graph`, `logical::sets`,
  `logical::logic`, `logical::csp` and `logical::asp`, but not `detail` namespaces nor names documented as internal;
- the Python modules `logical.sat`, `logical.graph`, `logical.sets`, `logical.csp`, `logical.logic` and
  `logical.asp`, as their stubs (`*.pyi`) type them, but not `logical._logical`;
- the MiniZinc solver (`share/minizinc/solvers/logical.msc`, `share/minizinc/logical/`) and the flags of
  `csp_runner` it calls.

Not covered: statistics fields, the text of error messages, the order of equal-cost answers, benchmark runners
other than `csp_runner`, and performance. Which answer comes back can change between releases wherever several are
correct (a model, a core, an optimal solution among equals); that an answer is correct cannot.

LogicAL leaves Alpha after six weeks in which no wrong answer is found in a release, on top of the gates.

## Correctness record

Every wrong answer, crash or abort that a release shipped, from 2026.12.6 on: the release that shipped it, when it
was found, and the commit that fixed it. The six weeks of the rule above start again at each entry.

| Defect | Shipped in | Found | Fixed in |
|---|---|---|---|
| CSP `times` (`z = x·y`) could learn a nogood that cut off solutions: a worse optimum reported as optimal, or a satisfiable model as unsatisfiable | 2026.12.6 and before | 2026-12-27 (LNS dives, then a brute-force comparison) | `a7d8b56`, in 2027.1.0 |
| ASP: a `#const` defined from another `#const` was left unresolved, which gave wrong answer sets | 2026.12.6 | 2026-12-26 (audit L-24) | `6dbb609`, in 2027.1.0 |
| `race`, and the portfolios on it, ended the process (`std::terminate`) when the system refused a thread after the first | 2026.12.6 | 2026-12-26 (audit L-20) | `6dbb609`, in 2027.1.0 |
| CSP `table` could accept a false solution when one variable filled several columns, or was made equal to another by `x == y` | 2026.12.6 and before | 2026-12-29 (audit L-39) | `d7c628e`, in 2027.1.0 |

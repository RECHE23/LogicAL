"""Comparative fuzzing of logical.asp through its Python API against clingo 5.8.

The programs are fuzz/asp.py's (the normal subset, aggregates and objectives, cycles through aggregates). Each case
checks, against clingo run as a separate process:

- the answer sets of `asp.answer_sets`, then of a `Solver` enumerating under a small conflict budget and resumed
  after each "unknown", until `status` is "unsatisfiable"; the two must agree, in number too (two answer sets may
  show the same atoms), and `stats.answers` must count them;
- with an objective, the optimum costs of `asp.optimum` under both strategies (levels whose cost is zero ignored, as
  fuzz/asp.py does), and `optimal` set.

A disagreement prints the seed, the case and the program, and the campaign exits non-zero.

    python3 fuzz/py_asp.py --seed 1 --iterations 1000
"""
import argparse
import random
import subprocess
import sys

from asp import canonical, generate, generate_aggregates, generate_cycles, nonzero, oracle
from oracles import missing

from logical import asp

COUNTS = {"agree": 0, "skipped": 0, "optimised": 0, "resumed": 0}

# Messages of a program the library refuses on purpose (as fuzz/asp.py skips them).
REFUSALS = ("unsafe variable", "not supported yet", "head-cycle-free")


def enumerate_in_steps(text, rng):
    """The answer sets of a Solver resumed after each budget that runs out, and the number of resumptions."""
    solver = asp.Solver(text)
    found = []
    resumed = 0
    budget = rng.choice((1, 2, 5, 20))
    while True:
        found.extend(solver.answer_sets(max_conflicts=budget))
        if solver.status == "unsatisfiable":
            break
        if solver.status != "unknown":
            raise AssertionError(f"enumeration ended with status {solver.status!r}")
        resumed += 1
    if solver.stats.answers != len(found):
        raise AssertionError(f"stats.answers {solver.stats.answers}, {len(found)} answer sets")
    return found, resumed


def optimum_costs(text, strategy):
    best = asp.optimum(text, strategy=strategy)
    if best is None:
        return "unsatisfiable"
    if not best.optimal:
        raise AssertionError(f"{strategy}: an optimum without a budget not proved optimal")
    return nonzero(best.costs)


def run_case(rng, seed, case, python):
    """One program; False when it disagrees."""
    program = (generate, generate_aggregates, generate_cycles)[case % 3](rng)

    def fail(message):
        print(f"fuzz/py_asp.py: DISAGREEMENT seed {seed} case {case}: {message}\n{program}")
        return False

    expected = oracle(program, python)
    if expected is None:
        COUNTS["skipped"] += 1
        return True
    try:
        whole = asp.answer_sets(program)
        stepped, resumed = enumerate_in_steps(program, rng)
    except ValueError as error:
        if any(word in str(error) for word in REFUSALS):
            COUNTS["skipped"] += 1
            return True
        return fail(f"refused: {error}")
    except (asp.ParseError, asp.GroundingError, AssertionError) as error:
        return fail(f"{type(error).__name__}: {error}")
    if canonical(whole) != expected:
        return fail(f"answer_sets {canonical(whole)}, clingo {expected}")
    # Two answer sets may show the same atoms: the counts compare, not the sets alone.
    if len(stepped) != len(whole) or canonical(stepped) != expected:
        return fail(f"enumeration in steps {len(stepped)} {canonical(stepped)}, at once {len(whole)}, clingo {expected}")
    COUNTS["resumed"] += resumed > 0
    if any(word in program for word in ("#minimize", "#maximize", ":~")):
        best = oracle(program, python, optimise=True)
        if best is not None:
            for strategy in ("linear", "core_guided"):
                try:
                    mine = optimum_costs(program, strategy)
                except AssertionError as error:
                    return fail(str(error))
                if mine != best:
                    return fail(f"{strategy} optimum {mine}, clingo {best}")
            COUNTS["optimised"] += 1
    COUNTS["agree"] += 1
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=1000)
    args = parser.parse_args()
    python = sys.executable
    try:
        check = subprocess.run([python, "-c", "import clingo"], timeout=5, check=False)
    except (FileNotFoundError, subprocess.TimeoutExpired):
        check = None
    if check is None or check.returncode != 0:
        missing("fuzz/py_asp.py: skipped, clingo is not installed in this Python")
    rng = random.Random(args.seed)
    for case in range(args.iterations):
        if not run_case(rng, args.seed, case, python):
            return 1
    print(f"fuzz/py_asp.py: {args.iterations} cases (seed {args.seed}): "
          + ", ".join(f"{k} {v}" for k, v in COUNTS.items()))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

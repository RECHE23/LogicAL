"""Comparative fuzzing of logical.sat through its Python API against PySAT (MiniSat 2.2, CaDiCaL 1.5.3) and, for
at most 12 variables, brute force.

Each case draws a formula (random k-SAT near the threshold, mixed clause lengths with units, duplicates, tautologies
and now and then an empty clause, pigeonhole, a cardinality encoding) and a mode: one solve; a sequence of solves
under random assumptions with clauses added between them; a solve recording a DRAT proof, replayed by
logical.sat.check_proof; a conflict budget (None accepted, any other answer checked); and every call fed malformed
arguments on purpose, which must raise TypeError or ValueError and leave the solver usable. A model must satisfy every
clause and assumption, a core must be a subset of the assumptions that the oracle refutes. A disagreement prints the
seed, the case and the formula, and the campaign exits non-zero; without PySAT it skips, saying so.

    python3 fuzz/py_sat.py --seed 1 --iterations 5000
"""
import argparse
import itertools
import random
import sys
from oracles import missing as oracle_missing

try:
    from pysat.solvers import Cadical153, Minisat22
except ImportError as missing:  # pragma: no cover - the oracle is optional
    oracle_missing(f"fuzz/py_sat.py: skipped, oracle unavailable ({missing})")

from logical import sat

COUNTS = {"sat": 0, "unsat": 0, "unknown": 0, "cores": 0, "proofs": 0, "brute": 0, "refusals": 0}


def satisfies(model, clauses):
    true = set(model)
    return all(any(lit in true for lit in c) for c in clauses)


def brute(n, clauses, assumptions=()):
    for bits in itertools.product((False, True), repeat=n):
        model = {v + 1 if bits[v] else -(v + 1) for v in range(n)}
        if all(a in model for a in assumptions) and all(any(lit in model for lit in c) for c in clauses):
            return True
    return False


def formula(rng):
    kind = rng.choice(["random3", "random3", "mixed", "pigeon", "cardinality"])
    if kind == "random3":
        n = rng.randint(3, 70)
        return n, [[v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), 3)]
                   for _ in range(round(rng.uniform(3.5, 5.0) * n))]
    if kind == "mixed":
        n = rng.randint(1, 30)
        clauses = []
        for _ in range(rng.randint(0, 5 * n)):
            k = min(rng.choice([1, 2, 2, 3, 3, 4, 6]), n)
            c = [v if rng.random() < 0.5 else -v for v in (rng.randint(1, n) for _ in range(k))]  # duplicates too
            if rng.random() < 0.05:
                c.append(-c[0])  # a tautology
            if rng.random() < 0.01:
                c = []
            clauses.append(c)
        return n, clauses
    if kind == "pigeon":
        holes = rng.randint(1, 6)
        return sat.pigeonhole(max(1, holes + rng.choice([-1, 0, 1, 1])), holes)
    n = rng.randint(2, 9)
    lits = [v if rng.random() < 0.5 else -v for v in range(1, n + 1)]
    k = rng.randint(0, n)
    clauses = rng.choice([sat.at_most_k, sat.at_least_k, sat.exactly_k])(lits, k)
    clauses += [[v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), 2)] for _ in range(n)]
    return max([abs(lit) for c in clauses for lit in c] + [n]), clauses


def check(ours, oracle, clauses, assumptions, n, fail):
    answer = ours.solve(assumptions=assumptions)
    expected = oracle.solve(assumptions=assumptions)
    if answer != expected:
        fail(f"answer {answer}, oracle {expected}, assumptions {assumptions}")
    if n <= 12:
        COUNTS["brute"] += 1
        if brute(n, clauses, assumptions) != answer:
            fail("brute force disagrees")
    if answer:
        COUNTS["sat"] += 1
        model = ours.model()
        if not satisfies(model, clauses) or not set(assumptions) <= set(model):
            fail(f"the model {model} breaks a clause or an assumption")
    else:
        COUNTS["unsat"] += 1
        core = ours.core()
        if not set(core) <= set(assumptions):
            fail(f"the core {core} is not within the assumptions")
        if assumptions:
            COUNTS["cores"] += 1
            with Minisat22(bootstrap_with=clauses) as refute:
                if refute.solve(assumptions=core):
                    fail(f"the core {core} is satisfiable")


def refusals(rng, s):
    bad = [([0], ValueError), ([2**31], ValueError), (["1"], TypeError), ([1.5], TypeError), (None, TypeError),
           (3, TypeError), ([[1]], TypeError), ([True], TypeError), ([-(2**40)], ValueError)]
    clause, error = rng.choice(bad)
    try:
        s.add_clause(clause)
    except error:
        COUNTS["refusals"] += 1
    else:
        raise AssertionError(f"add_clause({clause!r}) did not raise {error.__name__}")
    try:
        s.solve(assumptions=clause)
    except error:
        COUNTS["refusals"] += 1
    else:
        raise AssertionError(f"solve(assumptions={clause!r}) did not raise {error.__name__}")


def run_case(rng, seed, case):
    n, clauses = formula(rng)
    mode = rng.choice(["plain", "assumptions", "assumptions", "proof", "budget", "refusals"])

    def fail(message):
        print(f"fuzz/py_sat.py: DISAGREEMENT seed {seed} case {case} mode {mode}: {message}\n"
              f"  formula ({n} variables): {clauses}")
        sys.exit(1)

    oracle_type = rng.choice([Minisat22, Cadical153])
    with sat.Solver(bootstrap_with=clauses, proof=mode == "proof") as ours, oracle_type(bootstrap_with=clauses) as oracle:
        if mode == "plain":
            check(ours, oracle, clauses, [], n, fail)
        elif mode == "assumptions":
            for _ in range(rng.randint(1, 5)):
                assumptions = [v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), rng.randint(0, min(n, 5)))]
                check(ours, oracle, clauses, assumptions, n, fail)
                extra = [v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), min(n, rng.randint(1, 3)))]
                clauses = clauses + [extra]
                ours.add_clause(extra)
                oracle.add_clause(extra)
        elif mode == "proof":
            answer = ours.solve()
            if answer != oracle.solve():
                fail("answer differs")
            if answer is False:
                COUNTS["proofs"] += 1
                if not sat.check_proof(clauses, ours.proof(), num_vars=n):
                    fail("the DRAT proof does not check")
        elif mode == "budget":
            answer = ours.solve(conflict_limit=rng.randint(0, 50))
            if answer is None:
                COUNTS["unknown"] += 1
                answer = ours.solve()
            if answer != oracle.solve():
                fail("answer differs after a budget")
            if answer and not satisfies(ours.model(), clauses):
                fail("the model breaks a clause")
        else:
            refusals(rng, ours)
            check(ours, oracle, clauses, [], n, fail)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=3000)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    for case in range(args.iterations):
        run_case(rng, args.seed, case)
    print(f"fuzz/py_sat.py: {args.iterations} cases agree (seed {args.seed}): "
          + ", ".join(f"{k} {v}" for k, v in COUNTS.items()))


if __name__ == "__main__":
    main()

"""Times logical::sat (through fuzz/sat_driver.cpp, built with optimisation) against PySAT's CaDiCaL 1.5.3 and MiniSat
2.2 on the same instances: uniform random 3-SAT at the threshold ratio 4.26 (150 to 250 variables) and pigeonhole
PHP(n + 1, n) for n = 7 to 9. Each time is that of the solve call alone (the formula loaded beforehand), the median
over the instances of a row. Informational: it never gates.

    python3 benchmarks/bench_sat_compare.py --driver build/sat_driver [--instances 10] [--seed 1]
"""
import argparse
import random
import statistics
import subprocess
import sys
import time

try:
    from pysat.solvers import Cadical153, Minisat22
except ImportError as error:  # pragma: no cover - the oracle is optional
    print(f"bench_sat_compare.py: skipped, PySAT unavailable ({error})")
    sys.exit(0)


def random_3sat(rng, n):
    m = round(4.26 * n)
    clauses = []
    for _ in range(m):
        vs = rng.sample(range(1, n + 1), 3)
        clauses.append([v if rng.random() < 0.5 else -v for v in vs])
    return n, clauses


def pigeonhole(holes):
    pigeons = holes + 1
    var = lambda p, h: p * holes + h + 1
    clauses = [[var(p, h) for h in range(holes)] for p in range(pigeons)]
    for h in range(holes):
        for p in range(pigeons):
            for q in range(p + 1, pigeons):
                clauses.append([-var(p, h), -var(q, h)])
    return pigeons * holes, clauses


def driver_times(driver, instances):
    text = []
    for n, clauses in instances:
        text.append("o time")
        text.append(f"p cnf {n} {len(clauses)}")
        text += [" ".join(map(str, c + [0])) for c in clauses]
        text.append("e")
    out = subprocess.run([driver], input="\n".join(text) + "\n", capture_output=True, text=True, check=True)
    times, answers = [], []
    for line in out.stdout.splitlines():
        if line.startswith("t "):
            times.append(float(line[2:]))
        elif line.startswith("s "):
            answers.append(line[2:] == "SATISFIABLE")
    return times, answers


def oracle_times(solver_class, instances):
    times, answers = [], []
    for _, clauses in instances:
        with solver_class(bootstrap_with=clauses) as s:
            start = time.perf_counter()
            answers.append(s.solve())
            times.append(time.perf_counter() - start)
    return times, answers


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--driver", required=True)
    parser.add_argument("--instances", type=int, default=10)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    rows = [(f"random 3-SAT n={n}", [random_3sat(rng, n) for _ in range(args.instances)]) for n in (150, 200, 250)]
    rows += [(f"pigeonhole PHP({h + 1},{h})", [pigeonhole(h)]) for h in (7, 8, 9)]
    print(f"{'workload':<26}{'logical (ms)':>14}{'CaDiCaL (ms)':>14}{'MiniSat (ms)':>14}   answers")
    for name, instances in rows:
        ours, ours_answers = driver_times(args.driver, instances)
        cadical, cadical_answers = oracle_times(Cadical153, instances)
        minisat, _ = oracle_times(Minisat22, instances)
        agree = "agree" if ours_answers == cadical_answers else "DISAGREE"
        sat = sum(cadical_answers)
        print(f"{name:<26}{1e3 * statistics.median(ours):>14.2f}{1e3 * statistics.median(cadical):>14.2f}"
              f"{1e3 * statistics.median(minisat):>14.2f}   {agree} ({sat}/{len(instances)} SAT)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

"""Times logical::csp (through fuzz/csp_driver.cpp, built with optimisation) against OR-Tools CP-SAT (one worker) and,
where it finishes in reasonable time, python-constraint, on the same models: N-queens (first solution for n = 20 and
50, every solution of 8-queens), SEND + MORE = MONEY, three hard 9×9 sudokus, Golomb rulers of 6 to 9 marks proven
optimal (all_different by Régin, and by Hall intervals for 8 and 9), and random binary CSPs (30 variables, 10 values, 150 table constraints) near the phase transition. Each time is
that of the solve alone (the model built beforehand), in milliseconds. Informational: it never gates.

    python3 benchmarks/bench_csp_compare.py --driver build/bench/fuzz/csp_driver [--seed 1]
"""
import argparse
import random
import subprocess
import sys
import time

try:
    from ortools.sat.python import cp_model
except ImportError as error:  # pragma: no cover - the oracle is optional
    print(f"bench_csp_compare.py: skipped, OR-Tools unavailable ({error})")
    sys.exit(0)

try:
    import constraint as python_constraint
except ImportError:  # pragma: no cover
    python_constraint = None


# A model: {"doms": [(lo, hi)], "alldiff": [[(x, offset)]], "lin": [(rel, c, [(a, x)])], "table": [(xs, tuples)],
# "obj": None | (sense, [(a, x)]), "mode": "solve" | "all"}.

def empty(mode="solve"):
    return {"doms": [], "alldiff": [], "lin": [], "table": [], "obj": None, "mode": mode, "level": "dom"}


def queens(n, mode):
    m = empty(mode)
    m["doms"] = [(0, n - 1)] * n
    m["alldiff"] = [[(i, 0) for i in range(n)], [(i, i) for i in range(n)], [(i, -i) for i in range(n)]]
    return m


def send_more_money():
    m = empty()
    m["doms"] = [(0, 9)] * 8  # S E N D M O R Y
    s, e, n, d, mm, o, r, y = range(8)
    m["alldiff"] = [[(i, 0) for i in range(8)]]
    m["lin"] = [("le", -1, [(-1, s)]), ("le", -1, [(-1, mm)]),
                ("eq", 0, [(1000, s), (100, e), (10, n), (1, d), (1000, mm), (100, o), (10, r), (1, e),
                           (-10000, mm), (-1000, o), (-100, n), (-10, e), (-1, y)])]
    return m


SUDOKUS = {
    "inkala": "8..........36......7..9.2...5...7.......457.....1...3...1....68..85...1..9....4..",
    "escargot": "..53.....8......2..7..1.5..4....53...1..7...6..32...8..6.5....9..4....3......97..",
    "17_clues": "4.....8.5.3..........7......2.....6.....8.4......1.......6.3.7.5..2.....1.4......",
}


def sudoku(grid):
    m = empty()
    m["doms"] = [(1, 9) if ch == "." else (int(ch), int(ch)) for ch in grid]
    for k in range(9):
        m["alldiff"].append([(9 * k + j, 0) for j in range(9)])
        m["alldiff"].append([(9 * j + k, 0) for j in range(9)])
        m["alldiff"].append([(9 * (3 * (k // 3) + j // 3) + 3 * (k % 3) + j % 3, 0) for j in range(9)])
    return m


def golomb(n, level="dom"):
    m = empty()
    m["level"] = level
    length = n * n
    m["doms"] = [(0, 0)] + [(1, length)] * (n - 1)
    diffs = []
    for i in range(n):
        for j in range(i + 1, n):
            d = len(m["doms"])
            m["doms"].append((1, length))
            m["lin"].append(("eq", 0, [(1, d), (-1, j), (1, i)]))
            diffs.append(d)
        if i + 1 < n:
            m["lin"].append(("le", -1, [(1, i), (-1, i + 1)]))
    m["alldiff"].append([(d, 0) for d in diffs])
    m["lin"].append(("le", -1, [(1, diffs[0]), (-1, diffs[-1])]))
    m["obj"] = ("minimize", [(1, n - 1)])
    return m


def random_csp(rng, n=30, d=10, constraints=150, tightness=0.35):
    m = empty()
    m["doms"] = [(0, d - 1)] * n
    for _ in range(constraints):
        a, b = rng.sample(range(n), 2)
        allowed = [[u, v] for u in range(d) for v in range(d) if rng.random() >= tightness]
        m["table"].append(([a, b], allowed))
    return m


def encode(m, search="first_fail min 0 0"):
    lines = [f"v {lo} {hi}" for lo, hi in m["doms"]]
    for group in m["alldiff"]:
        lines.append(f"alldiff {m['level']} " + " ".join(map(str, [len(group)] + [v for t in group for v in t])))
    for rel, c, terms in m["lin"]:
        lines.append(f"lin {rel} {c} " + " ".join(map(str, [len(terms)] + [v for t in terms for v in t])))
    for xs, tuples in m["table"]:
        lines.append(f"table {len(xs)} {len(tuples)} " + " ".join(map(str, xs + [v for t in tuples for v in t])))
    if m["obj"]:
        sense, terms = m["obj"]
        lines.append(f"{sense} " + " ".join(map(str, [len(terms)] + [v for t in terms for v in t])))
    lines.append("search " + search)
    lines.append("mode all 100000000" if m["mode"] == "all" else "mode solve")
    lines += ["time", "e"]
    return "\n".join(lines) + "\n"


def driver_time(driver, models, search):
    out = subprocess.run([driver], input="".join(encode(m, search) for m in models), capture_output=True, text=True,
                         check=True).stdout
    return sum(float(line[2:]) for line in out.splitlines() if line.startswith("t ")) * 1e3


def cpsat_time(models):
    total = 0.0
    for m in models:
        model = cp_model.CpModel()
        xs = [model.NewIntVar(lo, hi, "") for lo, hi in m["doms"]]
        for group in m["alldiff"]:
            model.AddAllDifferent([xs[x] + o for x, o in group])
        for rel, c, terms in m["lin"]:
            expr = sum(a * xs[x] for a, x in terms)
            model.Add(expr <= c if rel == "le" else expr == c)
        for vs, tuples in m["table"]:
            model.AddAllowedAssignments([xs[x] for x in vs], tuples)
        if m["obj"]:
            model.Minimize(sum(a * xs[x] for a, x in m["obj"][1]))
        solver = cp_model.CpSolver()
        solver.parameters.num_workers = 1
        if m["mode"] == "all":
            solver.parameters.enumerate_all_solutions = True

            class Counter(cp_model.CpSolverSolutionCallback):
                def on_solution_callback(self):
                    pass
            start = time.perf_counter()
            solver.Solve(model, Counter())
        else:
            start = time.perf_counter()
            solver.Solve(model)
        total += time.perf_counter() - start
    return total * 1e3


def pyconstraint_time(models):
    total = 0.0
    for m in models:
        p = python_constraint.Problem()
        for i, (lo, hi) in enumerate(m["doms"]):
            p.addVariable(i, list(range(lo, hi + 1)))
        for group in m["alldiff"]:
            for a in range(len(group)):
                for b in range(a + 1, len(group)):
                    (x, ox), (y, oy) = group[a], group[b]
                    p.addConstraint(lambda u, v, ox=ox, oy=oy: u + ox != v + oy, [x, y])
        for rel, c, terms in m["lin"]:
            p.addConstraint(lambda *vals, rel=rel, c=c, terms=terms:
                            (sum(a * v for (a, _), v in zip(terms, vals)) <= c) if rel == "le"
                            else (sum(a * v for (a, _), v in zip(terms, vals)) == c), [x for _, x in terms])
        start = time.perf_counter()
        if m["mode"] == "all":
            p.getSolutions()
        else:
            p.getSolution()
        total += time.perf_counter() - start
    return total * 1e3


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--driver", required=True)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    rows = [
        ("queens 20, first", [queens(20, "solve")], "first_fail min 0 0", True),
        ("queens 50, first", [queens(50, "solve")], "first_fail min 0 0", False),
        ("queens 8, all 92", [queens(8, "all")], "first_fail min 0 0", True),
        ("send+more=money", [send_more_money()], "first_fail min 0 0", True),
    ] + [(f"sudoku {name}", [sudoku(g)], "first_fail min 0 0", False) for name, g in SUDOKUS.items()] + [
        ("golomb 6, optimal", [golomb(6)], "input_order min 0 0", False),
        ("golomb 7, optimal", [golomb(7)], "input_order min 0 0", False),
        ("golomb 8, optimal", [golomb(8)], "input_order min 0 0", False),
        ("golomb 8, Hall intervals", [golomb(8, "bnd")], "input_order min 0 0", False),
        ("golomb 9, optimal", [golomb(9)], "input_order min 0 0", False),
        ("golomb 9, Hall intervals", [golomb(9, "bnd")], "input_order min 0 0", False),
        ("random csp ×10", [random_csp(rng) for _ in range(10)], "dom_wdeg min 0 0", False),
    ]
    print(f"{'instance':24s} {'logical':>10s} {'CP-SAT':>10s} {'python-constraint':>18s}   (ms)")
    for name, models, search, small in rows:
        ours = driver_time(args.driver, models, search)
        theirs = cpsat_time(models)
        pc = f"{pyconstraint_time(models):18.2f}" if small and python_constraint is not None else f"{'-':>18s}"
        print(f"{name:24s} {ours:10.2f} {theirs:10.2f} {pc}")


if __name__ == "__main__":
    main()

"""Comparative fuzzing of logical.csp through its Python API against brute force and, where it is importable,
OR-Tools CP-SAT.

Each case draws a small model: up to 6 variables over small domains (intervals or value sets, Boolean ones among
them) and up to 6 constraints of every kind the model takes (linear with <=, ==, != and the strict ones, reified and
half-reified linear, all_different at both consistency levels with and without offsets, element, table, clauses,
minimum, maximum, abs, times, count), variables drawn with repetition so that one variable often appears twice in a
constraint; an objective half the time. Every constraint is also written as a Python predicate, and:

- a solution found is checked against every predicate, an objective value against the expression;
- satisfiability, the optimum and the number of solutions (solve_all) are compared with brute force over the product
  of the domains, and with CP-SAT when importable (single worker);
- the root domains of propagate() must hold every solution's values, and be None only for an unsatisfiable model;
- a malformed constraint now and then must raise TypeError, ValueError or IndexError.

A disagreement prints the seed, the case and the model, and the campaign exits non-zero.

    python3 fuzz/py_csp.py --seed 1 --iterations 10000
"""
import argparse
import itertools
import random
import sys

from oracles import missing as oracle_missing, required

from logical import csp

try:
    from ortools.sat.python import cp_model
except ImportError as absent:  # pragma: no cover - the oracle is optional: the brute-force checks still run
    if required():
        oracle_missing(f"fuzz/py_csp.py: CP-SAT unavailable ({absent})")
    cp_model = None

COUNTS = {"sat": 0, "unsat": 0, "optimal": 0, "aliased": 0, "cp_sat": 0, "enumerated": 0, "refusals": 0}


def draw(rng):
    """A model as data: domains and constraints, each a (kind, arguments) record."""
    n = rng.randint(1, 6)
    domains = []
    for _ in range(n):
        kind = rng.random()
        if kind < 0.25:
            domains.append([0, 1])
        elif kind < 0.7:
            lo = rng.randint(-3, 2)
            domains.append(list(range(lo, lo + rng.randint(0, 4) + 1)))
        else:
            domains.append(sorted(set(rng.sample(range(-4, 6), rng.randint(1, 4)))))
    bools = [i for i, d in enumerate(domains) if set(d) <= {0, 1}]
    pick = lambda k: [rng.randrange(n) for _ in range(k)]  # noqa: E731 - with repetition: aliases
    constraints = []
    for _ in range(rng.randint(0, 6)):
        kind = rng.choice(["linear", "linear", "reify", "imply", "alldiff", "element", "table", "clause", "min", "max",
                           "abs", "times", "count"])
        if kind in ("linear", "reify", "imply"):
            vs = pick(rng.randint(1, 3))
            record = (vs, [rng.choice([-3, -2, -1, 1, 2, 3]) for _ in vs], rng.randint(-5, 5),
                      rng.choice(["<=", ">=", "<", ">", "==", "!="]))
            if kind == "linear":
                constraints.append(("linear", record))
            elif bools:
                constraints.append((kind, (rng.choice(bools), record)))
        elif kind == "alldiff":
            vs = pick(rng.randint(1, 4))
            offsets = [rng.randint(-2, 2) for _ in vs] if rng.random() < 0.3 else None
            constraints.append(("alldiff", (vs, offsets, rng.choice(["domain", "value"]))))
        elif kind == "element":
            constraints.append(("element", (rng.randrange(n), [rng.randint(-3, 4) for _ in range(rng.randint(1, 5))],
                                            rng.randrange(n))))
        elif kind == "table":
            vs = pick(rng.randint(1, 3))
            constraints.append(("table", (vs, [tuple(rng.randint(-2, 3) for _ in vs) for _ in range(rng.randint(0, 6))])))
        elif kind == "clause" and bools:
            constraints.append(("clause", ([rng.choice(bools) for _ in range(rng.randint(0, 2))],
                                           [rng.choice(bools) for _ in range(rng.randint(0, 2))])))
        elif kind in ("min", "max"):
            constraints.append((kind, (rng.randrange(n), pick(rng.randint(1, 3)))))
        elif kind == "abs":
            constraints.append(("abs", tuple(pick(2))))
        elif kind == "times":
            constraints.append(("times", tuple(pick(3))))
        elif kind == "count":
            constraints.append(("count", (pick(rng.randint(0, 3)), rng.randint(-1, 2), rng.randrange(n))))
    objective = None
    if rng.random() < 0.5:
        vs = pick(rng.randint(1, 3))
        objective = (vs, [rng.randint(-3, 3) for _ in vs], rng.randint(-5, 5), rng.random() < 0.5)
    return domains, constraints, objective


def linear_value(values, record):
    vs, coefs, _, _ = record
    return sum(c * values[v] for v, c in zip(vs, coefs))


def linear_holds(values, record):
    left, rhs, rel = linear_value(values, record), record[2], record[3]
    return {"<=": left <= rhs, ">=": left >= rhs, "<": left < rhs, ">": left > rhs, "==": left == rhs,
            "!=": left != rhs}[rel]


def holds(values, kind, args):
    if kind == "linear":
        return linear_holds(values, args)
    if kind == "reify":
        return (values[args[0]] == 1) == linear_holds(values, args[1])
    if kind == "imply":
        return values[args[0]] == 0 or linear_holds(values, args[1])
    if kind == "alldiff":
        vs, offsets, _ = args
        shifted = [values[v] + (offsets[i] if offsets else 0) for i, v in enumerate(vs)]
        return len(set(shifted)) == len(shifted)
    if kind == "element":
        i, array, r = args
        return 0 <= values[i] < len(array) and array[values[i]] == values[r]
    if kind == "table":
        return tuple(values[v] for v in args[0]) in args[1]
    if kind == "clause":
        return any(values[v] == 1 for v in args[0]) or any(values[v] == 0 for v in args[1])
    if kind == "min":
        return values[args[0]] == min(values[v] for v in args[1])
    if kind == "max":
        return values[args[0]] == max(values[v] for v in args[1])
    if kind == "abs":
        return values[args[0]] == abs(values[args[1]])
    if kind == "times":
        return values[args[0]] == values[args[1]] * values[args[2]]
    xs, value, n = args
    return values[n] == sum(values[x] == value for x in xs)


def build(domains, constraints, objective):
    m = csp.Model()
    xs = [m.int_var(d) if len(d) != d[-1] - d[0] + 1 or len(d) == 1 else m.int_var(d[0], d[-1]) for d in domains]

    def linear(record):
        vs, coefs, rhs, rel = record
        e = sum(c * xs[v] for v, c in zip(vs, coefs))
        return {"<=": e <= rhs, ">=": e >= rhs, "<": e < rhs, ">": e > rhs, "==": e == rhs, "!=": e != rhs}[rel]

    for kind, args in constraints:
        if kind == "linear":
            m.add(linear(args))
        elif kind == "reify":
            m.reify(xs[args[0]], linear(args[1]))
        elif kind == "imply":
            m.imply(xs[args[0]], linear(args[1]))
        elif kind == "alldiff":
            m.all_different([xs[v] for v in args[0]], args[2], offsets=args[1])
        elif kind == "element":
            m.element(xs[args[0]], args[1], xs[args[2]])
        elif kind == "table":
            m.table([xs[v] for v in args[0]], args[1])
        elif kind == "clause":
            m.clause([xs[v] for v in args[0]], [xs[v] for v in args[1]])
        elif kind == "min":
            m.minimum(xs[args[0]], [xs[v] for v in args[1]])
        elif kind == "max":
            m.maximum(xs[args[0]], [xs[v] for v in args[1]])
        elif kind == "abs":
            m.abs(xs[args[0]], xs[args[1]])
        elif kind == "times":
            m.times(xs[args[0]], xs[args[1]], xs[args[2]])
        else:
            m.count([xs[v] for v in args[0]], args[1], xs[args[2]])
    if objective is not None:
        vs, coefs, constant, maximize = objective
        e = sum((c * xs[v] for v, c in zip(vs, coefs)), constant)
        (m.maximize if maximize else m.minimize)(e)
    return m, xs


def cp_sat_answer(domains, constraints, objective):
    """CP-SAT's feasibility and optimum, for the kinds it states directly; None when a kind is left out."""
    if cp_model is None or any(k in ("count",) for k, _ in constraints):
        return None
    model = cp_model.CpModel()
    ys = [model.NewIntVarFromDomain(cp_model.Domain.FromValues(d), f"y{i}") for i, d in enumerate(domains)]

    def linear(record):
        vs, coefs, rhs, rel = record
        e = sum(c * ys[v] for v, c in zip(vs, coefs))
        return {"<=": e <= rhs, ">=": e >= rhs, "<": e < rhs, ">": e > rhs, "==": e == rhs, "!=": e != rhs}[rel]

    for kind, args in constraints:
        if kind == "linear":
            model.Add(linear(args))
        elif kind == "reify":
            model.Add(linear(args[1])).OnlyEnforceIf(ys[args[0]])
            model.Add(negate(args[1], ys)).OnlyEnforceIf(ys[args[0]].Not())
        elif kind == "imply":
            model.Add(linear(args[1])).OnlyEnforceIf(ys[args[0]])
        elif kind == "alldiff":
            vs, offsets, _ = args
            model.AddAllDifferent([ys[v] + (offsets[i] if offsets else 0) for i, v in enumerate(vs)])
        elif kind == "element":
            model.AddElement(ys[args[0]], args[1], ys[args[2]])
        elif kind == "table":
            model.AddAllowedAssignments([ys[v] for v in args[0]], args[1])
        elif kind == "clause":
            model.AddBoolOr([ys[v] for v in args[0]] + [ys[v].Not() for v in args[1]])
        elif kind == "min":
            model.AddMinEquality(ys[args[0]], [ys[v] for v in args[1]])
        elif kind == "max":
            model.AddMaxEquality(ys[args[0]], [ys[v] for v in args[1]])
        elif kind == "abs":
            model.AddAbsEquality(ys[args[0]], ys[args[1]])
        elif kind == "times":
            model.AddMultiplicationEquality(ys[args[0]], [ys[args[1]], ys[args[2]]])
    if objective is not None:
        vs, coefs, constant, maximize = objective
        e = sum((c * ys[v] for v, c in zip(vs, coefs)), constant)
        (model.Maximize if maximize else model.Minimize)(e)
    solver = cp_model.CpSolver()
    solver.parameters.num_workers = 1
    status = solver.Solve(model)
    if status == cp_model.INFEASIBLE:
        return False, None
    if status == cp_model.OPTIMAL:
        return True, round(solver.ObjectiveValue()) if objective is not None else None
    return None


def negate(record, ys):
    vs, coefs, rhs, rel = record
    e = sum(c * ys[v] for v, c in zip(vs, coefs))
    return {"<=": e > rhs, ">=": e < rhs, "<": e >= rhs, ">": e <= rhs, "==": e != rhs, "!=": e == rhs}[rel]


def refusal(rng, m, xs):
    calls = [(lambda: m.add(xs[0] * xs[0] <= 1), TypeError), (lambda: m.all_different([xs[0], 3]), TypeError),
             (lambda: m.element(xs[0], [], xs[0]), ValueError), (lambda: m.int_var(2, 1), ValueError),
             (lambda: m.table([xs[0]], [(1, 2)]), ValueError), (lambda: m.add(xs[0] <= 2**62), ValueError),
             (lambda: csp.solve(m, max_nodes=-1), ValueError), (lambda: m.add(csp.Model().int_var(0, 1) <= 0), ValueError)]
    call, error = rng.choice(calls)
    try:
        call()
    except error:
        COUNTS["refusals"] += 1
    else:
        raise AssertionError(f"no {error.__name__} raised")


def run_case(rng, seed, case):
    domains, constraints, objective = draw(rng)

    def fail(message):
        print(f"fuzz/py_csp.py: DISAGREEMENT seed {seed} case {case}: {message}\n  domains {domains}\n"
              f"  constraints {constraints}\n  objective {objective}")
        sys.exit(1)

    n = len(domains)
    if any(len(set(vs)) < len(vs) for kind, args in constraints for vs in
           ([args[0]] if kind in ("alldiff", "table", "count") else [args[1]] if kind in ("min", "max") else [])):
        COUNTS["aliased"] += 1
    m, xs = build(domains, constraints, objective)
    solutions = [values for values in itertools.product(*domains)
                 if all(holds(values, kind, args) for kind, args in constraints)]

    def objective_of(values):
        vs, coefs, constant, _ = objective
        return constant + sum(c * values[v] for v, c in zip(vs, coefs))

    r = csp.solve(m, var_heuristic=rng.choice(["first_fail", "dom_wdeg", "input_order"]),
                  value_heuristic=rng.choice(["min", "max", "split", "random"]), restarts=rng.random() < 0.3,
                  seed=rng.randrange(1000))
    if solutions:
        if r.status not in ("satisfiable", "optimal"):
            fail(f"status {r.status}, brute force finds {len(solutions)} solutions")
        values = tuple(r[x] for x in xs)
        if values not in solutions:
            fail(f"{values} breaks a constraint")
        if objective is not None:
            best = (max if objective[3] else min)(objective_of(s) for s in solutions)
            if r.status != "optimal" or r.objective != best or objective_of(values) != best:
                fail(f"objective {r.objective} ({r.status}), the optimum is {best}")
            COUNTS["optimal"] += 1
        COUNTS["sat"] += 1
    else:
        if r.status != "unsatisfiable":
            fail(f"status {r.status}, brute force finds no solution")
        COUNTS["unsat"] += 1
    oracle = cp_sat_answer(domains, constraints, objective)
    if oracle is not None:
        COUNTS["cp_sat"] += 1
        feasible, best = oracle
        if feasible != bool(solutions) or (best is not None and best != r.objective):
            fail(f"CP-SAT answers {oracle}")
    if rng.random() < 0.4:
        COUNTS["enumerated"] += 1
        listed = sorted(tuple(s[x] for x in xs) for s in csp.solve_all(m))
        if listed != sorted(solutions):
            fail(f"solve_all lists {len(listed)} solutions, brute force {len(solutions)}")
    roots = csp.propagate(m)
    if roots is None:
        if solutions:
            fail("propagate() proves unsatisfiable a satisfiable model")
    else:
        for s in solutions:
            if any(s[i] not in roots[xs[i]] for i in range(n)):
                fail(f"propagate() removed a value of the solution {s}")
    if rng.random() < 0.1:
        refusal(rng, m, xs)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=10000)
    args = parser.parse_args()
    if cp_model is None:
        print("fuzz/py_csp.py: OR-Tools is not importable: brute force alone is the oracle")
    rng = random.Random(args.seed)
    for case in range(args.iterations):
        run_case(rng, args.seed, case)
    print(f"fuzz/py_csp.py: {args.iterations} cases agree (seed {args.seed}): "
          + ", ".join(f"{k} {v}" for k, v in COUNTS.items()))


if __name__ == "__main__":
    main()

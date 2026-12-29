"""Comparative fuzzing of logical::csp against OR-Tools CP-SAT, python-constraint and brute force.

Each case draws a small random model (2 to 8 variables, domains of at most 10 values, some with holes) mixing the
catalogue: linear <=, ==, != constraints, reified and half-reified linear constraints, all_different with offsets
(Régin's and value elimination), element, table, clauses, minimum, maximum, abs, times and count, with or without an
objective; then a mode:

- solve: satisfiability (and the optimal objective) must agree with CP-SAT; a solution is checked against every
  constraint by an independent evaluator here;
- all: the set of every solution must equal brute force's (python-constraint's on some cases, CP-SAT's enumeration
  when the space is too large to enumerate), each solution checked;
- root: the domains after root propagation must contain every solution's values (soundness); for a model of one
  all_different (domain consistency), element, table or abs constraint, they must equal exactly the values with a
  support (the domain-consistency claim), found by brute force;
- budget: a small node budget; UNKNOWN is accepted, any other answer checked as above.

CP-SAT runs in a forked child: a crash of the oracle itself (an internal CHECK abort, seen on a count whose counter is
also counted) is counted as `oracle_crash` and the case falls back to brute force, never reported as a disagreement.

A quarter of the constraints alias their variables (one variable in several positions: element's index as its
result, repeated table columns, all_different, linear terms, minimum/maximum, abs, times and count), some models
have a table of up to six columns over one to three variables, with or without an equality between two of them, and
some models have no variable at all or an objective without a term.

Search heuristics, value orders, seeds, restarts and large neighbourhood search are drawn at random. The driver
(fuzz/csp_driver.cpp, built beforehand) reads the models on standard input. A disagreement prints the seed, the case
number and a shrunk model (constraints removed while the disagreement persists), then the campaign exits non-zero.
Without OR-Tools it skips with a message and exits 0.

    python3 fuzz/csp.py --driver build/fuzz/fuzz/csp_driver --seed 1 --iterations 5000
"""
import argparse
import itertools
import multiprocessing
import random
import subprocess
import sys
from oracles import missing

try:
    from ortools.sat.python import cp_model
except ImportError as error:  # pragma: no cover - the oracle is optional
    missing(f"fuzz/csp.py: skipped, oracle unavailable ({error})")

try:
    import constraint as python_constraint
except ImportError:  # pragma: no cover - a second oracle, optional
    python_constraint = None

BATCH = 50
BRUTE_LIMIT = 60000
COUNTS = {"bounds": 0, "oracle_crash": 0, "oracle_bound": 0, "sat": 0, "unsat": 0, "optimal": 0, "unknown": 0, "all": 0, "root": 0, "dc": 0, "pyconstraint": 0}


# ----------------------------------------------------------------------------------------------------------------
# Models. A model is {"doms": [[values]], "cons": [constraint tuples], "obj": None | (sense, [(a, x)])}.
# ----------------------------------------------------------------------------------------------------------------

def random_domain(rng):
    lo = rng.randint(-4, 4)
    width = rng.randint(1, 10)
    values = list(range(lo, lo + width))
    if width > 2 and rng.random() < 0.3:
        values = sorted(rng.sample(values, rng.randint(1, width)))
    return values


def wide_large_model(rng):
    """One or two wide contiguous domains with large values and large coefficients."""
    width = rng.randint(16_777_217, 16_900_000)
    lo = rng.randint(-(10 ** 12), 10 ** 12 - width - 10)
    dom_x = range(lo, lo + width + 1)
    model = {"doms": [dom_x], "cons": [], "obj": None, "wide": True}
    target = lo + rng.randint(0, width)
    coef = rng.choice([513, 1024, 2047, 4096])
    model["cons"].append(("lin", "eq", coef * target, [(coef, 0)]))
    if rng.random() < 0.5:
        model["obj"] = (rng.choice(["minimize", "maximize"]), [(coef, 0)], rng.randint(-10 ** 9, 10 ** 9))
    return model


def wide_mixed_model(rng):
    """A random model where some variables have wide domains (beyond the bitset threshold), mixed with narrow ones,
    so that every constraint kind meets the wide representation and its holes."""
    model = random_model(rng, objective_chance=0.5)
    for i, d in enumerate(model["doms"]):
        if d != [0, 1] and rng.random() < 0.5:
            width = rng.randint(16_777_217, 17_500_000)  # beyond max_domain_width (2^24): the wide representation
            lo = rng.randint(-width, 0) if rng.random() < 0.7 else rng.randint(-(10 ** 12), 10 ** 12 - width)
            model["doms"][i] = range(lo, lo + width + 1)
    model["wide"] = True
    return model


def pick(rng, n, k):
    """k variables of n: distinct, or, one time in four, drawn with replacement (aliased: one variable in several
    positions of a constraint)."""
    if n == 0:
        return []
    if rng.random() < 0.25:
        return [rng.randrange(n) for _ in range(k)]
    return rng.sample(range(n), min(k, n))


def random_terms(rng, n, k):
    xs = pick(rng, n, k)
    if xs and rng.random() < 0.1:
        xs.append(rng.choice(xs))  # a repeated variable: like terms merge
    if rng.random() < 0.12:
        return [(rng.choice([-4096, -3072, -2048, -1024, 1024, 1536, 2048, 4096]), x) for x in xs]
    return [(rng.choice([-3, -2, -1, 1, 1, 2, 3]), x) for x in xs]


def random_constraint(rng, n, bools):
    kind = rng.choice(["lin", "lin", "reif", "alldiff", "element", "table", "clause", "min", "max", "abs", "times",
                       "count"])
    if kind == "lin":
        return ("lin", rng.choice(["le", "eq", "ne"]), rng.randint(-8, 8), random_terms(rng, n, rng.randint(1, 4)))
    if kind == "reif":
        if not bools:
            return None
        return ("reif", rng.choice(["eq", "imp"]), rng.choice(bools), rng.choice(["le", "eq", "ne"]),
                rng.randint(-5, 5), random_terms(rng, n, rng.randint(1, 3)))
    if kind == "alldiff":
        xs = pick(rng, n, rng.randint(2, min(n, 5)))
        offs = [rng.choice([0, 0, rng.randint(-3, 3)]) for _ in xs]
        return ("alldiff", rng.choice(["dom", "bnd", "val"]), list(zip(xs, offs)))
    if kind == "element":
        x, y = pick(rng, n, 2)
        return ("element", x, y, [rng.randint(-4, 6) for _ in range(rng.randint(1, 8))])
    if kind == "table":
        xs = pick(rng, n, rng.randint(1, min(n, 3)))
        tuples = [[rng.randint(-3, 6) for _ in xs] for _ in range(rng.randint(0, 12))]
        return ("table", xs, tuples)
    if kind == "clause":
        if not bools:
            return None
        lits = [(bools[i], rng.random() < 0.5) for i in pick(rng, len(bools), rng.randint(1, min(len(bools), 4)))]
        return ("clause", lits)
    if kind in ("min", "max"):
        xs = pick(rng, n, rng.randint(2, min(n, 4)))
        return (kind, xs[0], xs[1:])
    if kind == "abs":
        y, x = pick(rng, n, 2)
        return ("abs", y, x)
    if kind == "times":
        z, x, y = [rng.randrange(n) for _ in range(3)] if n < 3 or rng.random() < 0.25 else rng.sample(range(n), 3)
        return ("times", z, x, y)
    xs = pick(rng, n, rng.randint(1, min(n, 4)))
    cnt = rng.choice([x for x in range(n) if x not in xs] or [xs[0]]) if rng.random() < 0.75 else rng.choice(xs)
    return ("count", cnt, rng.randint(-1, 3), xs)


def wide_table(rng, doms, planted):
    """A table of up to six columns over few variables, so that one variable fills several columns, its tuples drawn
    from the variables' domains (most of them disagreeing on a repeated variable's columns), and one time in two an
    equality `x == y` between two of its variables: the table must hold on the variables, not on its columns alone.
    A planted assignment's tuple is added, so that the model stays satisfiable by it."""
    n = len(doms)
    # Mostly over the smallest domains, where a column fixes the variable that later columns repeat.
    pool = sorted(range(n), key=lambda i: len(doms[i]))[:max(1, n // 2)] if rng.random() < 0.7 else list(range(n))
    few = rng.sample(pool, rng.randint(1, min(len(pool), 3)))
    xs = [rng.choice(few) for _ in range(rng.randint(2, 6))]
    tuples = [[rng.choice(doms[x]) for x in xs] for _ in range(rng.randint(1, 10))]
    cons = []
    if len(few) >= 2 and rng.random() < 0.5:
        x, y = rng.sample(few, 2)
        if planted is None or planted[x] == planted[y]:
            cons.append(("lin", "eq", 0, [(1, x), (-1, y)]))
    if planted is not None:
        tuples.insert(rng.randint(0, len(tuples)), [planted[x] for x in xs])
    cons.append(("table", xs, tuples))
    return cons


def constant_model(rng):
    """No variable at all, or an objective without a term: only constants decide."""
    if rng.random() < 0.5:
        cons = [("lin", rng.choice(["le", "eq", "ne"]), rng.randint(-2, 2), []) for _ in range(rng.randint(0, 2))]
        obj = (rng.choice(["minimize", "maximize"]), [], rng.randint(-9, 9)) if rng.random() < 0.7 else None
        return {"doms": [], "cons": cons, "obj": obj}
    model = random_model(rng, objective_chance=0.0)
    x = rng.randrange(len(model["doms"]))
    model["obj"] = (rng.choice(["minimize", "maximize"]), rng.choice([[], [(1, x), (-1, x)]]), rng.randint(-9, 9))
    return model


def random_model(rng, objective_chance=0.3):
    n = rng.randint(2, 8)
    doms = []
    bools = []
    for i in range(n):
        if rng.random() < 0.25:
            doms.append([0, 1])
            bools.append(i)
        else:
            doms.append(random_domain(rng))
    # Most models are planted: each constraint is redrawn until a hidden assignment satisfies it, so that about half
    # the models are satisfiable and the rest are not trivially so.
    planted = [rng.choice(d) for d in doms] if rng.random() < 0.7 else None
    cons = []
    for _ in range(rng.choice([1, 2, 2, 3, 3, 4, 5])):
        c = random_constraint(rng, n, bools)
        for _ in range(30):
            if c is not None and (planted is None or holds(c, planted)):
                break
            c = random_constraint(rng, n, bools)
        if c is not None and (planted is None or holds(c, planted)):
            cons.append(c)
    if rng.random() < 0.2:
        cons.extend(wide_table(rng, doms, planted))
    obj = None
    if rng.random() < objective_chance:
        obj = (rng.choice(["minimize", "maximize"]), random_terms(rng, n, rng.randint(1, n)), rng.randint(-5, 5))
    return {"doms": doms, "cons": cons, "obj": obj}


def adversarial_model(rng):
    """Tight all_different (pigeonhole-like, permutations with holes), long linear chains, empty tables, empty
    element ranges, contradictory clauses."""
    pick = rng.randint(0, 3)
    if pick == 0:
        n = rng.randint(2, 7)
        k = n + rng.choice([-1, 0, 0, 1])
        doms = [sorted(rng.sample(range(k + 2), max(1, k))) for _ in range(n)]
        cons = [("alldiff", rng.choice(["dom", "bnd", "val"]), [(x, 0) for x in range(n)])]
        return {"doms": doms, "cons": cons, "obj": None}
    if pick == 1:
        n = rng.randint(2, 6)
        doms = [list(range(0, rng.randint(1, 9))) for _ in range(n)]
        cons = [("lin", "eq", rng.randint(0, 3 * n), [(rng.choice([1, 2, 3]), x) for x in range(n)])]
        cons.append(("lin", "ne", rng.randint(0, 5), [(1, x) for x in range(n)]))
        return {"doms": doms, "cons": cons, "obj": ("maximize", [(rng.randint(-2, 3), x) for x in range(n)], 0)}
    if pick == 2:
        doms = [[0, 1] for _ in range(rng.randint(2, 6))]
        n = len(doms)
        cons = []
        for _ in range(rng.randint(3, 10)):
            lits = [(b, rng.random() < 0.5) for b in rng.sample(range(n), rng.randint(1, min(3, n)))]
            cons.append(("clause", lits))
        return {"doms": doms, "cons": cons, "obj": None}
    doms = [random_domain(rng) for _ in range(rng.randint(2, 4))]
    cons = [("table", [0, 1], []), ("element", 0, 1, [rng.randint(20, 30)])]
    rng.shuffle(cons)
    return {"doms": doms, "cons": cons[: rng.randint(1, 2)], "obj": None}


# ----------------------------------------------------------------------------------------------------------------
# The independent evaluator.
# ----------------------------------------------------------------------------------------------------------------

def compare(lhs, rel, c):
    return lhs <= c if rel == "le" else lhs == c if rel == "eq" else lhs != c


def holds(c, a):
    kind = c[0]
    if kind == "lin":
        return compare(sum(k * a[x] for k, x in c[3]), c[1], c[2])
    if kind == "reif":
        _, mode, b, rel, rhs, terms = c
        value = compare(sum(k * a[x] for k, x in terms), rel, rhs)
        return (a[b] == 1) == value if mode == "eq" else (a[b] == 0 or value)
    if kind == "alldiff":
        vals = [a[x] + o for x, o in c[2]]
        return len(set(vals)) == len(vals)
    if kind == "element":
        _, x, y, values = c
        return 0 <= a[x] < len(values) and values[a[x]] == a[y]
    if kind == "table":
        return [a[x] for x in c[1]] in c[2]
    if kind == "clause":
        return any((a[b] == 1) == pos for b, pos in c[1])
    if kind == "min":
        return a[c[1]] == min(a[x] for x in c[2])
    if kind == "max":
        return a[c[1]] == max(a[x] for x in c[2])
    if kind == "abs":
        return a[c[1]] == abs(a[c[2]])
    if kind == "times":
        return a[c[1]] == a[c[2]] * a[c[3]]
    if kind == "count":
        return a[c[1]] == sum(1 for x in c[3] if a[x] == c[2])
    raise ValueError(kind)


def valid(model, a):
    return len(a) >= len(model["doms"]) and all(a[i] in d for i, d in enumerate(model["doms"])) \
        and all(holds(c, a) for c in model["cons"])


def objective(model, a):
    return sum(k * a[x] for k, x in model["obj"][1]) + model["obj"][2]


def space(model):
    size = 1
    for d in model["doms"]:
        size *= len(d)
    return size


def brute_solutions(model):
    return [list(a) for a in itertools.product(*model["doms"]) if all(holds(c, a) for c in model["cons"])]


# ----------------------------------------------------------------------------------------------------------------
# The oracles.
# ----------------------------------------------------------------------------------------------------------------

def cp_build(model):
    m = cp_model.CpModel()
    xs = [m.NewIntVar(d[0], d[-1], f"x{i}") if isinstance(d, range)
          else m.NewIntVarFromDomain(cp_model.Domain.FromValues(d), f"x{i}") for i, d in enumerate(model["doms"])]
    for c in model["cons"]:
        kind = c[0]
        if kind == "lin":
            expr = sum(k * xs[x] for k, x in c[3])
            m.Add(expr <= c[2] if c[1] == "le" else expr == c[2] if c[1] == "eq" else expr != c[2])
        elif kind == "reif":
            _, mode, b, rel, rhs, terms = c
            expr = sum(k * xs[x] for k, x in terms)
            pos = expr <= rhs if rel == "le" else expr == rhs if rel == "eq" else expr != rhs
            m.Add(pos).OnlyEnforceIf(xs[b])
            if mode == "eq":
                neg = expr >= rhs + 1 if rel == "le" else expr != rhs if rel == "eq" else expr == rhs
                m.Add(neg).OnlyEnforceIf(xs[b].Not())
        elif kind == "alldiff":
            m.AddAllDifferent([xs[x] + o for x, o in c[2]])
        elif kind == "element":
            m.AddElement(xs[c[1]], c[3], xs[c[2]])
        elif kind == "table":
            m.AddAllowedAssignments([xs[x] for x in c[1]], c[2])
        elif kind == "clause":
            m.AddBoolOr([xs[b] if pos else xs[b].Not() for b, pos in c[1]])
        elif kind == "min":
            m.AddMinEquality(xs[c[1]], [xs[x] for x in c[2]])
        elif kind == "max":
            m.AddMaxEquality(xs[c[1]], [xs[x] for x in c[2]])
        elif kind == "abs":
            m.AddAbsEquality(xs[c[1]], xs[c[2]])
        elif kind == "times":
            m.AddMultiplicationEquality(xs[c[1]], [xs[c[2]], xs[c[3]]])
        elif kind == "count":
            bs = []
            for x in c[3]:
                b = m.NewBoolVar("")
                m.Add(xs[x] == c[2]).OnlyEnforceIf(b)
                m.Add(xs[x] != c[2]).OnlyEnforceIf(b.Not())
                bs.append(b)
            m.Add(sum(bs) == xs[c[1]])
    return m, xs


def cp_solve(model, with_objective=True):
    """(status, objective) with status in sat / unsat / optimal."""
    m, xs = cp_build(model)
    if with_objective and model["obj"]:
        expr = sum(k * xs[x] for k, x in model["obj"][1]) + model["obj"][2]
        (m.Minimize if model["obj"][0] == "minimize" else m.Maximize)(expr)
    solver = cp_model.CpSolver()
    solver.parameters.num_workers = 1
    # CP-SAT 9.15's dual presolve reductions can certify a wrong optimum (google/or-tools#5552, fixed after 9.15;
    # seed 2718 hit it); keeping every feasible solution in presolve turns them off.
    solver.parameters.keep_all_feasible_solutions_in_presolve = True
    solver.parameters.max_time_in_seconds = 30
    st = solver.Solve(m)
    if st == cp_model.INFEASIBLE:
        return "unsat", None
    if st == cp_model.OPTIMAL and model["obj"] and with_objective:
        return "optimal", round(solver.ObjectiveValue())
    if st == cp_model.FEASIBLE and model["obj"] and with_objective:
        # Out of time before proving the optimum (it stalls on some `times` over wide domains, seed 1796913675):
        # its best solution only bounds the optimum.
        return "bound", round(solver.ObjectiveValue())
    if st in (cp_model.OPTIMAL, cp_model.FEASIBLE):
        return "sat", None
    raise RuntimeError(f"CP-SAT gave up: {solver.StatusName(st)}")


class _Collector(cp_model.CpSolverSolutionCallback):
    def __init__(self, xs):
        super().__init__()
        self.xs = xs
        self.solutions = []

    def on_solution_callback(self):
        self.solutions.append([self.Value(x) for x in self.xs])


def cp_all(model):
    m, xs = cp_build(model)
    solver = cp_model.CpSolver()
    solver.parameters.enumerate_all_solutions = True
    solver.parameters.num_workers = 1
    collector = _Collector(xs)
    solver.Solve(m, collector)
    return collector.solutions


def pyconstraint_all(model):
    p = python_constraint.Problem()
    for i, d in enumerate(model["doms"]):
        p.addVariable(i, d)
    for c in model["cons"]:
        p.addConstraint(lambda *vals, c=c: holds(c, list(vals)), list(range(len(model["doms"]))))
    return [[s[i] for i in range(len(model["doms"]))] for s in p.getSolutions()]


def _child(conn, fn, model):
    try:
        conn.send(("ok", fn(model)))
    except Exception as error:  # an oracle exception is reported, not raised in the child
        conn.send(("error", repr(error)))
    conn.close()


def guarded(fn, model):
    """fn(model) in a forked child, so that a crash of the native oracle (CP-SAT aborts on some internal CHECKs) is
    an oracle failure, not the campaign's. Returns the result, or None when the oracle crashed or raised."""
    context = multiprocessing.get_context("fork")
    parent, child = context.Pipe(duplex=False)
    process = context.Process(target=_child, args=(child, fn, model))
    process.start()
    child.close()
    try:
        outcome = parent.recv()
    except EOFError:
        outcome = ("crash", None)
    process.join()
    if outcome[0] != "ok":
        COUNTS["oracle_crash"] += 1
        return None
    return outcome[1]


def brute_solve(model):
    """cp_solve's answer by brute force, for a model whose space is small."""
    sols = brute_solutions(model)
    if not sols:
        return "unsat", None
    if model["obj"]:
        values = [objective(model, s) for s in sols]
        return "optimal", min(values) if model["obj"][0] == "minimize" else max(values)
    return "sat", None


def oracle_solve(model):
    if not model["doms"]:
        return brute_solve(model)  # nothing for CP-SAT to decide: the constants alone
    result = guarded(cp_solve, model)
    if result is None and space(model) <= BRUTE_LIMIT:
        result = brute_solve(model)
    return result


def oracle_all(model):
    result = guarded(cp_all, model)
    if result is None and space(model) <= BRUTE_LIMIT:
        result = brute_solutions(model)
    return result


# ----------------------------------------------------------------------------------------------------------------
# The driver.
# ----------------------------------------------------------------------------------------------------------------

def encode(model, mode, search, slice_nodes=0):
    lines = []
    for d in model["doms"]:
        if d and (isinstance(d, range) or len(d) == d[-1] - d[0] + 1
                  and all(d[i] + 1 == d[i + 1] for i in range(len(d) - 1))):
            lines.append(f"v {d[0]} {d[-1]}")
        else:
            lines.append("V " + " ".join(map(str, [len(d)] + d)))
    for c in model["cons"]:
        kind = c[0]
        terms = lambda ts: " ".join(map(str, [len(ts)] + [v for t in ts for v in t]))
        if kind == "lin":
            lines.append(f"lin {c[1]} {c[2]} {terms(c[3])}")
        elif kind == "reif":
            lines.append(f"reif {c[1]} {c[2]} {c[3]} {c[4]} {terms(c[5])}")
        elif kind == "alldiff":
            lines.append(f"alldiff {c[1]} {terms(c[2])}")
        elif kind == "element":
            lines.append(f"element {c[1]} {c[2]} " + " ".join(map(str, [len(c[3])] + c[3])))
        elif kind == "table":
            lines.append(f"table {len(c[1])} {len(c[2])} " + " ".join(map(str, c[1] + [v for t in c[2] for v in t])))
        elif kind == "clause":
            lines.append("clause " + " ".join(map(str, [len(c[1])] + [(b + 1) if pos else -(b + 1) for b, pos in c[1]])))
        elif kind in ("min", "max"):
            lines.append(f"{kind} {c[1]} " + " ".join(map(str, [len(c[2])] + c[2])))
        elif kind == "abs":
            lines.append(f"abs {c[1]} {c[2]}")
        elif kind == "times":
            lines.append(f"times {c[1]} {c[2]} {c[3]}")
        elif kind == "count":
            lines.append(f"count {c[1]} {c[2]} " + " ".join(map(str, [len(c[3])] + c[3])))
    if model["obj"]:
        sense, ts, constant = model["obj"]
        lines.append(f"{sense} " + " ".join(map(str, [len(ts)] + [v for t in ts for v in t] + [constant])))
    lines.append("search " + search)
    lines.append("mode " + mode)
    if slice_nodes:
        lines.append(f"slice {slice_nodes}")
    lines.append("e")
    return "\n".join(lines) + "\n"


def run_driver(driver, problems):
    text = "".join(encode(m, mode, search, slice_nodes) for m, mode, search, slice_nodes in problems)
    out = subprocess.run([driver], input=text, capture_output=True, text=True, check=True).stdout
    answers, current = [], []
    for line in out.splitlines():
        if line == "e":
            answers.append(current)
            current = []
        else:
            current.append(line)
    if len(answers) != len(problems):
        raise RuntimeError(f"driver answered {len(answers)} of {len(problems)} problems")
    return answers


def ints(line):
    return [int(t) for t in line.split()[1:]]


# ----------------------------------------------------------------------------------------------------------------
# Checking one answer.
# ----------------------------------------------------------------------------------------------------------------

def check_bounds_claim(model, doms):
    """For a one-constraint model of all_different by Hall intervals over distinct variables: each variable's root
    bounds have a support with the others anywhere in their root intervals (bounds consistency). None if it holds
    or does not apply."""
    if len(model["cons"]) != 1 or model["cons"][0][0] != "alldiff" or model["cons"][0][1] != "bnd":
        return None
    pairs = model["cons"][0][2]
    if len({x for x, _ in pairs}) != len(pairs) or not all(doms[x] for x, _ in pairs):
        return None
    intervals = {x: range(min(doms[x]), max(doms[x]) + 1) for x, _ in pairs}
    size = 1
    for r in intervals.values():
        size *= len(r)
    if size > BRUTE_LIMIT:
        return None
    COUNTS["bounds"] += 1
    for x, offset in pairs:
        for bound in (min(doms[x]), max(doms[x])):
            others = [(y, o) for y, o in pairs if y != x]
            if not any(len({bound + offset} | {v + o for (y, o), v in zip(others, vals)}) == len(pairs)
                       for vals in itertools.product(*(intervals[y] for y, _ in others))):
                return f"not bounds consistent: x{x} = {bound} has no support within the intervals {intervals}"
    return None


def single_dc_claim(model):
    """For a one-constraint model whose propagator claims domain consistency: the supported values per variable."""
    if len(model["cons"]) != 1:
        return None
    c = model["cons"][0]
    if c[0] not in ("element", "table", "abs") and not (c[0] == "alldiff" and c[1] == "dom"):
        return None
    scope = {"element": lambda: [c[1], c[2]], "table": lambda: c[1], "abs": lambda: [c[1], c[2]],
             "alldiff": lambda: [x for x, _ in c[2]]}[c[0]]()
    if len(set(scope)) != len(scope):
        return None  # the claim is for distinct variables; aliased, the propagators filter a sound relaxation
    if space(model) > BRUTE_LIMIT:
        return None
    sols = brute_solutions(model)
    return [sorted({s[i] for s in sols}) for i in range(len(model["doms"]))], sols


def check(model, mode, answer, rng_case):
    """None if the answer is right, else a message."""
    if any(line.startswith("x ") for line in answer):
        return "driver refused the model: " + answer[0]
    if mode.startswith("root"):
        COUNTS["root"] += 1
        small = space(model) <= BRUTE_LIMIT
        sols = brute_solutions(model) if small else oracle_all(model)
        if sols is None:
            return None  # the oracle crashed on a model too large to enumerate: counted, not judged
        if answer == ["s UNSAT"]:
            return None if not sols else f"root propagation refuted a satisfiable model ({sols[0]})"
        doms = [ints(line) for line in answer if line.startswith("d")]
        if len(doms) < len(model["doms"]):
            return "wrong number of domains"
        doms = doms[: len(model["doms"])]  # count's auxiliary Booleans follow the model's variables
        for i, d in enumerate(doms):
            if not set(d) <= set(model["doms"][i]):
                return f"domain {i} grew: {d}"
        for s in sols:
            for i, v in enumerate(s):
                if v not in doms[i]:
                    return f"root propagation removed {v} from x{i}, used by solution {s}"
        bounds_message = check_bounds_claim(model, doms)
        if bounds_message is not None:
            return bounds_message
        claim = single_dc_claim(model)
        if claim is not None:
            COUNTS["dc"] += 1
            supported, sols = claim
            if sols and doms != supported:
                return f"not domain consistent: {doms} vs supported {supported}"
        return None
    if mode.startswith("all"):
        COUNTS["all"] += 1
        head = answer[0].split()
        exhausted = head[2] == "1"
        got = [ints(line)[: len(model["doms"])] for line in answer[1:]]  # without count's auxiliaries
        for s in got:
            if not valid(model, s):
                return f"enumerated a non-solution {s}"
        if len({tuple(s) for s in got}) != len(got):
            return "a solution was enumerated twice"
        if not exhausted:
            return None
        if space(model) <= BRUTE_LIMIT:
            expected = brute_solutions(model)
            if python_constraint is not None and model["doms"] and rng_case.random() < 0.2:
                COUNTS["pyconstraint"] += 1
                other = pyconstraint_all(model)
                if sorted(other) != sorted(expected):
                    return "python-constraint and brute force disagree (oracle problem)"
        else:
            expected = oracle_all(model)
            if expected is None:
                return None
        if sorted(got) != sorted(expected):
            return f"{len(got)} solutions, expected {len(expected)}"
        return None
    status = answer[0][2:]
    values = next((ints(line) for line in answer if line == "v" or line.startswith("v ")), None)
    obj = next((int(line[2:]) for line in answer if line.startswith("o ")), None)
    if status == "UNKNOWN":
        COUNTS["unknown"] += 1
        return None if "budget" in mode else "UNKNOWN without a budget"
    if values is not None:
        if not valid(model, values):
            return f"not a solution: {values}"
        if model["obj"] and obj != objective(model, values):
            return f"objective {obj} is not the solution's {objective(model, values)}"
    answer_of_oracle = oracle_solve(model)
    if answer_of_oracle is None:
        return None
    oracle, best = answer_of_oracle
    if status == "UNSAT":
        COUNTS["unsat"] += 1
        return None if oracle == "unsat" else "UNSAT, CP-SAT finds a solution"
    if oracle == "unsat":
        return f"{status}, CP-SAT proves UNSAT"
    if status == "OPTIMAL":
        COUNTS["optimal"] += 1
        if not model["obj"]:
            return "OPTIMAL without an objective"
        if oracle == "bound":
            COUNTS["oracle_bound"] += 1
            better = obj <= best if model["obj"][0] == "minimize" else obj >= best
            return None if better else f"optimum {obj} is worse than CP-SAT's solution {best}"
        return None if obj == best else f"objective {obj}, CP-SAT's optimum {best}"
    COUNTS["sat"] += 1
    if model["obj"] and "budget" not in mode:
        return "SAT (not OPTIMAL) for an optimisation without a budget"
    return None


def random_search(rng):
    s = f"{rng.choice(['input_order', 'first_fail', 'dom_wdeg'])} " \
        f"{rng.choice(['min', 'max', 'split', 'random', 'median', 'reverse_split'])} {rng.randint(0, 1000)} {rng.choice([0, 0, 1, 2])}"
    return s


def shrink(driver, model, mode, search, slice_nodes, rng):
    def fails(m):
        return check(m, mode, run_driver(driver, [(m, mode, search, slice_nodes)])[0], rng) is not None
    current = model
    changed = True
    while changed:
        changed = False
        for i in range(len(current["cons"])):
            trial = dict(current, cons=current["cons"][:i] + current["cons"][i + 1:])
            if fails(trial):
                current, changed = trial, True
                break
        if not changed and current["obj"]:
            trial = dict(current, obj=None)
            if fails(trial):
                current, changed = trial, True
    return current


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=1000)
    parser.add_argument("--driver", required=True)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    done = 0
    while done < args.iterations:
        batch = []
        for _ in range(min(BATCH, args.iterations - done)):
            r = rng.random()
            model = wide_large_model(rng) if r < 0.02 else wide_mixed_model(rng) if r < 0.06 else adversarial_model(rng) if r < 0.19 else constant_model(rng) if r < 0.24 else random_model(rng)
            r = rng.random()
            if model.get("wide"):
                mode = "solve"
            elif r < 0.45:
                mode = "solve"
            elif r < 0.65:
                mode = f"all {rng.choice([1000000, 1000000, rng.randint(1, 5)])}"
            elif r < 0.85:
                mode = "root"
            else:
                mode = "solve"
            search = random_search(rng)
            if model.get("wide"):
                # Value-by-value search over a wide domain can take as many nodes as it has values: a node budget
                # keeps the case short, and whatever it answers is still checked.
                search += " 20000"
                mode_tag = "solve budget"
            elif r >= 0.85:
                search += f" {rng.randint(0, 20)}"
                mode_tag = "solve budget"
            else:
                mode_tag = mode
            if mode_tag.startswith("root") and len(model["doms"]) > 1 and rng.random() < 0.5:
                # A single domain-consistent constraint, to test the claim.
                n = len(model["doms"])
                c = None
                while c is None or c[0] not in ("element", "table", "abs", "alldiff"):
                    c = random_constraint(rng, n, [])
                if c[0] == "alldiff":
                    c = ("alldiff", rng.choice(["dom", "bnd"]), c[2])
                model = dict(model, cons=[c], obj=None)
            # A quarter of the searches run in slices of a few decisions (csp::searcher): same answers expected.
            slice_nodes = rng.randint(1, 5) if rng.random() < 0.25 else 0
            batch.append((model, mode, search, mode_tag, slice_nodes))
        answers = run_driver(args.driver, [(m, mode, s, sl) for m, mode, s, _, sl in batch])
        for k, ((model, mode, search, tag, slice_nodes), answer) in enumerate(zip(batch, answers)):
            message = check(model, tag, answer, rng)
            if message is not None:
                print(f"fuzz/csp.py: DISAGREEMENT, seed {args.seed}, case {done + k}: {message}")
                print(f"  search {search}, mode {mode}, slice {slice_nodes}")
                small = shrink(args.driver, model, mode, search, slice_nodes, rng) if "budget" not in tag else model
                print("  shrunk model:")
                print("    " + encode(small, mode, search, slice_nodes).replace("\n", "\n    "))
                sys.exit(1)
        done += len(batch)
    print(f"fuzz/csp.py: seed {args.seed}, {done} cases agree ({COUNTS})")


if __name__ == "__main__":
    main()

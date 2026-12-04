"""Comparative fuzzing of logical.logic through its Python API against Python references.

Each case is one of:

- unification: two random terms (atoms, integers, variables shared between them, compounds, lists) against a
  Robinson unifier with occurs check written here; a unifier found must make both sides identical, and be as general
  as the reference's (the two images are variants);
- Prolog: a random list against append/3 (every split, in order), nrev/2 and length/2, and a random integer
  expression against Python's arithmetic (`//` and `rem` truncating, `mod` taking the divisor's sign, overflow an
  error), answers converted back to Python values;
- Datalog: a random graph with reachability, its complement through stratified negation and a comparison, against a
  naive fixpoint;
- propositional: a random formula's truth table against Python's evaluation; its NNF and simplification equivalent;
  its CNF by distribution satisfied exactly where it is; its Tseitin CNF solved by logical.sat under each assignment
  of its variables agreeing with the table.

A disagreement prints the seed, the case and the instance, and the campaign exits non-zero.

    python3 fuzz/py_logic.py --seed 1 --iterations 10000
"""
import argparse
import random
import sys

from logical import logic, sat
from logical.logic import Atom, Formula, Term, Var

COUNTS = {"unify": 0, "unifiable": 0, "prolog": 0, "arithmetic": 0, "datalog": 0, "formula": 0, "refusals": 0}

ATOMS = ["a", "b", "c", "nil", "'Q x'"]
VARS = ["X", "Y", "Z", "W"]


# -- terms as Python data: ("v", name) | ("a", name) | ("i", n) | ("c", f, [args]) -------------------------------------

def random_term(rng, depth):
    r = rng.random()
    if depth == 0 or r < 0.3:
        k = rng.random()
        if k < 0.45:
            return ("v", rng.choice(VARS))
        if k < 0.8:
            return ("a", rng.choice(ATOMS))
        return ("i", rng.randint(-3, 3))
    if r < 0.45:
        items = [random_term(rng, depth - 1) for _ in range(rng.randint(0, 3))]
        tail = ("a", "[]") if rng.random() < 0.7 else ("v", rng.choice(VARS))
        out = tail
        for item in reversed(items):
            out = ("c", ".", [item, out])
        return out
    return ("c", rng.choice(["f", "g"]), [random_term(rng, depth - 1) for _ in range(rng.randint(1, 3))])


def text(t):
    if t[0] == "v":
        return t[1]
    if t[0] == "a":
        return t[1]
    if t[0] == "i":
        return str(t[1])
    if t[1] == ".":
        return f"[{text(t[2][0])}|{text(t[2][1])}]"
    return f"{t[1]}({', '.join(text(a) for a in t[2])})"


def walk(t, s):
    while t[0] == "v" and t[1] in s:
        t = s[t[1]]
    return t


def occurs(name, t, s):
    t = walk(t, s)
    if t[0] == "v":
        return t[1] == name
    return t[0] == "c" and any(occurs(name, a, s) for a in t[2])


def reference_unify(a, b):
    s, stack = {}, [(a, b)]
    while stack:
        x, y = stack.pop()
        x, y = walk(x, s), walk(y, s)
        if x == y:
            continue
        if x[0] == "v":
            if occurs(x[1], y, s):
                return None
            s[x[1]] = y
        elif y[0] == "v":
            if occurs(y[1], x, s):
                return None
            s[y[1]] = x
        elif x[0] == "c" and y[0] == "c" and x[1] == y[1] and len(x[2]) == len(y[2]):
            stack.extend(zip(x[2], y[2]))
        else:
            return None
    return s


def resolve(t, s):
    t = walk(t, s)
    if t[0] == "c":
        return ("c", t[1], [resolve(a, s) for a in t[2]])
    return t


def from_python(value):
    """A logical.logic answer value as term data (variables by name)."""
    if isinstance(value, bool):
        raise TypeError
    if isinstance(value, int):
        return ("i", value)
    if isinstance(value, Var):
        return ("v", value.name)
    if isinstance(value, str):
        return ("a", "[]" if value == "[]" else (f"'{value}'" if " " in value else value))
    if isinstance(value, list):
        out = ("a", "[]")
        for item in reversed(value):
            out = ("c", ".", [from_python(item), out])
        return out
    return ("c", value.functor, [from_python(a) for a in value.args])


def substitute(t, s):
    if t[0] == "v" and t[1] in s:
        return s[t[1]]
    if t[0] == "c":
        return ("c", t[1], [substitute(a, s) for a in t[2]])
    return t


def variant(a, b, ab=None, ba=None):
    ab, ba = {} if ab is None else ab, {} if ba is None else ba
    stack = [(a, b)]
    while stack:
        x, y = stack.pop()
        if x[0] == "v" and y[0] == "v":
            if ab.setdefault(x[1], y[1]) != y[1] or ba.setdefault(y[1], x[1]) != x[1]:
                return False
        elif x[0] != y[0]:
            return False
        elif x[0] == "c":
            if x[1] != y[1] or len(x[2]) != len(y[2]):
                return False
            stack.extend(zip(x[2], y[2]))
        elif x != y:
            return False
    return True


def unification_case(rng, fail):
    a, b = random_term(rng, 3), random_term(rng, 3)
    expected = reference_unify(a, b)
    got = logic.unify(text(a), text(b))
    COUNTS["unify"] += 1
    if (got is None) != (expected is None):
        fail(f"unify({text(a)}, {text(b)}): {got} against the reference's {expected}")
    if got is None:
        return
    COUNTS["unifiable"] += 1
    ours = {name: from_python(value) for name, value in got.items()}
    left, right = substitute(a, ours), substitute(b, ours)
    if left != right:
        fail(f"unify({text(a)}, {text(b)}) = {got}: the two sides differ, {left} and {right}")
    reference = resolve(a, expected)
    if not variant(left, reference):
        fail(f"unify({text(a)}, {text(b)}) = {got} is not as general as the reference's {reference}")


# -- Prolog ------------------------------------------------------------------------------------------------------------

LISTS = logic.Program("""
app([], L, L).
app([H|T], L, [H|R]) :- app(T, L, R).
nrev([], []).
nrev([H|T], R) :- nrev(T, RT), app(RT, [H], R).
len([], 0).
len([_|T], N) :- len(T, M), N is M + 1.
""")


def prolog_div(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b > 0) else -q


ERROR = object()  # an evaluation error: a division by zero, or a value past 64 bits on the way


def checked(value):
    return value if value is not ERROR and -(2 ** 63) <= value < 2 ** 63 else ERROR


def random_expression(rng, depth):
    """A random integer expression and its value under Prolog's integer arithmetic (ERROR for an error)."""
    if depth == 0 or rng.random() < 0.3:
        n = rng.choice([rng.randint(-20, 20), rng.randint(-(10 ** 12), 10 ** 12)])
        return f"({n})", n
    op = rng.choice(["+", "-", "*", "//", "mod", "rem", "min", "max", "abs"])
    if op == "abs":
        t, v = random_expression(rng, depth - 1)
        return f"abs({t})", checked(ERROR if v is ERROR else abs(v))
    (ta, va), (tb, vb) = random_expression(rng, depth - 1), random_expression(rng, depth - 1)
    if op in ("min", "max"):
        text_ = f"{op}({ta}, {tb})"
    else:
        text_ = f"({ta} {op} {tb})"
    if va is ERROR or vb is ERROR or (op in ("//", "mod", "rem") and vb == 0):
        return text_, ERROR
    value = {"+": lambda: va + vb, "-": lambda: va - vb, "*": lambda: va * vb, "//": lambda: prolog_div(va, vb),
             "mod": lambda: va - vb * (va // vb), "rem": lambda: va - vb * prolog_div(va, vb),
             "min": lambda: min(va, vb), "max": lambda: max(va, vb)}[op]()
    return text_, checked(value)


def prolog_case(rng, fail):
    COUNTS["prolog"] += 1
    items = [rng.choice([rng.randint(-5, 5), Atom(rng.choice("abc")), [1, Atom("x")]]) for _ in range(rng.randint(0, 6))]
    written = logic.to_prolog(items)
    splits = [(a["X"], a["Y"]) for a in LISTS.query(f"app(X, Y, {written})")]
    if splits != [(items[:i], items[i:]) for i in range(len(items) + 1)]:
        fail(f"app(X, Y, {written}) gives {splits}")
    [answer] = LISTS.query(f"nrev({written}, R), len({written}, N)")
    if answer["R"] != items[::-1] or answer["N"] != len(items):
        fail(f"nrev/len of {written}: {answer}")
    expression, value = random_expression(rng, 3)
    COUNTS["arithmetic"] += 1
    result = LISTS.solve_all(f"V is {expression}")
    if value is ERROR:
        if result.status != "error":
            fail(f"V is {expression}: {result.status} {result.answers}, expected an error")
    elif result.status != "exhausted" or result.answers != [{"V": value}]:
        fail(f"V is {expression}: {result.answers} ({result.status} {result.message}), Python says {value}")


# -- Datalog -----------------------------------------------------------------------------------------------------------

def datalog_case(rng, fail):
    COUNTS["datalog"] += 1
    n = rng.randint(1, 8)
    edges = {(rng.randrange(n), rng.randrange(n)) for _ in range(rng.randint(0, 2 * n))}
    source = "".join(f"node({v}). " for v in range(n)) + "".join(f"edge({a}, {b}). " for a, b in sorted(edges))
    source += """
        reach(X, Y) :- edge(X, Y).
        reach(X, Y) :- edge(X, Z), reach(Z, Y).
        apart(X, Y) :- node(X), node(Y), \\+ reach(X, Y), X < Y.
    """
    reach = set(edges)
    while True:
        extra = {(a, d) for a, b in reach for c, d in edges if b == c} - reach
        if not extra:
            break
        reach |= extra
    d = logic.Datalog(source)
    if set(d.facts("reach", 2)) != reach:
        fail(f"reach: {sorted(d.facts('reach', 2))} against {sorted(reach)}")
    apart = sorted((x, y) for x in range(n) for y in range(n) if (x, y) not in reach and x < y)
    if d.query("apart(X, Y)") != apart:
        fail(f"apart: {d.query('apart(X, Y)')} against {apart}")
    start = rng.randrange(n)
    if d.query(f"reach({start}, Y)") != sorted((b,) for a, b in reach if a == start):
        fail("reach from one vertex")


# -- propositional -----------------------------------------------------------------------------------------------------

def random_formula(rng, names, depth):
    if depth == 0 or rng.random() < 0.25:
        return rng.choice(["true", "false"]) if rng.random() < 0.05 else rng.choice(names)
    if rng.random() < 0.2:
        return f"!({random_formula(rng, names, depth - 1)})"
    op = rng.choice(["&", "|", "->", "<->", "^"])
    return f"({random_formula(rng, names, depth - 1)} {op} {random_formula(rng, names, depth - 1)})"


class B:
    def __init__(self, v):
        self.v = bool(v)

    def __invert__(self):
        return B(not self.v)

    def __and__(self, o):
        return B(self.v and o.v)

    def __or__(self, o):
        return B(self.v or o.v)

    def __xor__(self, o):
        return B(self.v != o.v)

    def __le__(self, o):
        return B(not self.v or o.v)

    def __eq__(self, o):
        return B(self.v == o.v)


def python_value(text_, env):
    expr = text_.replace("<->", "==").replace("->", "<=").replace("!", "~").replace("true", "T").replace("false", "F")
    return eval(expr, {}, dict(env, T=B(True), F=B(False))).v  # noqa: S307 - the campaign's own formulas


def formula_case(rng, fail):
    COUNTS["formula"] += 1
    names = [f"p{i}" for i in range(rng.randint(1, 7))]
    source = random_formula(rng, names, rng.randint(1, 5))
    f = Formula.parse(source)
    variables = f.variables
    table = f.truth_table()
    for k, value in enumerate(table):
        env = {name: B(k >> i & 1) for i, name in enumerate(variables)}
        if python_value(source, env) != value:
            fail(f"{source}: the truth table says {value} under {k}")
    for name, g in (("NNF", f.nnf()), ("simplification", f.simplify())):
        if not g.equivalent(f) or (g.variables == variables and g.truth_table() != table):
            fail(f"{source}: its {name} {g} differs")
    if f.model_count() != sum(table) or f.satisfiable() != any(table) or f.tautology() != all(table):
        fail(f"{source}: counts")
    cnf = f.to_cnf()
    for k, value in enumerate(table):
        true = {i + 1 for i in range(len(variables)) if k >> i & 1}
        if all(any((lit > 0) == (abs(lit) in true) for lit in c) for c in cnf.clauses) != value:
            fail(f"{source}: the CNF {cnf.clauses} differs under {k}")
    with sat.Solver(bootstrap_with=Formula.parse(source).tseitin()) as s:
        for k, value in enumerate(table):
            assumptions = [i + 1 if k >> i & 1 else -(i + 1) for i in range(len(variables))]
            if s.solve(assumptions=assumptions) != value:
                fail(f"{source}: Tseitin's CNF solved by logical.sat differs under {k}")


def refusal_case(rng, fail):
    calls = [(lambda: logic.Program("p(."), logic.ParseError), (lambda: logic.unify("f(", "a"), logic.ParseError),
             (lambda: Formula.parse("a &"), logic.ParseError), (lambda: logic.Datalog("p(f(x)).").query("p(X)"), ValueError),
             (lambda: LISTS.query("true", limit=-1), ValueError), (lambda: logic.unify(1.5, "a"), TypeError)]
    call, error = rng.choice(calls)
    try:
        call()
    except error:
        COUNTS["refusals"] += 1
    else:
        fail(f"no {error.__name__} raised")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=10000)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    cases = [unification_case, unification_case, prolog_case, datalog_case, formula_case, refusal_case]
    for case in range(args.iterations):
        kind = rng.choice(cases)

        def fail(message, case=case):
            print(f"fuzz/py_logic.py: DISAGREEMENT seed {args.seed} case {case}: {message}")
            sys.exit(1)

        kind(rng, fail)
    print(f"fuzz/py_logic.py: {args.iterations} cases agree (seed {args.seed}): "
          + ", ".join(f"{k} {v}" for k, v in COUNTS.items()))


if __name__ == "__main__":
    main()

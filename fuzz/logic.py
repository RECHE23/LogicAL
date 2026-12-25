"""Comparative fuzzing of LogicAL's logic layer: unification against a reference unifier, Datalog against a naive
stratified fixpoint, propositional transformations against truth tables and PySAT, and SLD resolution against
SWI-Prolog when `swipl` is on the path.

Each case is one line of fuzz/logic_driver.cpp's format (see the comment at the top of that file):

- unify / match / variant on random terms over a few functors, atoms, integers and variables, some built as
  instances of each other (so that they unify or match), compared with a Python Robinson unifier with the occurs
  check; a unifier's image is compared in canonical form, variables numbered by first occurrence.
- datalog on random programs over a small domain (layered so that negation and aggregates are stratified, with
  recursion, comparisons, arithmetic `is` with expressions, and aggregates with grouping), queries of one to three
  literals; compared with a naive bottom-up fixpoint per stratum (64-bit-checked truncating arithmetic, floored
  mod, set-based aggregates with empty max/min failing). Adversarial cases add a negative or aggregate cycle (must
  be refused as not stratifiable) or an unsafe rule (must be refused).
- prop on random formulas of up to 9 variables with every connective and constants: the negation normal form must
  be one (negations on variables only, no implication, equivalence or exclusive or) and equivalent, the simplified
  formula equivalent and constant-free unless it is a constant, the distributed CNF equivalent, and Tseitin's CNF
  must have exactly the formula's models once projected (checked by enumeration while small, otherwise its
  satisfiability by PySAT, with the model checked against the formula).
- sld (with swipl only) on random pure programs: Datalog-like facts and rules, list programs (append, reverse,
  member, select, length with arithmetic, permutations), cut, negation, if-then-else, disjunction, arithmetic and its
  errors; answers compared in order and multiplicity, statuses compared (a run that hits a limit on either side is
  compared on the common prefix of its answers). SWI-Prolog runs with the occurs check, as the driver does.

The campaign is a pure function of --seed. A disagreement prints the seed, the case number and the case shrunk to a
minimal one, then exits with status 1:

    python3 fuzz/logic.py --driver build/fuzz/logic_driver --seed S --iterations N
"""
import argparse
import itertools
import os
import random
import shutil
import subprocess
import sys
from oracles import missing, required
import tempfile

try:
    from pysat.solvers import Solver
except ImportError:  # the oracle is absent: skip, never report a false green
    missing("fuzz/logic.py: python-sat is not importable; skipping the logic campaign")

SEP = " @@ "


# ---------------------------------------------------------------------------------------------------------------------
# The driver
# ---------------------------------------------------------------------------------------------------------------------

class Driver:
    def __init__(self, path):
        self.path = path
        self.proc = None
        self.start()

    def start(self):
        self.proc = subprocess.Popen([self.path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def ask(self, line):
        assert "\n" not in line
        try:
            self.proc.stdin.write(line + "\n")
            self.proc.stdin.flush()
            out = self.proc.stdout.readline()
        except BrokenPipeError:
            out = ""
        if out == "":
            code = self.proc.wait()
            self.start()
            return f"<driver died: {code}>"
        return out.rstrip("\n")


# ---------------------------------------------------------------------------------------------------------------------
# Terms: ('v', name) | ('a', name) | ('i', value) | ('c', functor, (args…))
# ---------------------------------------------------------------------------------------------------------------------

def plain_atom(name):
    if name in ("[]", "!", ";", "{}"):
        return True
    if name and name[0].islower():
        return all(c.isalnum() or c == "_" for c in name) and name.isascii()
    return bool(name) and all(c in "+-*/\\^<>=~:.?@#&$" for c in name)


def fmt_atom(name):
    if plain_atom(name):
        return name
    out = "'"
    for c in name:
        out += {"'": "\\'", "\\": "\\\\", "\n": "\\n", "\t": "\\t"}.get(c, c)
    return out + "'"


def is_cons(t):
    return t[0] == "c" and t[1] == "." and len(t[2]) == 2


def render(t):
    """Prolog text the driver reads back as `t`."""
    kind = t[0]
    if kind == "v":
        return t[1]
    if kind == "i":
        return str(t[1]) if t[1] >= 0 else f"({t[1]})"
    if kind == "a":
        return fmt_atom(t[1])
    if is_cons(t):
        items = []
        while is_cons(t):
            items.append(render(t[2][0]))
            t = t[2][1]
        tail = "" if t == ("a", "[]") else "|" + render(t)
        return "[" + ",".join(items) + tail + "]"
    return fmt_atom(t[1]) + "(" + ",".join(render(a) for a in t[2]) + ")"


def canonical(t, naming=None):
    """The driver's canonical form: variables numbered _0, _1, … by first occurrence."""
    naming = {} if naming is None else naming
    kind = t[0]
    if kind == "v":
        if t[1] not in naming:
            naming[t[1]] = len(naming)
        return f"_{naming[t[1]]}"
    if kind == "i":
        return str(t[1])
    if kind == "a":
        return fmt_atom(t[1])
    if is_cons(t):
        out = "[" + canonical(t[2][0], naming)
        t = t[2][1]
        while is_cons(t):
            out += "," + canonical(t[2][0], naming)
            t = t[2][1]
        return out + ("]" if t == ("a", "[]") else "|" + canonical(t, naming) + "]")
    return fmt_atom(t[1]) + "(" + ",".join(canonical(a, naming) for a in t[2]) + ")"


def plist(items, tail=("a", "[]")):
    for x in reversed(items):
        tail = ("c", ".", (x, tail))
    return tail


def walk(t, s):
    while t[0] == "v" and t[1] in s:
        t = s[t[1]]
    return t


def occurs(v, t, s):
    t = walk(t, s)
    if t[0] == "v":
        return t[1] == v
    if t[0] == "c":
        return any(occurs(v, a, s) for a in t[2])
    return False


def py_unify(a, b):
    """Robinson's algorithm with the occurs check: a triangular substitution, or None."""
    s = {}
    stack = [(a, b)]
    while stack:
        x, y = stack.pop()
        x, y = walk(x, s), walk(y, s)
        if x == y:
            continue
        if x[0] == "v" or y[0] == "v":
            v, w = (x, y) if x[0] == "v" else (y, x)
            if occurs(v[1], w, s):
                return None
            s[v[1]] = w
            continue
        if x[0] != y[0] or x[0] != "c":
            return None
        if x[1] != y[1] or len(x[2]) != len(y[2]):
            return None
        stack.extend(zip(x[2], y[2]))
    return s


def substitute(t, s):
    t = walk(t, s)
    if t[0] == "c":
        return ("c", t[1], tuple(substitute(a, s) for a in t[2]))
    return t


def simultaneous(t, s):
    """`t` with each variable bound by `s` replaced once by its value (values are not substituted again)."""
    if t[0] == "v":
        return s.get(t[1], t)
    if t[0] == "c":
        return ("c", t[1], tuple(simultaneous(a, s) for a in t[2]))
    return t


def py_match(p, t):
    s = {}
    stack = [(p, t)]
    while stack:
        x, y = stack.pop()
        if x[0] == "v":
            if x[1] in s:
                if s[x[1]] != y:
                    return False
            else:
                s[x[1]] = y
            continue
        if x[0] != y[0]:
            return False
        if x[0] != "c":
            if x != y:
                return False
            continue
        if x[1] != y[1] or len(x[2]) != len(y[2]):
            return False
        stack.extend(zip(x[2], y[2]))
    return True


def py_variant(a, b):
    return canonical(a) == canonical(b)


def gen_term(rng, depth, names, rename=None):
    r = rng.random()
    if depth == 0 or r < 0.3:
        k = rng.random()
        if k < 0.45:
            return ("v", rng.choice(names))
        if k < 0.75:
            return ("a", rng.choice(["a", "b", "c", "[]", "foo", "Q x", "+"]))
        return ("i", rng.randint(-3, 3))
    if r < 0.45:
        n = rng.randint(0, 3)
        tail = ("v", rng.choice(names)) if rng.random() < 0.3 else ("a", "[]")
        return plist([gen_term(rng, depth - 1, names) for _ in range(n)], tail)
    f = rng.choice([("f", 1), ("f", 2), ("g", 2), ("h", 3), ("g", 1)])
    return ("c", f[0], tuple(gen_term(rng, depth - 1, names) for _ in range(f[1])))


def instance(rng, t, names):
    """A random instance of `t`: some of its variables replaced by terms."""
    s = {}
    for v in {x for x in vars_of(t)}:
        if rng.random() < 0.6:
            s[v] = gen_term(rng, 2, names)
    return simultaneous(t, s)


def vars_of(t):
    if t[0] == "v":
        yield t[1]
    elif t[0] == "c":
        for a in t[2]:
            yield from vars_of(a)


def subterms(t):
    """Smaller terms for shrinking: each argument, and the term with one argument made an atom."""
    if t[0] != "c":
        return
    yield from t[2]
    for k in range(len(t[2])):
        if t[2][k] != ("a", "a"):
            yield ("c", t[1], t[2][:k] + (("a", "a"),) + t[2][k + 1:])


class TermCase:
    def __init__(self, command, a, b):
        self.command, self.a, self.b = command, a, b

    def line(self):
        return f"{self.command} {render(self.a)}{SEP}{render(self.b)}"

    def expected(self):
        if self.command == "unify":
            s = py_unify(self.a, self.b)
            return "fail" if s is None else canonical(substitute(("c", "u", (self.a, self.b)), s))
        if self.command == "match":
            return "yes" if py_match(self.a, self.b) else "no"
        return "yes" if py_variant(self.a, self.b) else "no"

    def check(self, got):
        exp = self.expected()
        return None if got == exp else f"expected {exp!r}"

    def shrinks(self):
        for x in subterms(self.a):
            yield TermCase(self.command, x, self.b)
        for y in subterms(self.b):
            yield TermCase(self.command, self.a, y)


def gen_term_case(rng):
    names = ["X", "Y", "Z", "W"][: rng.randint(1, 4)]
    a = gen_term(rng, rng.randint(1, 4), names)
    command = rng.choice(["unify", "unify", "match", "variant"])
    r = rng.random()
    if r < 0.4:
        b = instance(rng, a, names)
    elif r < 0.55 and command == "variant":
        b = simultaneous(a, {v: ("v", v + "r") for v in vars_of(a)})
    else:
        b = gen_term(rng, rng.randint(1, 4), names)
    if rng.random() < 0.5:
        a, b = (b, a) if command == "unify" else (a, b)
    return TermCase(command, a, b)


# ---------------------------------------------------------------------------------------------------------------------
# Datalog
# ---------------------------------------------------------------------------------------------------------------------

DOMAIN = ["a", "b", "c", 0, 1, 2, 3]


def dl_value(x):
    return str(x) if isinstance(x, int) else x


def dl_key(x):
    return (0, x, "") if isinstance(x, int) else (1, 0, x)


def dl_var(a):
    """A Datalog variable is a name starting with an uppercase letter (atoms start lowercase)."""
    return isinstance(a, str) and a[:1].isupper()


# Arithmetic expression trees: an int, a variable, (op, a, b) with op in + - * // mod min max, ('abs', a) or
# ('neg', a). Evaluation is the engine's: 64-bit checked, `//` truncating, `mod` floored.
I64_MIN, I64_MAX = -(1 << 63), (1 << 63) - 1


def i64(x):
    if not I64_MIN <= x <= I64_MAX:
        raise ValueError("integer overflow")
    return x


def dl_eval(e, val):
    """The value of expression `e`, variables read through `val`; ValueError on an atom operand, an overflow or a
    zero divisor, exactly as the engine refuses."""
    if isinstance(e, int):
        return e
    if isinstance(e, str):
        x = val(e)
        if x is None:
            raise ValueError("unbound variable in arithmetic")
        if not isinstance(x, int):
            raise ValueError("atom in arithmetic")
        return x
    op = e[0]
    if op == "abs":
        return i64(abs(dl_eval(e[1], val)))
    if op == "neg":
        return i64(-dl_eval(e[1], val))
    a, b = dl_eval(e[1], val), dl_eval(e[2], val)
    if op == "+":
        return i64(a + b)
    if op == "-":
        return i64(a - b)
    if op == "*":
        return i64(a * b)
    if op == "//":
        if b == 0:
            raise ValueError("zero divisor")
        q = abs(a) // abs(b)  # truncation toward zero, as C++
        return i64(-q if (a < 0) != (b < 0) else q)
    if op == "mod":
        if b == 0:
            raise ValueError("zero divisor")
        return a % b  # Python's % is floored, as the engine's mod
    if op == "min":
        return min(a, b)
    if op == "max":
        return max(a, b)
    raise AssertionError(f"bad operator {op!r}")


def expr_vars(e):
    if isinstance(e, str):
        yield e
    elif isinstance(e, tuple):
        for a in e[1:]:
            yield from expr_vars(a)


def expr_render(e):
    if isinstance(e, int):
        return str(e) if e >= 0 else f"({e})"
    if isinstance(e, str):
        return e
    op = e[0]
    if op == "abs":
        return f"abs({expr_render(e[1])})"
    if op == "neg":
        return f"(-{expr_render(e[1])})"
    if op in ("min", "max"):
        return f"{op}({expr_render(e[1])}, {expr_render(e[2])})"
    return f"({expr_render(e[1])} {op} {expr_render(e[2])})"


def gen_expr(rng, bound, depth):
    """An expression over the bound variables and small integers, with the occasional huge or zero constant so
    that overflow and zero divisors happen."""
    if depth == 0 or rng.random() < 0.4:
        if bound and rng.random() < 0.75:
            return rng.choice(bound)
        if rng.random() < 0.85:
            return rng.randint(-3, 3)
        return rng.choice([0, 1, 2**62, -(2**62), 2**63 - 1, -(2**63 - 1)])
    r = rng.random()
    if r < 0.12:
        return ("abs", gen_expr(rng, bound, depth - 1))
    if r < 0.24:
        return ("neg", gen_expr(rng, bound, depth - 1))
    op = rng.choice(["+", "+", "-", "-", "*", "//", "mod", "min", "max"])
    return (op, gen_expr(rng, bound, depth - 1), gen_expr(rng, bound, depth - 1))


class DatalogCase:
    """facts: {rel: set of tuples}; rules: [(head, body)] with head (rel, args) and body literals
    ('+', rel, args) | ('-', rel, args) | ('\\=', a, b) | ('<', a, b) | ('is', result, expr) |
    ('cmp', op, expr, expr) with op in < =< > >= =:= =\\= | ('agg', op, expr|None, goal, result) with op in
    count/sum/max/min and goal a list of positive, comparison and `is` literals; args are variables 'X…' or
    constants, expressions the trees gen_expr builds."""

    def __init__(self, arity, facts, rules, query, expect_error=False):
        self.arity, self.facts, self.rules, self.query, self.expect_error = arity, facts, rules, query, expect_error

    @staticmethod
    def arg(x):
        return x if isinstance(x, str) and x[:1].isupper() else dl_value(x)

    def lit(self, l):
        if l[0] in ("+", "-"):
            text = l[1] + ("(" + ", ".join(self.arg(a) for a in l[2]) + ")" if l[2] else "")
            return text if l[0] == "+" else "\\+ " + text
        if l[0] == "is":
            return f"{self.arg(l[1])} is {expr_render(l[2])}"
        if l[0] == "cmp":
            return f"{expr_render(l[2])} {l[1]} {expr_render(l[3])}"
        if l[0] == "agg":
            spec = "count" if l[1] == "count" else f"{l[1]}({expr_render(l[2])})"
            goal = ", ".join(self.lit(g) for g in l[3])
            return f"aggregate_all({spec}, {f'({goal})' if len(l[3]) > 1 else goal}, {self.arg(l[4])})"
        return f"{self.arg(l[1])} {l[0]} {self.arg(l[2])}"

    def text(self):
        out = []
        for rel in sorted(self.facts):
            for t in sorted(self.facts[rel], key=lambda t: [dl_key(x) for x in t]):
                out.append(rel + ("(" + ", ".join(dl_value(x) for x in t) + ")" if t else "") + ".")
        for head, body in self.rules:
            h = self.lit(("+",) + head)
            out.append(h + " :- " + ", ".join(self.lit(l) for l in body) + "." if body else h + ".")
        return " ".join(out)

    def line(self):
        return "datalog " + self.text() + SEP + ", ".join(self.lit(l) for l in self.query)

    def strata(self):
        rels = set(self.arity)
        level = {r: 0 for r in rels}
        for _ in range(len(rels) + 2):
            changed = False
            for (h, _), body in self.rules:
                for l in body:
                    if l[0] in ("+", "-"):
                        needs = [(l[1], 1 if l[0] == "-" else 0)]
                    elif l[0] == "agg":  # an aggregate stratifies like a negation
                        needs = [(g[1], 1) for g in l[3] if g[0] == "+"]
                    else:
                        continue
                    for r, plus in needs:
                        need = level[r] + plus
                        if level[h] < need:
                            level[h] = need
                            changed = True
            if not changed:
                return level
            if max(level.values()) > len(rels):
                return None
        return None

    @staticmethod
    def test_vars(l):
        """The variables a test literal needs bound: a negation's or comparison's arguments, an expression's."""
        if l[0] == "-":
            return [a for a in l[2] if dl_var(a)]
        if l[0] in ("\\=", "<"):
            return [a for a in (l[1], l[2]) if dl_var(a)]
        if l[0] == "is":
            return list(expr_vars(l[2]))
        if l[0] == "cmp":
            return list(expr_vars(l[2])) + list(expr_vars(l[3]))
        return []

    def plan_body(self, body, bound, in_goal):
        """The engine's planner: positive literals bind in written order, an aggregate binds its result alone, a
        test waits until its variables are bound; `bound` updated. ValueError for an unbound test variable, or a
        negated or aggregate literal in an aggregate's goal (as the engine refuses at plan time)."""
        waiting = []
        for l in body:
            if l[0] == "+":
                bound.update(a for a in l[2] if dl_var(a))
            elif l[0] == "agg":
                if in_goal:
                    raise ValueError("nested aggregate")
                goal_bound = set(bound)
                self.plan_body(l[3], goal_bound, True)
                if l[1] != "count":  # the folded expression's variables must be bound by the goal or before it
                    for v in expr_vars(l[2]):
                        if v not in goal_bound:
                            raise ValueError("unsafe aggregate expression")
                if dl_var(l[4]):
                    bound.add(l[4])
            elif l[0] == "-" and in_goal:
                raise ValueError("negated literal in an aggregate's goal")
            else:
                waiting.append(l)
            progress = True
            while progress:
                progress = False
                for k, w in enumerate(waiting):
                    if all(v in bound for v in self.test_vars(w)):
                        if w[0] == "is" and dl_var(w[1]):
                            bound.add(w[1])
                        waiting.pop(k)
                        progress = True
                        break
        if waiting:
            raise ValueError("unsafe")

    def safety(self):
        """The refusals the engine issues at plan time, as ValueError: unsafe bodies, heads and goals."""
        for (h, hargs), body in self.rules:
            bound = set()
            self.plan_body(list(body), bound, False)
            if any(dl_var(a) and a not in bound for a in hargs):
                raise ValueError("unsafe head")
        self.plan_body(list(self.query), set(), False)

    def ready(self, l, binding):
        return all(v in binding for v in self.test_vars(l))

    def satisfy(self, body, model, binding):
        if not body:
            yield binding
            return
        l, rest = body[0], body[1:]
        val = lambda a: binding.get(a, None) if dl_var(a) else a
        if l[0] == "+":
            for t in model.get(l[1], ()):
                b = dict(binding)
                ok = True
                for a, x in zip(l[2], t):
                    if dl_var(a):
                        if a in b and b[a] != x:
                            ok = False
                            break
                        b[a] = x
                    elif a != x:
                        ok = False
                        break
                if ok:
                    yield from self.satisfy(rest, model, b)
            return
        if l[0] == "agg":
            yield from self.run_aggregate(l, rest, model, binding)
            return
        # Tests run once their variables are bound: reorder by deferring to the next literal that can run.
        if not self.ready(l, binding):
            later = [i for i, x in enumerate(rest) if x[0] in ("+", "agg") or self.ready(x, binding)]
            if not later:
                raise ValueError("unsafe")
            i = later[0]
            yield from self.satisfy(rest[: i + 1] + (l,) + rest[i + 1:], model, binding)
            return
        if l[0] == "-":
            if tuple(val(a) for a in l[2]) not in model.get(l[1], set()):
                yield from self.satisfy(rest, model, binding)
        elif l[0] == "\\=":
            if val(l[1]) != val(l[2]):
                yield from self.satisfy(rest, model, binding)
        elif l[0] == "<":
            x, y = val(l[1]), val(l[2])
            if not (isinstance(x, int) and isinstance(y, int)):
                raise ValueError("atom compared")
            if x < y:
                yield from self.satisfy(rest, model, binding)
        elif l[0] == "is":
            x = dl_eval(l[2], val)
            r = l[1]
            if dl_var(r):
                if r in binding:
                    if binding[r] != x:
                        return
                    yield from self.satisfy(rest, model, binding)
                    return
                b = dict(binding)
                b[r] = x
                yield from self.satisfy(rest, model, b)
            elif r == x:
                yield from self.satisfy(rest, model, binding)
        else:  # 'cmp'
            x, y = dl_eval(l[2], val), dl_eval(l[3], val)
            if {"<": x < y, "=<": x <= y, ">": x > y, ">=": x >= y, "=:=": x == y, "=\\=": x != y}[l[1]]:
                yield from self.satisfy(rest, model, binding)

    def run_aggregate(self, l, rest, model, binding):
        """aggregate_all: the aggregate of the goal's distinct solutions; the variables already bound are the
        group's identity, the others are existential. count and sum of no solutions are 0, max and min fail."""
        _, op, expr, goal, result = l
        solutions = list(self.satisfy(tuple(goal), model, dict(binding)))
        if op == "count":
            value = len(solutions)
        elif not solutions and op in ("max", "min"):
            return
        else:
            value, first = 0, True
            for b in solutions:
                x = dl_eval(expr, lambda a: b.get(a, None) if dl_var(a) else a)
                if op == "sum":
                    value = i64(value + x)
                elif op == "max":
                    value = x if first else max(value, x)
                else:
                    value = x if first else min(value, x)
                first = False
        if dl_var(result):
            if result in binding:
                if binding[result] != value:
                    return
                yield from self.satisfy(rest, model, binding)
                return
            b = dict(binding)
            b[result] = value
            yield from self.satisfy(rest, model, b)
        elif result == value:
            yield from self.satisfy(rest, model, binding)

    def answer_vars(self):
        """The query's answer variables, in the engine's order: its named variables by first occurrence in the
        text, less the variables occurring only inside an aggregate's goal or folded expression."""
        order, outside = [], set()

        def see(a, out):
            if dl_var(a):
                if a not in order:
                    order.append(a)
                if out:
                    outside.add(a)

        def walk(e, out):
            if dl_var(e):
                see(e, out)
            elif isinstance(e, tuple):
                for a in e[1:]:
                    walk(a, out)

        for l in self.query:
            if l[0] in ("+", "-"):
                for a in l[2]:
                    see(a, True)
            elif l[0] in ("\\=", "<"):
                see(l[1], True), see(l[2], True)
            elif l[0] == "is":
                see(l[1], True), walk(l[2], True)
            elif l[0] == "cmp":
                walk(l[2], True), walk(l[3], True)
            else:  # 'agg': the spec's expression and the goal are not answer positions
                if l[1] != "count":
                    walk(l[2], False)
                for g in l[3]:
                    if g[0] in ("+", "-"):
                        for a in g[2]:
                            see(a, False)
                    elif g[0] in ("\\=", "<"):
                        see(g[1], False), see(g[2], False)
                    elif g[0] == "is":
                        see(g[1], False), walk(g[2], False)
                    elif g[0] == "cmp":
                        walk(g[2], False), walk(g[3], False)
                see(l[4], True)
        return [v for v in order if v in outside and not v.startswith("_")]

    def expected(self):
        level = self.strata()
        if level is None:
            return "error"
        model = {r: set(ts) for r, ts in self.facts.items()}
        try:
            self.safety()
            for s in range(max(level.values(), default=0) + 1):
                rules = [r for r in self.rules if level[r[0][0]] == s]
                while True:
                    new = []
                    for (h, hargs), body in rules:
                        for b in self.satisfy(tuple(body), model, {}):
                            new.append((h, tuple(b[a] if isinstance(a, str) and a[:1].isupper() else a
                                                 for a in hargs)))
                    grew = False
                    for h, t in new:
                        if t not in model.setdefault(h, set()):
                            model[h].add(t)
                            grew = True
                    if not grew:
                        break
            names = self.answer_vars()
            rows = {tuple(b[n] for n in names) for b in self.satisfy(tuple(self.query), model, {})}
        except ValueError:
            return "error"
        rows = sorted(rows, key=lambda r: [dl_key(x) for x in r])
        return "\t".join(["ok"] + [" ".join(dl_value(x) for x in r) for r in rows])

    def check(self, got):
        exp = "error" if self.expect_error else self.expected()
        return None if got == exp else f"expected {exp!r}"

    def shrinks(self):
        for k in range(len(self.rules)):
            yield DatalogCase(self.arity, self.facts, self.rules[:k] + self.rules[k + 1:], self.query,
                              self.expect_error)
        for rel in self.facts:
            for t in sorted(self.facts[rel], key=lambda t: [dl_key(x) for x in t]):
                facts = dict(self.facts)
                facts[rel] = self.facts[rel] - {t}
                yield DatalogCase(self.arity, facts, self.rules, self.query, self.expect_error)


def gen_datalog(rng):
    nrel = rng.randint(2, 6)
    arity = {f"r{k}": rng.randint(0 if k else 1, 2) for k in range(nrel)}
    layer = {r: k // 2 for k, r in enumerate(arity)}
    domain = DOMAIN[: rng.randint(2, len(DOMAIN))]
    facts = {}
    for r, n in arity.items():
        if layer[r] == 0 or rng.random() < 0.3:
            facts[r] = {tuple(rng.choice(domain) for _ in range(n)) for _ in range(rng.randint(0, 8))}
    rules = []
    rels = list(arity)
    for _ in range(rng.randint(1, 7)):
        h = rng.choice([r for r in rels if layer[r] > 0] or rels)
        variables = ["X", "Y", "Z", "W"][: rng.randint(1, 4)]
        body, bound, arith_results = [], [], []
        for _ in range(rng.randint(1, 3)):
            candidates = [r for r in rels if layer[r] <= layer[h]]
            r = rng.choice(candidates)
            args = tuple(rng.choice(variables) if rng.random() < 0.8 else rng.choice(domain) for _ in range(arity[r]))
            body.append(("+", r, args))
            bound += [a for a in args if isinstance(a, str) and a[:1].isupper()]
        if bound and rng.random() < 0.4:
            lower = [r for r in rels if layer[r] < layer[h]]
            if lower:
                r = rng.choice(lower)
                body.insert(rng.randint(0, len(body)), ("-", r, tuple(rng.choice(bound) for _ in range(arity[r]))))
        if bound and rng.random() < 0.3:
            body.append(("\\=", rng.choice(bound), rng.choice(bound + domain)))
        if bound and rng.random() < 0.4:
            roll = rng.random()
            if roll < 0.45:
                # `is` binding a fresh variable the head may read, or testing one already bound.
                result = rng.choice(bound) if rng.random() < 0.2 else rng.choice(["R", "S"])
                body.append(("is", result, gen_expr(rng, bound, rng.randint(1, 3))))
                if result not in bound:
                    arith_results.append(result)  # a source of fresh constants: see head_pool below
                bound = bound + [result]
            elif roll < 0.8:
                # A numeric comparison with expressions on both sides.
                body.append(("cmp", rng.choice(["<", "=<", ">", ">=", "=:=", "=\\="]),
                             gen_expr(rng, bound, rng.randint(0, 2)), gen_expr(rng, bound, rng.randint(0, 2))))
            else:
                # An aggregate over strictly lower-layer relations, grouping by some of the bound variables.
                lower = [r for r in rels if layer[r] < layer[h]]
                if lower:
                    r = rng.choice(lower)
                    keep = [v for v in dict.fromkeys(bound) if rng.random() < 0.5]
                    locals_ = [v for v in ("L", "M") if rng.random() < 0.6]
                    gargs = tuple(rng.choice(keep + locals_) if (keep or locals_) and rng.random() < 0.8
                                  else rng.choice(domain) for _ in range(arity[r]))
                    goal = [("+", r, gargs)]
                    gbound = [a for a in gargs if dl_var(a)]
                    if gbound and rng.random() < 0.4:
                        goal.append(("cmp", rng.choice(["<", "=<", ">", ">="]),
                                     gen_expr(rng, gbound, 1), gen_expr(rng, gbound, 1)))
                    if gbound and rng.random() < 0.3:
                        goal.append(("is", "N", gen_expr(rng, gbound, 1)))
                        gbound = gbound + ["N"]
                    op = rng.choice(["count", "count", "sum", "max", "min"])
                    expr = None if op == "count" else gen_expr(rng, gbound, rng.randint(0, 2))
                    body.append(("agg", op, expr, goal, "R"))
                    bound = bound + ["R"]
        # A fresh `is` value may reach the head only when the rule cannot recurse (its positive literals read
        # strictly lower layers): else each round would mint new constants and the fixpoint would not end. An
        # aggregate's result is drawn from complete lower strata, so it is always finite.
        strict = all(layer[l[1]] < layer[h] for l in body if l[0] == "+")
        head_pool = bound if strict else [v for v in bound if v not in arith_results]
        hargs = tuple(rng.choice(head_pool) if head_pool and rng.random() < 0.85 else rng.choice(domain)
                      for _ in range(arity[h]))
        rules.append(((h, hargs), body))
    expect_error = False
    roll = rng.random()
    if roll < 0.05:
        # A negative cycle through two new relations: not stratifiable (the oracle finds it too).
        arity.update({"na": 1, "nb": 1, "dom": 1})
        facts["dom"] = {(x,) for x in domain}
        rules.append((("na", ("X",)), [("+", "dom", ("X",)), ("-", "nb", ("X",))]))
        rules.append((("nb", ("X",)), [("+", "dom", ("X",)), ("-", "na", ("X",))]))
    elif roll < 0.1:
        # An unsafe rule: a head variable no positive literal binds.
        r = rng.choice(rels)
        if arity[r]:
            rules.append(((r, ("V",) * arity[r]), [("+", rels[0], ("X",) * arity[rels[0]])]))
            expect_error = True
    elif roll < 0.125:
        # A cycle through an aggregate: not stratifiable either.
        arity.update({"ga": 2, "gb": 2, "gdom": 1})
        facts["gdom"] = {(x,) for x in domain}
        rules.append((("ga", ("X", "N")), [("+", "gdom", ("X",)),
                                          ("agg", "count", None, [("+", "gb", ("X", "Y"))], "N")]))
        rules.append((("gb", ("X", "Y")), [("+", "gdom", ("X",)), ("+", "gdom", ("Y",)), ("+", "ga", ("X", "N"))]))
        expect_error = True
    elif roll < 0.15:
        # An unsafe `is`: its expression reads a variable nothing binds.
        r = rng.choice(rels)
        if arity[r]:
            rules.append(((r, ("R",) + ("X",) * (arity[r] - 1)),
                          [("+", rels[0], ("X",) * arity[rels[0]]), ("is", "R", ("+", "U", 1))]))
            expect_error = True
    q = rng.choice(rels)
    qvars = ["A", "B", "C"]
    query = [("+", q, tuple(rng.choice(qvars) if rng.random() < 0.7 else rng.choice(domain) for _ in range(arity[q])))]
    qbound = [a for a in query[0][2] if isinstance(a, str)]
    if qbound and rng.random() < 0.3:
        r = rng.choice(rels)
        query.append(("-", r, tuple(rng.choice(qbound) for _ in range(arity[r]))))
    if rng.random() < 0.2:
        r = rng.choice(rels)
        query.append(("+", r, tuple(rng.choice(qvars) for _ in range(arity[r]))))
    qbound = [a for l in query if l[0] == "+" for a in l[2] if dl_var(a)]
    if rng.random() < 0.25:
        # An aggregate in the query, over one relation, its result a variable or a guessed constant.
        r = rng.choice(rels)
        gargs = tuple(rng.choice(qbound + ["L"]) if rng.random() < 0.7 else rng.choice(domain)
                      for _ in range(arity[r]))
        op = rng.choice(["count", "count", "sum", "max", "min"])
        gbound = [a for a in gargs if dl_var(a)]
        expr = None if op == "count" else gen_expr(rng, gbound, 1)
        result = rng.choice(qvars) if rng.random() < 0.8 else rng.randint(-1, 4)
        query.append(("agg", op, expr, [("+", r, gargs)], result))
    elif qbound and rng.random() < 0.2:
        # An `is` in the query, binding a fresh variable or testing a bound one.
        result = rng.choice(qbound) if rng.random() < 0.4 else rng.choice(["R", "N"])
        query.append(("is", result, gen_expr(rng, qbound, rng.randint(1, 2))))
    return DatalogCase(arity, facts, rules, query, expect_error)


# ---------------------------------------------------------------------------------------------------------------------
# Propositional formulas: ('v', i) | ('const', b) | ('!', f) | (op, f, g) with op in & | ^ -> <->
# ---------------------------------------------------------------------------------------------------------------------

def prop_eval(f, env):
    k = f[0]
    if k == "v":
        return env[f[1]]
    if k == "const":
        return f[1]
    if k == "!":
        return not prop_eval(f[1], env)
    a, b = prop_eval(f[1], env), prop_eval(f[2], env)
    return {"&": a and b, "|": a or b, "^": a != b, "->": (not a) or b, "<->": a == b}[k]


SPELL = {"&": ["&", "&&", "/\\"], "|": ["|", "||", "\\/"], "^": ["^"], "->": ["->", "=>"], "<->": ["<->", "<=>"]}


def prop_render(f, rng):
    k = f[0]
    if k == "v":
        return f"v{f[1]}"
    if k == "const":
        return rng.choice(["true", "1"]) if f[1] else rng.choice(["false", "0"])
    if k == "!":
        return rng.choice(["!", "~"]) + "(" + prop_render(f[1], rng) + ")"
    return "(" + prop_render(f[1], rng) + " " + rng.choice(SPELL[k]) + " " + prop_render(f[2], rng) + ")"


def prop_parse(text, names):
    """The driver's grammar: <-> (left) < -> (right) < | < ^ < & < !."""
    toks = []
    i = 0
    while i < len(text):
        c = text[i]
        if c.isspace():
            i += 1
        elif text.startswith("<->", i):
            toks.append("<->")
            i += 3
        elif text.startswith("->", i):
            toks.append("->")
            i += 2
        elif c in "&|^!()":
            toks.append(c)
            i += 1
        else:
            j = i
            while j < len(text) and (text[j].isalnum() or text[j] == "_"):
                j += 1
            if j == i:
                raise ValueError(f"bad character {c!r} in {text!r}")
            toks.append(text[i:j])
            i = j
    pos = [0]

    def peek():
        return toks[pos[0]] if pos[0] < len(toks) else None

    def take():
        pos[0] += 1
        return toks[pos[0] - 1]

    def iff():
        f = imp()
        while peek() == "<->":
            take()
            f = ("<->", f, imp())
        return f

    def imp():
        f = disj()
        if peek() == "->":
            take()
            return ("->", f, imp())
        return f

    def disj():
        f = xor()
        while peek() == "|":
            take()
            f = ("|", f, xor())
        return f

    def xor():
        f = conj()
        while peek() == "^":
            take()
            f = ("^", f, conj())
        return f

    def conj():
        f = unary()
        while peek() == "&":
            take()
            f = ("&", f, unary())
        return f

    def unary():
        t = take()
        if t == "!":
            return ("!", unary())
        if t == "(":
            f = iff()
            assert take() == ")"
            return f
        if t in ("true", "false"):
            return ("const", t == "true")
        return ("v", names.index(t))

    f = iff()
    if pos[0] != len(toks):
        raise ValueError(f"trailing tokens in {text!r}")
    return f


def table(f, n):
    return [prop_eval(f, [(k >> i) & 1 == 1 for i in range(n)]) for k in range(1 << n)]


def is_nnf(f):
    if f[0] in ("v", "const"):
        return True
    if f[0] == "!":
        return f[1][0] == "v"
    return f[0] in ("&", "|") and is_nnf(f[1]) and is_nnf(f[2])


def has_const(f):
    if f[0] == "const":
        return True
    return any(has_const(x) for x in f[1:] if isinstance(x, tuple))


def parse_cnf(field):
    parts = field.split(" ", 2)
    n, k = int(parts[0]), int(parts[1])
    body = parts[2] if len(parts) > 2 else ""
    clauses = [[int(x) for x in c.split()] for c in body.split(";")] if k else []
    if len(clauses) != k:
        raise ValueError(f"{k} clauses announced, {len(clauses)} read")
    return n, clauses


def cnf_true(clauses, env):
    return all(any(env[abs(l) - 1] == (l > 0) for l in c) for c in clauses)


class PropCase:
    def __init__(self, f, text):
        self.f, self.text = f, text

    def line(self):
        return "prop " + self.text

    def check(self, got):
        fields = got.split("\t")
        if len(fields) != 5:
            return "malformed answer"
        names = fields[0].split() if fields[0] else []
        # The driver numbers variables by first appearance; the oracle's formula uses vK: map by name.
        idx = [int(nm[1:]) for nm in names]
        n = len(names)
        remap = lambda f: f if f[0] == "const" else ("v", idx.index(f[1])) if f[0] == "v" else \
            (f[0],) + tuple(remap(x) for x in f[1:])
        f = remap(self.f)
        truth = table(f, n)
        nnf = prop_parse(fields[1], names)
        if not is_nnf(nnf):
            return f"not in negation normal form: {fields[1]}"
        if table(nnf, n) != truth:
            return f"NNF not equivalent: {fields[1]}"
        simp = prop_parse(fields[2], names)
        if table(simp, n) != truth:
            return f"simplified formula not equivalent: {fields[2]}"
        if has_const(simp) and simp[0] != "const":
            return f"simplified formula keeps a constant: {fields[2]}"
        cn, clauses = (n, None) if fields[3] == "too-large" else parse_cnf(fields[3])
        if clauses is not None and (cn != n or [cnf_true(clauses, [(k >> i) & 1 == 1 for i in range(n)])
                                                for k in range(1 << n)] != truth):
            return "CNF not equivalent"
        tn, tclauses = parse_cnf(fields[4])
        if tn < n:
            return "Tseitin CNF lost variables"
        # Each assignment of the formula's variables must extend to a model exactly when the formula holds, and then
        # in exactly one way (the encoding preserves the model count).
        with Solver(name="minisat22", bootstrap_with=tclauses) as solver:
            for k in range(1 << n):
                assumptions = [(i + 1) if (k >> i) & 1 else -(i + 1) for i in range(n)]
                sat = solver.solve(assumptions=assumptions)
                if sat != truth[k]:
                    return f"Tseitin CNF: assignment {k} extends {sat}, the formula is {truth[k]}"
                if sat and tn > n:
                    model = solver.get_model()
                    block = [-l for l in model if n < abs(l) <= tn]
                    with Solver(name="minisat22", bootstrap_with=tclauses + [block]) as again:
                        if again.solve(assumptions=assumptions):
                            return f"Tseitin CNF: assignment {k} extends in two ways"
        return None

    def shrinks(self):
        rng = random.Random(0)
        f = self.f
        if f[0] == "!":
            yield PropCase(f[1], prop_render(f[1], rng))
        elif f[0] not in ("v", "const"):
            for g in (f[1], f[2]):
                yield PropCase(g, prop_render(g, rng))


def gen_formula(rng, n, size):
    if size == 0 or rng.random() < 0.12:
        if rng.random() < 0.1:
            return ("const", rng.random() < 0.5)
        return ("v", rng.randrange(n))
    if rng.random() < 0.2:
        return ("!", gen_formula(rng, n, size - 1))
    left = rng.randrange(size)
    return (rng.choice(["&", "|", "^", "->", "<->"]), gen_formula(rng, n, left), gen_formula(rng, n, size - 1 - left))


def gen_prop(rng):
    n = rng.randint(1, 9)
    f = gen_formula(rng, n, rng.randint(0, 22))
    if rng.random() < 0.1:  # adversarial: a deep chain of one connective, or a parity
        op = rng.choice(["^", "<->", "->"])
        f = ("v", 0)
        for k in range(1, n):
            f = (op, f, ("v", k))
    return PropCase(f, prop_render(f, rng))


# ---------------------------------------------------------------------------------------------------------------------
# SLD resolution against SWI-Prolog
# ---------------------------------------------------------------------------------------------------------------------

LIBRARY = {
    "app": "app([], L, L). app([H|T], L, [H|R]) :- app(T, L, R).",
    "rev": "rev(L, R) :- rev(L, [], R). rev([], A, A). rev([H|T], A, R) :- rev(T, [H|A], R).",
    "mem": "mem(X, [X|_]). mem(X, [_|T]) :- mem(X, T).",
    "sel": "sel(X, [X|T], T). sel(X, [H|T], [H|R]) :- sel(X, T, R).",
    "perm": "perm([], []). perm(L, [H|T]) :- sel(H, L, R), perm(R, T).",
    "len": "len([], 0). len([_|T], N) :- len(T, M), N is M + 1.",
    "first": "first(X, [X|_]) :- !. first(X, [_|T]) :- first(X, T).",
    "nomem": "nomem(_, []). nomem(X, [Y|T]) :- X \\= Y, nomem(X, T).",
    "maxl": "maxl([X], X). maxl([H|T], M) :- maxl(T, N), ( H > N -> M = H ; M = N ).",
    "sum": "sum([], 0). sum([H|T], S) :- sum(T, S0), S is S0 + H.",
    "count": "count(_, [], 0). count(X, [X|T], N) :- !, count(X, T, M), N is M + 1. "
             "count(X, [_|T], N) :- count(X, T, N).",
}
NEEDS = {"perm": ["sel"]}


def random_list(rng, vars_ok=True):
    items = []
    for _ in range(rng.randint(0, 4)):
        r = rng.random()
        items.append(rng.choice(["a", "b", "c"]) if r < 0.5 else str(rng.randint(0, 5)) if r < 0.85 or not vars_ok
                     else rng.choice(["_", "E"]))
    tail = "" if rng.random() < 0.85 or not vars_ok or not items else "|T"
    return "[" + ", ".join(items) + tail + "]"


def gen_list_case(rng):
    preds = rng.sample(sorted(LIBRARY), rng.randint(1, 3))
    for p in list(preds):
        preds += [q for q in NEEDS.get(p, []) if q not in preds]
    L = lambda: random_list(rng)
    G = lambda: random_list(rng, vars_ok=False)
    goals = {
        "app": lambda: rng.choice([f"app(X, Y, {G()})", f"app({G()}, {L()}, Z)", "app(X, [c], Y)",
                                   f"app({L()}, Y, {G()})"]),
        "rev": lambda: rng.choice([f"rev({G()}, R)", f"rev(R, {G()})"]),
        "mem": lambda: rng.choice([f"mem(X, {L()})", f"mem(b, {L()})", f"mem(X, {G()}), X \\= a"]),
        "sel": lambda: f"sel(X, {G()}, R)",
        "perm": lambda: "perm([" + ", ".join(rng.sample(["a", "b", "c", "d"], rng.randint(0, 4))) + "], P)",
        "len": lambda: rng.choice([f"len({L()}, N)", f"len(L, {rng.randint(0, 3)})"]),
        "first": lambda: f"first(X, {L()})",
        "nomem": lambda: f"nomem({rng.choice(['a', 'z', 'X'])}, {G()})",
        "maxl": lambda: f"maxl([{', '.join(str(rng.randint(-3, 9)) for _ in range(rng.randint(1, 4)))}], M)",
        "sum": lambda: rng.choice([f"sum([{', '.join(str(rng.randint(0, 9)) for _ in range(rng.randint(0, 4)))}], S)",
                                   "sum([1, a], S)", "sum([X], S)"]),
        "count": lambda: f"count({rng.choice(['a', 'b', 'X'])}, {G()}, N)",
    }
    goal = goals[rng.choice(preds)]()
    if rng.random() < 0.3:
        goal = rng.choice([f"\\+ ({goal})", f"({goal}), !", f"( {goal} -> true ; fail )", f"( {goal} ; X = alt )",
                           f"call(({goal}))", f"\\+ \\+ ({goal})"])
    return " ".join(LIBRARY[p] for p in preds), goal


def gen_datalog_like(rng):
    consts = ["a", "b", "c", "d"][: rng.randint(2, 4)]
    clauses = []
    for _ in range(rng.randint(1, 8)):
        clauses.append(f"e({rng.choice(consts)}, {rng.choice(consts)}).")
    for c in consts:
        if rng.random() < 0.5:
            clauses.append(f"n({c}).")
    clauses.append("n(z).")
    rules = [
        "p(X, Y) :- e(X, Y).",
        "p(X, Y) :- e(X, Z), p(Z, Y).",
        "q(X) :- n(X), \\+ e(X, _).",
        "r(X, Y) :- e(X, Y), !.",
        "s(X) :- n(X), ( e(X, X) -> true ; fail ).",
        "t(X, Y) :- ( e(X, Y) ; e(Y, X) ).",
        "u(X) :- n(X), X \\== a.",
        "w(X, Y) :- n(X), n(Y), X \\= Y.",
    ]
    clauses += rng.sample(rules, rng.randint(1, len(rules)))
    defined = {c.split("(")[0].split(" ")[0].rstrip(".") for c in clauses}
    heads = sorted(defined)
    pick = rng.choice(heads)
    arity = {"e": 2, "n": 1, "p": 2, "q": 1, "r": 2, "s": 1, "t": 2, "u": 1, "w": 2}[pick]
    args = ", ".join(rng.choice(["X", "Y", rng.choice(consts)]) for _ in range(arity))
    goal = f"{pick}({args})"
    r = rng.random()
    if r < 0.1:
        goal += ", undefined_pred(X)"
    elif r < 0.15:
        goal = "X is Y + 1"
    elif r < 0.2:
        goal = (f"X is {rng.randint(-9, 9)} // {rng.randint(-2, 2)}, "
                f"Y is {rng.randint(-9, 9)} mod {rng.choice([-3, 2, 5])}")
    return " ".join(clauses), goal


class SldCase:
    def __init__(self, program, goal):
        self.program, self.goal = program, goal

    def line(self):
        return f"sld 300000 50 1 {self.program}{SEP}{self.goal}"

    def stepped_line(self, step):
        return f"sldx {step} 300000 50 1 {self.program}{SEP}{self.goal}"

    def shrinks(self):
        clauses = [c.strip() + "." for c in self.program.split(". ") if c.strip()]
        clauses = [c[:-1] if c.endswith("..") else c for c in clauses]
        for k in range(len(clauses)):
            yield SldCase(" ".join(clauses[:k] + clauses[k + 1:]), self.goal)


SWI_RUNNER = r"""
:- use_module(library(time)).
:- set_prolog_flag(occurs_check, true).

main :-
    current_prolog_flag(argv, Argv),
    last(Argv, File),
    read_file_to_terms(File, Cases, []),
    forall(member(C, Cases), run_safely(C)),
    halt.

run_safely(C) :-
    C = case(Id, _, _),
    (   catch(run(C), E, (format("~w\trunner-error ~q~n", [Id, E]), true)) -> true
    ;   format("~w\trunner-failed~n", [Id])
    ).

run(case(Id, Prog, Goal)) :-
    atom_concat(fz, Id, M),
    load_program(M, Prog),
    term_string(G, Goal, [variable_names(Bs)]),
    include(visible, Bs, Vis),
    nb_setval(acc, []), nb_setval(cnt, 0),
    catch(call_with_time_limit(3, solve(M, G, Vis)), E, true),
    (   var(E) -> Status = exhausted
    ;   E == sollimit -> Status = solution_limit
    ;   E = time_limit_exceeded -> Status = inference_limit
    ;   Status = error
    ),
    nb_getval(acc, Acc), reverse(Acc, Answers),
    format("~w\t~w", [Id, Status]),
    forall(member(A, Answers), format("\t~s", [A])),
    nl.

visible(Name = _) :- \+ sub_atom(Name, 0, 1, _, '_').

load_program(M, Text) :-
    open_string(Text, S),
    repeat,
    read_term(S, T, []),
    (   T == end_of_file -> !, close(S)
    ;   assertz(M:T), fail
    ).

solve(M, G, Vis) :- ( M:G, record(Vis), fail ; true ).

record(Vis) :-
    values(Vis, Vs0),
    copy_term(Vs0, Vs),
    term_variables(Vs, Free),
    number_free(Free, 0),
    with_output_to(string(S), answer(Vis, Vs)),
    nb_getval(acc, A), nb_setval(acc, [S|A]),
    nb_getval(cnt, C0), C is C0 + 1, nb_setval(cnt, C),
    (   C >= 50 -> throw(sollimit) ; true ).

values([], []).
values([_ = V|Bs], [V|Vs]) :- values(Bs, Vs).

number_free([], _).
number_free(['$VAR'(N)|T], N) :- N1 is N + 1, number_free(T, N1).

answer([], []) :- write(true).
answer([N = _|Bs], [V|Vs]) :- format("~w = ", [N]), pt(V), rest(Bs, Vs).
rest([], []).
rest([N = _|Bs], [V|Vs]) :- format(", ~w = ", [N]), pt(V), rest(Bs, Vs).

pt('$VAR'(N)) :- integer(N), !, format("_~d", [N]).
pt(X) :- integer(X), !, write(X).
pt(X) :- X == [], !, write('[]').
pt(X) :- atom(X), !, patom(X).
pt([H|T]) :- !, write('['), pt(H), ptail(T).
pt(X) :- compound_name_arguments(X, F, As), patom(F), write('('), pargs(As), write(')').
ptail(T) :- T == [], !, write(']').
ptail([H|T]) :- !, write(','), pt(H), ptail(T).
ptail(T) :- write('|'), pt(T), write(']').
pargs([A]) :- !, pt(A).
pargs([A|As]) :- pt(A), write(','), pargs(As).

patom(A) :- atom_codes(A, Cs), ( plain(Cs) -> write(A) ; quoted(Cs) ).
plain(`[]`) :- !.
plain(`!`) :- !.
plain(`;`) :- !.
plain(`{}`) :- !.
plain([C|Cs]) :- code_type(C, lower), C < 128, !, alnums(Cs).
plain(Cs) :- Cs \== [], symbols(Cs).
alnums([]).
alnums([C|Cs]) :- C < 128, ( code_type(C, alnum) ; C == 0'_ ), !, alnums(Cs).
symbols([]).
symbols([C|Cs]) :- atom_codes('+-*/\\^<>=~:.?@#&$', Ss), memberchk(C, Ss), symbols(Cs).
quoted(Cs) :- write(''''), forall(member(C, Cs), qc(C)), write('''').
qc(39) :- !, write('\\''').
qc(92) :- !, write('\\\\').
qc(10) :- !, write('\\n').
qc(9) :- !, write('\\t').
qc(C) :- put_char(C).

:- initialization(main, main).
"""


def swipl_answers(cases, workdir):
    """SWI-Prolog's answer line for each SldCase: status then answers, tab-separated."""
    runner = os.path.join(workdir, "runner.pl")
    with open(runner, "w") as fh:
        fh.write(SWI_RUNNER.replace("qc(C) :- put_char(C).", "qc(C) :- put_code(C)."))
    data = os.path.join(workdir, "cases.pl")
    with open(data, "w") as fh:
        for k, c in enumerate(cases):
            fh.write(f"case({k}, {quote_pl(c.program)}, {quote_pl(c.goal)}).\n")
    out = subprocess.run(["swipl", runner, "--", data], capture_output=True, text=True, timeout=60 + 5 * len(cases))
    lines = {}
    for line in out.stdout.splitlines():
        k, _, rest = line.partition("\t")
        if k.isdigit():
            lines[int(k)] = rest
    return [lines.get(k, "<no answer from swipl: " + out.stderr.strip()[:200] + ">") for k in range(len(cases))]


def quote_pl(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def compare_sld(mine, theirs):
    m = mine.split("\t")
    t = theirs.split("\t")
    if m[0] == t[0] and m[0] in ("exhausted", "error", "solution_limit"):
        return None if m[1:] == t[1:] else "answers differ"
    limited = {"inference_limit", "solution_limit"}
    if m[0] in limited or t[0] in limited:
        n = min(len(m), len(t)) - 1
        return None if m[1:1 + n] == t[1:1 + n] else "answers differ before a limit"
    return f"status {m[0]} against {t[0]}"


# ---------------------------------------------------------------------------------------------------------------------
# The campaign
# ---------------------------------------------------------------------------------------------------------------------

def shrink(case, fails):
    """Greedy shrinking: take any smaller case that still fails, until none does."""
    progress = True
    while progress:
        progress = False
        for smaller in case.shrinks():
            if fails(smaller):
                case, progress = smaller, True
                break
    return case


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--iterations", type=int, default=1000)
    ap.add_argument("--driver", required=True)
    ap.add_argument("--no-sld", action="store_true", help="skip the SWI-Prolog comparison even when swipl exists")
    args = ap.parse_args()
    rng = random.Random(args.seed)
    driver = Driver(args.driver)
    counts = {"unify": 0, "datalog": 0, "prop": 0, "sld": 0}
    sld_cases = []
    have_swipl = shutil.which("swipl") is not None and not args.no_sld
    if not have_swipl and not args.no_sld:
        if required():  # the other comparisons need no oracle, so only this one fails the campaign
            print("fuzz/logic.py: swipl is not on the path; LOGICAL_REQUIRE_ORACLES is set: failing")
            sys.exit(1)
        print("fuzz/logic.py: swipl is not on the path; the SLD comparison is skipped")

    def report(k, case, why, fails):
        small = shrink(case, fails)
        print(f"DISAGREEMENT seed={args.seed} case={k}: {why}")
        print("  case:    " + case.line())
        print("  shrunk:  " + small.line())
        print("  driver:  " + driver.ask(small.line()))
        sys.exit(1)

    for k in range(args.iterations):
        roll = rng.random()
        if roll < 0.3:
            program, goal = gen_list_case(rng) if rng.random() < 0.6 else gen_datalog_like(rng)
            case = SldCase(program, goal)
            # The search paused every few inferences and resumed, its answers as terms, must say what it says at once.
            step = rng.choice([1, 2, 7, 50])
            if driver.ask(case.stepped_line(step)) != driver.ask(case.line()):
                report(k, case, f"sldx {step} differs from sld; sldx said {driver.ask(case.stepped_line(step))!r}",
                       lambda c: driver.ask(c.stepped_line(step)) != driver.ask(c.line()))
            counts["sld"] += 1
            if have_swipl:
                sld_cases.append((k, case))
            continue
        if roll < 0.5:
            case, key = gen_term_case(rng), "unify"
        elif roll < 0.75:
            case, key = gen_datalog(rng), "datalog"
        else:
            case, key = gen_prop(rng), "prop"
        counts[key] += 1
        got = driver.ask(case.line())
        why = case.check(got)
        if why is None and key == "datalog":
            # The model computed a few rounds at a time must be the same.
            rounds = rng.choice([1, 2, 3])
            stepped = driver.ask(case.line().replace("datalog ", f"datalog_rounds {rounds} ", 1))
            why = None if stepped == got else f"datalog_rounds {rounds} said {stepped!r}"
        if why is not None:
            report(k, case, f"{why}, driver said {got!r}", lambda c: c.check(driver.ask(c.line())) is not None)

    if sld_cases:
        with tempfile.TemporaryDirectory() as work:
            for start in range(0, len(sld_cases), 200):
                batch = sld_cases[start:start + 200]
                theirs = swipl_answers([c for _, c in batch], work)
                for (k, case), t in zip(batch, theirs):
                    mine = driver.ask(case.line())
                    why = compare_sld(mine, t)
                    if why is not None:
                        def fails(c):
                            return compare_sld(driver.ask(c.line()), swipl_answers([c], work)[0]) is not None
                        print(f"  swipl:   {t}")
                        report(k, case, f"{why}; driver {mine!r}", fails)
    print(f"fuzz/logic.py: seed {args.seed}: {args.iterations} cases agree "
          + ", ".join(f"{v} {k}" for k, v in counts.items()))


if __name__ == "__main__":
    main()

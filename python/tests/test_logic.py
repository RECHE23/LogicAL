"""logical.logic: Prolog programs and queries (control, arithmetic, budgets, errors, interrupts), unification, terms
as Python values, stratified Datalog against a naive fixpoint, propositional formulas against truth tables, and their
Tseitin CNF solved by logical.sat; every refusal a Python exception, never a crash. SWI-Prolog is compared where
`swipl` is on the PATH."""
import ast
import itertools
import os
import random
import shutil
import subprocess
import tempfile
import threading
import unittest

import logical
from logical import _logical, logic, sat
from logical.logic import Atom, Datalog, Formula, Program, Term, Var

FAMILY = """
parent(tom, bob).  parent(tom, liz).  parent(bob, ann).  parent(bob, pat).  parent(pat, jim).
grandparent(X, Z) :- parent(X, Y), parent(Y, Z).
ancestor(X, Y) :- parent(X, Y).
ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).
"""

LISTS = """
app([], L, L).
app([H|T], L, [H|R]) :- app(T, L, R).
nrev([], []).
nrev([H|T], R) :- nrev(T, RT), app(RT, [H], R).
len([], 0).
len([_|T], N) :- len(T, M), N is M + 1.
range(N, N, [N]) :- !.
range(I, N, [I|T]) :- I < N, J is I + 1, range(J, N, T).
count(0) :- !.
count(N) :- M is N - 1, count(M).
"""


class TestTerms(unittest.TestCase):
    def test_values(self):
        p = Program(LISTS)
        [answer] = p.query("X = f(1, -2, a, 'B c', [x, y], [], g(Y, Y), [h|T])")
        x = answer["X"]
        self.assertIsInstance(x, Term)
        self.assertEqual(x.functor, "f")
        one, minus_two, a, quoted, xs, empty, g, partial = x.args
        self.assertEqual((one, minus_two), (1, -2))
        self.assertIsInstance(a, Atom)
        self.assertEqual(a, "a")
        self.assertEqual(quoted, "B c")
        self.assertEqual(xs, [Atom("x"), Atom("y")])
        self.assertEqual(empty, [])
        self.assertEqual(g.args[0], g.args[1])
        self.assertIsInstance(g.args[0], Var)
        self.assertEqual(partial, Term(".", (Atom("h"), answer["T"])))
        self.assertEqual(x.arity, 8)
        self.assertEqual(repr(Atom("a")), "Atom('a')")
        self.assertEqual(repr(Var("X")), "Var('X')")
        self.assertIn("Term('f'", repr(x))
        self.assertEqual(len({Var("X"), Var("X"), Term("f", [1]), Term("f", (1,))}), 2)

    def test_to_prolog(self):
        value = Term("f", [Atom("A b"), [1, Var("X")], [], Term("g", []), "it's", -3])
        text = logic.to_prolog(value)
        self.assertEqual(text, "f('A b', [1, X], [], g, 'it\\'s', -3)")
        [answer] = Program().query(f"Y = {text}")
        self.assertEqual(answer["Y"].args[0], value.args[0])
        self.assertEqual(answer["Y"].args[1][0], 1)
        self.assertIsInstance(answer["Y"].args[1][1], Var)
        self.assertEqual(str(Term("+", [1, 2])), "+(1, 2)")
        with self.assertRaises(TypeError):
            logic.to_prolog(1.5)
        with self.assertRaises(TypeError):
            logic.to_prolog(True)

    def test_deep_terms_convert_without_recursion(self):
        p = Program(LISTS)
        [answer] = p.query("range(1, 100000, L)", max_inferences=None)
        self.assertEqual(answer["L"], list(range(1, 100001)))
        deep = "a"
        for _ in range(20000):
            deep = f"s({deep})"
        [answer] = p.query(f"X = {deep}")
        depth, t = 0, answer["X"]
        while isinstance(t, Term):
            t, depth = t.args[0], depth + 1
        self.assertEqual(depth, 20000)

    def test_deep_texts_read_on_a_small_stack(self):
        # The readers keep their nesting on the heap: 100 000 levels read on a thread of 512 KiB of stack.
        n = 100000
        term = "s(" * n + "a" + ")" * n
        nested = "(" * n + "a" + ")" * n  # Datalog has no function symbols: parentheses
        formula = "~(" * n + "a" + ")" * n
        results = {}

        def read():
            try:
                results["unify"] = logic.unify(f"X = {term}", f"Y = {term}") is not None
                p = Program()
                p.consult(f"deep({term}).")
                results["program"] = len(list(p.query(f"deep({term})"))) == 1
                d = Datalog()
                d.consult(f"deep({nested}).")
                results["datalog"] = len(d.query(f"deep({nested})")) == 1
                results["formula"] = Formula.parse(formula).equivalent(Formula.parse("a"))
            except BaseException as error:  # noqa: BLE001 - reported to the test's thread
                results["error"] = error

        previous = threading.stack_size(512 * 1024)
        try:
            thread = threading.Thread(target=read)
            thread.start()
            thread.join()
        finally:
            threading.stack_size(previous)
        self.assertNotIn("error", results, results.get("error"))
        self.assertEqual(results, {"unify": True, "program": True, "datalog": True, "formula": True})


class TestProgram(unittest.TestCase):
    def test_family(self):
        p = Program(FAMILY)
        self.assertEqual([a["Z"] for a in p.query("grandparent(tom, Z)")], ["ann", "pat"])
        self.assertEqual(sorted(a["Y"] for a in p.query("ancestor(tom, Y)")), ["ann", "bob", "jim", "liz", "pat"])
        self.assertEqual(list(p.query("parent(tom, bob)")), [{}])
        self.assertEqual(list(p.query("parent(bob, tom)")), [])
        self.assertEqual((p.clause_count, p.predicate_count), (8, 3))
        self.assertIn("8 clauses", repr(p))

    def test_lists_and_arithmetic(self):
        p = Program(LISTS)
        self.assertEqual(len(list(p.query("app(X, Y, [1, 2, 3])"))), 4)
        [answer] = p.query("nrev([1, 2, 3, 4], R)")
        self.assertEqual(answer["R"], [4, 3, 2, 1])
        [answer] = p.query("len([a, b, c], N), M is N * 7 - 1 // 2 + 10 mod 4")
        self.assertEqual((answer["N"], answer["M"]), (3, 3 * 7 - 0 + 2))
        self.assertEqual(list(p.query("X is max(3, -4) + abs(-2) + sign(-9) + min(1, 2)")), [{"X": 5}])

    def test_control(self):
        p = Program("""
            m(1). m(2). m(3).
            first(X) :- m(X), !.
            neg(X) :- m(X), \\+ X = 2.
            ite(X, Y) :- ( X > 1 -> Y = big ; Y = small ).
            alt(X) :- ( X = a ; X = b ).
        """)
        self.assertEqual(list(p.query("first(X)")), [{"X": 1}])
        self.assertEqual([a["X"] for a in p.query("neg(X)")], [1, 3])
        self.assertEqual([a["Y"] for a in p.query("ite(2, Y)")], ["big"])
        self.assertEqual([a["Y"] for a in p.query("ite(0, Y)")], ["small"])
        self.assertEqual([a["X"] for a in p.query("alt(X)")], ["a", "b"])
        self.assertEqual(len(list(p.query("G = m(X), call(G)"))), 3)
        [answer] = p.query("(G = !, G, fail ; true)")  # call/1's cut is local: the second branch runs
        self.assertIsInstance(answer["G"], Var)
        self.assertEqual(list(p.query("X == Y")), [])
        self.assertEqual(len(list(p.query("var(X), atom(a), integer(3), compound(f(x)), atomic(1)"))), 1)

    def test_limits_and_status(self):
        p = Program(LISTS)
        q = p.query("app(X, Y, [1, 2, 3])", limit=2)
        self.assertEqual(q.status, "running")
        self.assertEqual(len(list(q)), 2)
        self.assertEqual(q.status, "solution_limit")
        r = p.solve_all("count(1000000)", max_inferences=1000)
        self.assertEqual((r.status, len(r)), ("inference_limit", 0))
        self.assertFalse(r)
        r = p.solve_all("count(300000)", max_inferences=None)
        self.assertEqual(r.status, "exhausted")
        self.assertEqual(r.answers, [{}])
        self.assertGreater(r.inferences, 300000)
        q = p.query("count(300000)", max_inferences=None)
        self.assertEqual(list(q), [{}])
        self.assertEqual(q._native.state()[0], "exhausted")  # search completed
        self.assertGreater(q._native.state()[1], 300000)  # inferences exceeded the count
        self.assertIn("exhausted", repr(p.solve_all("app([], [], X)")))

    def test_runs_replay_the_answers_given(self):
        p = Program(LISTS + "deep(X) :- count(200000), member2(X, [a, b, c]).\nmember2(X, [X|_]).\n"
                    "member2(X, [_|T]) :- member2(X, T).\n")
        self.assertEqual([a["X"] for a in p.query("deep(X) ; count(300000), X = d", max_inferences=None)],
                         ["a", "b", "c", "d"])

    def test_errors(self):
        p = Program(LISTS)
        q = p.query("X is Y + 1")
        with self.assertRaises(logic.PrologError):
            list(q)
        self.assertEqual(q.status, "error")
        self.assertTrue(q.message)
        r = p.solve_all("undefined_predicate(1)")
        self.assertEqual(r.status, "error")
        r = p.solve_all("X is 9223372036854775807 + 1")
        self.assertEqual(r.status, "error")
        for bad, error in ((lambda: p.consult("foo(."), logic.ParseError), (lambda: p.query("foo("), logic.ParseError),
                           (lambda: p.consult(3), TypeError), (lambda: p.query(None), TypeError),
                           (lambda: p.consult("X :- true."), ValueError), (lambda: p.consult("3."), ValueError),
                           (lambda: p.query("true", limit=-1), ValueError),
                           (lambda: p.query("true", max_inferences="x"), TypeError)):
            with self.assertRaises(error):
                bad()
        self.assertEqual(p.clause_count, 10)  # the failed consults left it unchanged

    def test_parse_error_position(self):
        with self.assertRaises(logic.ParseError) as caught:
            Program("a.\nb :- c(.\n")
        self.assertEqual(caught.exception.line, 2)
        self.assertEqual(caught.exception.lineno, 2)
        self.assertGreater(caught.exception.column, 1)
        self.assertIsInstance(caught.exception, SyntaxError)

    def test_parse_error_on_non_ascii(self):
        # The parser quotes the first byte of a multi-byte character: still a ParseError, with its position.
        for build in (Program, Datalog):
            with self.assertRaises(logic.ParseError) as caught:
                build("p(a) \u00e9 q.")
            self.assertEqual((caught.exception.line, caught.exception.column), (1, 6))
            self.assertIn("\\xc3", str(caught.exception))

    def test_stored_queries(self):
        p = Program("a(1). a(2).\n?- a(X).\n")
        self.assertEqual(p.queries, ["a(X)"])

    def test_occurs_check(self):
        p = Program()
        self.assertEqual(list(p.query("X = f(X)")), [])
        [answer] = p.query("X = f(X)", occurs_check=False)
        self.assertEqual(answer["X"], Term("f", (Atom("..."),)))  # the writer marks where the cycle closes

    def test_consult_during_a_query(self):
        p = Program("a(1). a(2).")
        q = p.query("a(X)")
        self.assertEqual(next(q), {"X": 1})
        p.consult("a(3).")
        self.assertEqual(list(q), [{"X": 2}])  # the query keeps the version it started with
        self.assertEqual(len(list(p.query("a(X)"))), 3)

    def test_interrupt(self):
        p = Program(LISTS)
        timer = threading.Timer(0.3, p.interrupt)
        timer.start()
        q = p.query("count(1000000000000)", max_inferences=None)
        self.assertEqual(list(q), [])
        timer.join()
        self.assertTrue(q.interrupted)
        self.assertEqual(q.status, "inference_limit")
        self.assertEqual(list(p.query("count(3)")), [{}])  # a new query starts uninterrupted

    def test_threads(self):
        p = Program(LISTS)
        expected = list(p.query("nrev([1,2,3,4,5,6,7,8,9,10], R)"))
        found = []

        def work():
            for _ in range(50):
                found.append(list(p.query("nrev([1,2,3,4,5,6,7,8,9,10], R)")))

        threads = [threading.Thread(target=work) for _ in range(6)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(found, [expected] * 300)

    def test_native_errors(self):
        with self.assertRaises(TypeError):
            _logical.LogicQuery(object(), "true", None, None, True)
        with self.assertRaises(TypeError):
            _logical.LogicProgram()
        with self.assertRaises(TypeError):
            _logical.logic_set_types(1, 2, 3, 4)
        q = _logical.LogicQuery(_logical.logic_program(), "true", None, None, True)
        with self.assertRaises(ValueError):
            q.take(-1)
        with self.assertRaises(TypeError):
            q.__init__(_logical.logic_program(), "true", None, None, True)


class TestUnify(unittest.TestCase):
    def test_cases(self):
        self.assertEqual(logic.unify("f(X, b)", "f(a, Y)"), {"X": "a", "Y": "b"})
        self.assertIsNone(logic.unify("f(X)", "g(X)"))
        self.assertIsNone(logic.unify("X", "f(X)"))
        self.assertEqual(logic.unify("f(X, Y)", "f(Y, a)"), {"X": "a", "Y": "a"})
        self.assertEqual(logic.unify("[H|T]", "[1, 2, 3]"), {"H": 1, "T": [2, 3]})
        same = logic.unify("X", "Y")
        self.assertEqual(same["X"], same["Y"])
        self.assertIsInstance(same["X"], Var)
        self.assertEqual(logic.unify(Term("f", [Var("X")]), Term("f", [1])), {"X": 1})
        with self.assertRaises(ValueError):  # the unifier exists but is cyclic: no substitution writes it
            logic.unify("X", "f(X)", occurs_check=False)

    def test_errors(self):
        with self.assertRaises(logic.ParseError):
            logic.unify("f(", "a")
        with self.assertRaises(TypeError):
            logic.unify(1.5, "a")


def naive_closure(edges):
    path = set(edges)
    while True:
        extra = {(a, d) for a, b in path for c, d in edges if b == c} - path
        if not extra:
            return path
        path |= extra


class TestDatalog(unittest.TestCase):
    def test_transitive_closure(self):
        rng = random.Random(3)
        for _ in range(40):
            edges = {(rng.randrange(8), rng.randrange(8)) for _ in range(rng.randint(0, 20))}
            facts = "".join(f"edge({a}, {b}). " for a, b in sorted(edges))
            d = Datalog(facts + "path(X, Y) :- edge(X, Y). path(X, Y) :- edge(X, Z), path(Z, Y).")
            self.assertEqual(set(d.facts("path", 2)), naive_closure(edges))
            self.assertEqual(d.query("path(0, X)"), sorted((b,) for a, b in naive_closure(edges) if a == 0))

    def test_negation_and_comparisons(self):
        d = Datalog("""
            node(a). node(b). node(c). edge(a, b).
            reach(X) :- edge(a, X).
            unreached(X) :- node(X), \\+ reach(X), X \\= a.
            small(N) :- num(N), N < 3.
            num(1). num(2). num(5).
            ?- unreached(X).
        """)
        self.assertEqual(d.query("unreached(X)"), [("c",)])
        self.assertEqual(d.run(0), [("c",)])
        self.assertEqual(d.query("small(N)"), [(1,), (2,)])
        self.assertEqual(d.strata, 2)
        self.assertGreater(d.fact_count, 5)
        self.assertIn("facts", repr(d))
        d.consult("edge(b, c).")
        self.assertEqual(d.query("unreached(X)"), [("c",)])

    def test_errors(self):
        for source, error in (("p(X) :- \\+ p(X), q(X). q(1).", ValueError), ("p(f(x)).", ValueError),
                              ("p(X) :- q(Y).", ValueError), ("p(X).", ValueError), ("p(.", logic.ParseError)):
            with self.assertRaises(error):
                Datalog(source).query("p(X)")
        d = Datalog("q(1).")
        with self.assertRaises(ValueError):
            d.consult("p(X) :- q(Y).")
        self.assertEqual(d.query("q(X)"), [(1,)])
        with self.assertRaises(IndexError):
            d.run(0)
        with self.assertRaises(TypeError):
            d.query(5)

    def test_arithmetic(self):
        d = Datalog("""
            n(1). n(2). n(3).
            sq(X, Y) :- n(X), Y is X * X.
            even(X) :- n(X), X mod 2 =:= 0.
            close(X, Y) :- n(X), n(Y), abs(X - Y) =< 1, X < Y.
            big(X) :- n(X), X + 1 > 3.
        """)
        self.assertEqual(d.facts("sq", 2), [(1, 1), (2, 4), (3, 9)])
        self.assertEqual(d.facts("even", 1), [(2,)])
        self.assertEqual(d.facts("close", 2), [(1, 2), (2, 3)])
        self.assertEqual(d.facts("big", 1), [(3,)])
        self.assertEqual(d.query("n(X), X is min(3, 2)"), [(2,)])
        self.assertEqual(d.query("2 is 7 // 3"), [()])
        for source in ("p(X) :- X is 9223372036854775807 + 1.", "p(X) :- X is 1 // 0.", "p(X) :- X is 1 mod 0.",
                       "p(X) :- q(Y), X is Y + 1. q(a).", "p(X) :- q(Y), X is Z + 1. q(1)."):
            with self.assertRaises(ValueError, msg=source):
                Datalog(source).query("p(X)")

    def test_aggregates(self):
        d = Datalog("""
            node(a). node(b). node(c).
            edge(a, 1). edge(a, 2). edge(b, 3).
            degree(X, N) :- node(X), aggregate_all(count, edge(X, _), N).
            total(S) :- aggregate_all(sum(Y), edge(_, Y), S).
            peak(X, M) :- node(X), aggregate_all(max(Y), edge(X, Y), M).
            low(X, M) :- node(X), aggregate_all(min(Y), edge(X, Y), M).
        """)
        self.assertEqual(d.facts("degree", 2), [("a", 2), ("b", 1), ("c", 0)])
        self.assertEqual(d.facts("total", 1), [(6,)])
        self.assertEqual(d.facts("peak", 2), [("a", 2), ("b", 3)])  # no row for c: max of an empty group fails
        self.assertEqual(d.facts("low", 2), [("a", 1), ("b", 3)])
        self.assertEqual(d.query("aggregate_all(count, edge(a, _), N)"), [(2,)])
        self.assertEqual(d.query("node(X), aggregate_all(count, edge(X, Y), N)"), [("a", 2), ("b", 1), ("c", 0)])
        for source in ("p(N) :- aggregate_all(sum(X), q(X), N). q(a).",
                       "p(X, N) :- q(X), aggregate_all(count, p(X, _), N). q(1).",
                       "p(N) :- aggregate_all(count, (q(X), \\+ r(X)), N). q(1). r(1).",
                       "p(N) :- aggregate_all(foo, q(_), N). q(1)."):
            with self.assertRaises(ValueError, msg=source):
                Datalog(source).query("p(X)")


class TestFormula(unittest.TestCase):
    TEXTS = ["a & b", "a | !b", "(a -> b) & a", "a <-> b", "a ^ b ^ c", "!(a & b) <-> (!a | !b)", "true", "false",
             "a & !a", "(p => q) => (!q => !p)", "x1 && x2 || ~x3 \\/ x4 /\\ 1"]

    class B:
        """A truth value with the formula's connectives as Python operators of the same precedence order."""

        def __init__(self, v):
            self.v = bool(v)

        def __invert__(self):
            return TestFormula.B(not self.v)

        def __and__(self, o):
            return TestFormula.B(self.v and o.v)

        def __or__(self, o):
            return TestFormula.B(self.v or o.v)

        def __xor__(self, o):
            return TestFormula.B(self.v != o.v)

        def __le__(self, o):  # implication
            return TestFormula.B(not self.v or o.v)

        def __eq__(self, o):  # equivalence
            return TestFormula.B(self.v == o.v)

    def python_value(self, text, names, bits):
        expr = text
        for old, new in (("<->", "=="), ("<=>", "=="), ("=>", "<="), ("->", "<="), ("&&", "&"), ("||", "|"),
                         ("\\/", "|"), ("/\\", "&"), ("!", "~"), ("true", "T"), ("false", "F"), (" 1", " T")):
            expr = expr.replace(old, new)
        env = {n: TestFormula.B(bits[i]) for i, n in enumerate(names)}
        env["T"], env["F"] = TestFormula.B(True), TestFormula.B(False)
        return eval(expr, {}, env).v  # noqa: S307 - a test's own formulas

    def test_parse_and_inspect(self):
        f = Formula.parse("(a -> b) & a")
        self.assertEqual(f.variables, ["a", "b"])
        self.assertEqual(f.truth_table(), [False, False, False, True])
        self.assertEqual(f.model_count(), 1)
        self.assertTrue(f.satisfiable())
        self.assertFalse(f.tautology())
        self.assertTrue(f.evaluate({"a": True, "b": True}))
        self.assertFalse(f.evaluate([True, False]))
        self.assertEqual(str(f), "(a -> b) & a")
        self.assertEqual(Formula.parse(str(f)), f)
        self.assertEqual(hash(Formula.parse("a & b")), hash(Formula.parse("a&b")))
        self.assertGreater(f.size, 3)
        self.assertIn("Formula.parse", repr(f))

    def test_operators(self):
        a, b = Formula.var("a"), Formula.var("b")
        self.assertTrue((((a >> b) & a) >> b).tautology())
        self.assertTrue((~(a & b)).equivalent(~a | ~b))
        self.assertTrue((a ^ b).equivalent(~a.iff(b)))
        self.assertTrue(a.implies(b).equivalent(~a | b))
        self.assertTrue((a | Formula.constant(True)).tautology())
        self.assertFalse(Formula.constant(False).satisfiable())
        with self.assertRaises(TypeError):
            a & "b"
        with self.assertRaises(TypeError):
            a.implies("b")
        with self.assertRaises(TypeError):
            Formula("a")

    def test_against_python(self):
        for text in self.TEXTS:
            f = Formula.parse(text)
            names = f.variables
            table = [self.python_value(text, names, [bool(k >> i & 1) for i in range(len(names))])
                     for k in range(1 << len(names))]
            self.assertEqual(f.truth_table(), table, text)
            self.assertEqual(f.model_count(), sum(table))
            self.assertTrue(f.nnf().equivalent(f))
            self.assertTrue(f.simplify().equivalent(f))
            cnf = f.to_cnf()
            for k in range(1 << len(names)):
                true = {i + 1 for i in range(len(names)) if k >> i & 1}
                holds = all(any((lit > 0) == (abs(lit) in true) for lit in c) for c in cnf.clauses)
                self.assertEqual(holds, table[k], text)

    def test_tseitin_with_logical_sat(self):
        rng = random.Random(9)
        ops = ["&", "|", "->", "<->", "^"]
        for _ in range(200):
            names = [f"v{i}" for i in range(rng.randint(1, 6))]

            def build(depth):
                if depth == 0 or rng.random() < 0.3:
                    return rng.choice(names + ["!" + rng.choice(names)])
                return f"({build(depth - 1)} {rng.choice(ops)} {build(depth - 1)})"

            f = Formula.parse(build(4))
            cnf = f.tseitin()
            self.assertEqual(cnf.variables, f.variables)
            with sat.Solver(bootstrap_with=cnf) as s:
                self.assertEqual(s.solve(), f.satisfiable())
                table = f.truth_table()
                for k in range(len(table)):  # each assignment of the formula's variables, extended or not
                    assumptions = [i + 1 if k >> i & 1 else -(i + 1) for i in range(len(f.variables))]
                    self.assertEqual(s.solve(assumptions=assumptions), table[k])
            self.assertEqual(cnf.nv, cnf.num_vars)
            self.assertTrue(cnf.to_dimacs().startswith("p cnf"))
            self.assertEqual(len(list(cnf)), len(cnf))

    def test_errors(self):
        for text in ("a &", "(a", "a b", "", "a & & b"):
            with self.assertRaises(logic.ParseError):
                Formula.parse(text)
        many = " & ".join(f"x{i}" for i in range(25))
        with self.assertRaises(ValueError):
            Formula.parse(many).truth_table()
        with self.assertRaises(ValueError):
            Formula.parse(" ^ ".join(f"x{i}" for i in range(16))).to_cnf(max_clauses=10)
        with self.assertRaises(ValueError):
            Formula.parse("a & b").evaluate([True])
        with self.assertRaises(KeyError):
            Formula.parse("a & b").evaluate({"a": True})
        with self.assertRaises(TypeError):
            Formula.parse(3)


@unittest.skipUnless(shutil.which("swipl"), "SWI-Prolog is not on the PATH")
class TestAgainstSWIProlog(unittest.TestCase):
    def test_answer_counts(self):
        program = FAMILY + LISTS
        goals = ["ancestor(tom, Y)", "app(X, Y, [1, 2, 3, 4])", "nrev([1, 2, 3], R)", "grandparent(X, Y)"]
        for goal in goals:
            with tempfile.TemporaryDirectory() as folder:
                path = os.path.join(folder, "program.pl")
                with open(path, "w", encoding="utf-8") as file:
                    file.write(program)
                count = f"findall(x, ({goal}), L), length(L, N), write(N)"
                done = subprocess.run(["swipl", "-q", "-g", count, "-t", "halt", path],
                                      capture_output=True, text=True, check=False)
            self.assertEqual(int(done.stdout.strip()), len(list(Program(program).query(goal))), goal)


class TestSurface(unittest.TestCase):
    def test_public_names_and_stub(self):
        for name in logic.__all__:
            self.assertTrue(hasattr(logic, name), name)
        self.assertIs(logical.logic, logic)
        with open(os.path.join(os.path.dirname(logic.__file__), "logic.pyi"), encoding="utf-8") as f:
            stub = ast.parse(f.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        self.assertTrue(set(logic.__all__) <= declared)
        for cls in ("Program", "Datalog", "Formula", "Query", "CNF"):
            node = next(n for n in stub.body if isinstance(n, ast.ClassDef) and n.name == cls)
            stub_methods = {f.name for f in node.body if isinstance(f, ast.FunctionDef) and not f.name.startswith("_")}
            stub_methods |= {f.target.id for f in node.body if isinstance(f, ast.AnnAssign)}
            runtime = {n for n in dir(getattr(logic, cls)) if not n.startswith("_")}
            self.assertEqual(stub_methods, runtime, cls)

    def test_docstring_example(self):
        p = Program("parent(tom, bob).  parent(bob, ann).  parent(bob, pat).\n"
                    "grandparent(X, Z) :- parent(X, Y), parent(Y, Z).")
        self.assertEqual([a["Z"] for a in p.query("grandparent(tom, Z)")], [Atom("ann"), Atom("pat")])
        self.assertEqual(logic.unify("f(X, b)", "f(a, Y)"), {"X": Atom("a"), "Y": Atom("b")})
        d = Datalog("edge(1, 2). edge(2, 3). path(X, Y) :- edge(X, Y). path(X, Y) :- edge(X, Z), path(Z, Y).")
        self.assertEqual(d.query("path(1, X)"), [(2,), (3,)])
        f = Formula.parse("(a -> b) & a")
        self.assertEqual((f.tautology(), f.satisfiable()), (False, True))


if __name__ == "__main__":
    unittest.main()

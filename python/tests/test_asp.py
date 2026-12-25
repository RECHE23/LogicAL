"""logical.asp: enumeration, optimisation, errors, interruption and clingo agreement on random propositional
programs."""
import _thread
import ast
import os
import random
import threading
import time
import unittest

import logical
from logical import asp

try:
    import clingo
except ImportError:  # pragma: no cover - optional oracle
    clingo = None


def _queen_program(n):
    return f"""
n(1..{n}).
1 {{ q(R,C) : n(C) }} 1 :- n(R).
:- q(R,C), q(R2,C), R < R2.
:- q(R,C), q(R2,C2), R < R2, C - R == C2 - R2.
:- q(R,C), q(R2,C2), R < R2, C + R == C2 + R2.
#minimize {{ C@1,R : q(R,C) }}.
#show q/2.
"""


class TestEnumeration(unittest.TestCase):
    def test_basic_cases(self):
        self.assertEqual(asp.answer_sets("a."), [frozenset({"a"})])
        self.assertEqual(asp.answer_sets("a. :- a."), [])
        self.assertEqual(set(asp.answer_sets("a :- not b. b :- not a.")), {frozenset({"a"}), frozenset({"b"})})

    def test_show_choice_and_aggregates(self):
        self.assertEqual(asp.answer_sets("a. b. #show a/0."), [frozenset({"a"})])
        self.assertEqual(set(asp.answer_sets("{a; b}. :- a, b.")), {frozenset(), frozenset({"a"}), frozenset({"b"})})
        models = asp.answer_sets("""
            val(1..3).
            {pick(X)} :- val(X).
            ok :- #sum{X : pick(X)} >= 4.
            #show pick/1.
            #show ok/0.
        """)
        self.assertEqual(len(models), 8)
        self.assertTrue(any("ok" in answer for answer in models))
        self.assertTrue(any("ok" not in answer for answer in models))

    def test_limit_and_mode_errors(self):
        s = asp.Solver("a :- not b. b :- not a.")
        self.assertEqual(len(list(s.answer_sets(limit=1))), 1)
        with self.assertRaises(RuntimeError):
            s.optimum()
        with self.assertRaises(ValueError):
            list(asp.Solver("a.").answer_sets(limit=-1))


class TestOptimisation(unittest.TestCase):
    def test_two_priorities_both_strategies(self):
        text = """
            1 {a; b} 1.
            #minimize { 1@2,a; 2@2,b; 3@1,a; 1@1,b }.
            #show a/0.
            #show b/0.
        """
        linear = asp.optimum(text, strategy="linear")
        guided = asp.optimum(text, strategy="core_guided")
        raced = asp.optimum(text, strategy="race")
        self.assertIsNotNone(linear)
        self.assertIsNotNone(guided)
        self.assertIsNotNone(raced)
        self.assertEqual(linear.costs, raced.costs)
        self.assertTrue(raced.optimal)
        self.assertTrue(linear.answer in (frozenset({"a"}), frozenset({"b"})))
        self.assertEqual(linear.costs, guided.costs)
        self.assertEqual(linear.priorities, guided.priorities)
        self.assertEqual(len(linear.priorities), 2)
        self.assertTrue(linear.optimal)
        self.assertTrue(guided.optimal)

    def test_unknown_can_return_non_optimal_best(self):
        text = _queen_program(7)
        best = None
        for budget in (1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048):
            trial = asp.Solver(text).optimum(max_conflicts=budget)
            if trial is not None and not trial.optimal:
                best = trial
                break
        self.assertIsNotNone(best)
        self.assertFalse(best.optimal)
        self.assertTrue(best.answer)

    def test_optimise_once_and_mode_error(self):
        s = asp.Solver("1 {a; b} 1. #minimize { 1@1,a; 2@1,b }.")
        self.assertIsNotNone(s.optimum())
        with self.assertRaises(RuntimeError):
            s.optimum()
        with self.assertRaises(RuntimeError):
            list(s.answer_sets())


class TestErrors(unittest.TestCase):
    def test_parse_error_with_position(self):
        with self.assertRaises(asp.ParseError) as caught:
            asp.Solver("a.\n:- .\n")
        self.assertIsInstance(caught.exception, SyntaxError)
        self.assertEqual(caught.exception.line, 2)
        self.assertEqual(caught.exception.lineno, 2)
        self.assertGreater(caught.exception.column, 1)

    def test_parse_error_on_non_ascii(self):
        with self.assertRaises(asp.ParseError) as caught:
            asp.Solver("p(a) \u20ac q.")
        self.assertEqual((caught.exception.line, caught.exception.column), (1, 6))
        self.assertIn("\\xe2", str(caught.exception))

    def test_grounding_and_semantic_errors(self):
        with self.assertRaises(ValueError):
            asp.Solver("p(X).")
        with self.assertRaises(asp.GroundingError):
            asp.Solver("n(1..20).", max_size=10)


@unittest.skipIf(clingo is None, "clingo is not installed")
class TestAgainstClingo(unittest.TestCase):
    @staticmethod
    def _models_by_clingo(text):
        control = clingo.Control(["0"])
        control.add("base", [], text)
        control.ground([("base", [])])
        models = set()
        with control.solve(yield_=True) as run:
            for model in run:
                models.add(frozenset(str(symbol) for symbol in model.symbols(shown=True)))
        return models

    @staticmethod
    def _random_program(rng):
        atoms = ["a", "b", "c"]
        lines = [f"{{{a}}}." for a in atoms]

        def literal():
            atom = rng.choice(atoms)
            return f"not {atom}" if rng.random() < 0.4 else atom

        for _ in range(rng.randint(3, 6)):
            body = ", ".join(literal() for _ in range(rng.randint(0, 3)))
            if rng.random() < 0.35:
                lines.append(f":- {body if body else rng.choice(atoms)}.")
            else:
                head = rng.choice(atoms)
                lines.append(f"{head} :- {body}." if body else f"{head}.")
        lines += [f"#show {a}/0." for a in atoms]
        return "\n".join(lines)

    def test_random_programs_match_clingo(self):
        rng = random.Random(21)
        for _ in range(10):
            text = self._random_program(rng)
            ours = set(asp.answer_sets(text))
            oracle = self._models_by_clingo(text)
            self.assertEqual(ours, oracle, text)


_PIGEONS = """
    pigeon(1..11).
    hole(1..10).
    1 { in(P,H) : hole(H) } 1 :- pigeon(P).
    :- in(P,H), in(P2,H), P < P2.
    #show in/2.
"""


class TestStatusAndBudget(unittest.TestCase):
    def test_status_tells_exhausted_from_unknown(self):
        s = asp.Solver("{a}.")
        self.assertIsNone(s.status)
        self.assertEqual(len(list(s.answer_sets())), 2)
        self.assertEqual(s.status, "unsatisfiable")
        hard = asp.Solver(_PIGEONS)
        self.assertEqual(list(hard.answer_sets(max_conflicts=50)), [])
        self.assertEqual(hard.status, "unknown")
        self.assertEqual(list(hard.answer_sets(max_conflicts=0)), [])
        self.assertEqual(hard.status, "unknown")

    def test_budget_resumes(self):
        s = asp.Solver(_queen_program(6))
        found = []
        while s.status != "unsatisfiable":
            found.extend(s.answer_sets(max_conflicts=3))
        self.assertEqual(len(found), 4)

    def test_helpers_raise_budget_exhausted(self):
        self.assertIs(asp.BudgetExhausted, logical.sat.BudgetExhausted)
        with self.assertRaises(asp.BudgetExhausted):
            asp.answer_sets(_PIGEONS, max_conflicts=50)
        with self.assertRaises(asp.BudgetExhausted):
            asp.optimum(_PIGEONS + "#minimize { 1,P,H : in(P,H) }.", max_conflicts=50)
        self.assertIsNone(asp.optimum("a. :- a."))
        self.assertEqual(asp.answer_sets("a. :- a.", max_conflicts=5), [])

    def test_optimum_status(self):
        s = asp.Solver("a. :- a.")
        self.assertIsNone(s.optimum())
        self.assertEqual(s.status, "unsatisfiable")
        s = asp.Solver("{a}. #minimize { 1 : a }.")
        self.assertIsNotNone(s.optimum(strategy="core_guided"))
        self.assertEqual(s.status, "satisfiable")

    def test_race(self):
        s = asp.Solver("{a}. #minimize { 1 : a }.")
        best = s.optimum(strategy="race")
        self.assertEqual(best.answer, frozenset())
        self.assertEqual(best.costs, (0,))
        self.assertEqual(s.status, "satisfiable")
        self.assertGreaterEqual(s.stats.answers, 1)
        self.assertIsNone(asp.optimum("a. :- a. #minimize { 1 : a }.", strategy="race"))
        with self.assertRaises(asp.BudgetExhausted):
            asp.optimum(_PIGEONS + "#minimize { 1,P,H : in(P,H) }.", strategy="race", max_conflicts=50)
        with self.assertRaises(ValueError):
            asp.optimum("a.", strategy="portfolio")
        with self.assertRaises(ValueError):
            asp.Solver("a.")._native.minimise(3, None)

    def test_refused_arguments_leave_the_solver_unused(self):
        s = asp.Solver("1 {a;b} 1. #minimize {1,a:a;2,b:b}.")
        with self.assertRaises(ValueError):
            s.optimum(strategy="lineer")
        with self.assertRaises(ValueError):
            s.optimum(max_conflicts=-2)
        self.assertEqual(s.optimum(strategy="linear").costs, (1,))
        s = asp.Solver("{a}.")
        with self.assertRaises(ValueError):
            list(s.answer_sets(limit=-3))
        self.assertEqual(s.optimum().answer, frozenset())

    def test_many_answer_sets(self):
        atoms = ";".join(f"a{k}" for k in range(12))
        self.assertEqual(len(asp.answer_sets("{" + atoms + "}.")), 4096)


class TestInterruptAndSurface(unittest.TestCase):
    def _interrupt_soon(self, solver):
        timer = threading.Timer(0.2, solver.interrupt)
        timer.start()
        return timer

    def test_interrupt_enumeration(self):
        s = asp.Solver(_PIGEONS)
        timer = self._interrupt_soon(s)
        start = time.monotonic()
        try:
            self.assertEqual(list(s.answer_sets()), [])
        finally:
            timer.cancel()
        self.assertLess(time.monotonic() - start, 5)
        self.assertEqual(s.status, "unknown")
        self.assertEqual(list(s.answer_sets()), [])  # stays interrupted
        before = s.stats.conflicts
        s.clear_interrupt()
        self.assertEqual(list(s.answer_sets(max_conflicts=100)), [])
        self.assertGreaterEqual(s.stats.conflicts - before, 100)

    def test_interrupt_small_program(self):
        # Below the size from which every search releases the GIL: the steps after the first release it.
        s = asp.Solver("1 { in(P,H) : H=1..10 } 1 :- P=1..11. :- H=1..10, #count{ P : in(P,H) } >= 2.")
        timer = self._interrupt_soon(s)
        start = time.monotonic()
        try:
            self.assertEqual(list(s.answer_sets(limit=1)), [])
        finally:
            timer.cancel()
        self.assertLess(time.monotonic() - start, 1.0)
        self.assertEqual(s.status, "unknown")

    def test_interrupt_optimisation(self):
        for strategy in ("linear", "core_guided", "race"):
            s = asp.Solver(_PIGEONS + "#minimize { 1,P,H : in(P,H) }.")
            timer = self._interrupt_soon(s)
            start = time.monotonic()
            try:
                self.assertIsNone(s.optimum(strategy=strategy))
            finally:
                timer.cancel()
            self.assertLess(time.monotonic() - start, 5)
            self.assertEqual(s.status, "unknown")

    def test_interrupt_before_optimisation(self):
        s = asp.Solver(_PIGEONS + "#minimize { 1,P,H : in(P,H) }.")
        s.interrupt()
        self.assertIsNone(s.optimum())
        self.assertEqual(s.status, "unknown")

    def test_ctrl_c_stops_optimisation(self):
        timer = threading.Timer(0.2, _thread.interrupt_main)
        start = time.monotonic()
        timer.start()
        try:
            with self.assertRaises(KeyboardInterrupt):
                asp.optimum(_PIGEONS + "#minimize { 1,P,H : in(P,H) }.")
        finally:
            timer.cancel()
        self.assertLess(time.monotonic() - start, 5)

    def test_ctrl_c_stops_solving(self):
        text = """
            pigeon(1..11).
            hole(1..10).
            1 { in(P,H) : hole(H) } 1 :- pigeon(P).
            :- in(P,H), in(P2,H), P < P2.
            #show in/2.
        """
        timer = threading.Timer(0.2, _thread.interrupt_main)
        start = time.monotonic()
        timer.start()
        try:
            with self.assertRaises(KeyboardInterrupt):
                asp.answer_sets(text)
        finally:
            timer.cancel()
        self.assertLess(time.monotonic() - start, 5)

    def test_public_names_and_stub(self):
        for name in asp.__all__:
            self.assertTrue(hasattr(asp, name), name)
        self.assertIs(logical.asp, asp)
        self.assertTrue({"asp", "sat", "get_include"} <= set(dir(logical)))
        here = os.path.dirname(asp.__file__)
        with open(os.path.join(here, "asp.pyi"), encoding="utf-8") as file:
            stub = ast.parse(file.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        declared |= {alias.asname or alias.name for node in stub.body if isinstance(node, ast.ImportFrom)
                     for alias in node.names}
        self.assertTrue(set(asp.__all__) <= declared)

    def test_docstring_example(self):
        s = asp.Solver("a :- not b. b :- not a.")
        self.assertEqual(set(s.answer_sets()), {frozenset({"a"}), frozenset({"b"})})
        self.assertEqual(set(asp.answer_sets("1 {p; q} 1.")), {frozenset({"p"}), frozenset({"q"})})


if __name__ == "__main__":
    unittest.main()

"""logical.sat: the solver (answers, models, cores, budgets, interrupts, proofs, incremental use), DIMACS, the
cardinality encodings and the generators; every refusal a Python exception, never a crash; and, where PySAT is
importable, the same answers as its MiniSat and CaDiCaL with the same calls."""
import ast
import itertools
import os
import random
import sys
import sysconfig
import threading
import time
import unittest

import logical
import logical.graph
from logical import _logical, sat
from logical.sat import Solver

try:
    from pysat.solvers import Cadical153, Minisat22
except ImportError:  # pragma: no cover - the oracle is optional
    Cadical153 = Minisat22 = None

try:
    import numpy as np
except ImportError:  # pragma: no cover
    np = None


def satisfies(model, clauses):
    """Whether the model (signed literals) makes every clause true."""
    true = set(model)
    return all(any(lit in true for lit in clause) for clause in clauses)


def brute_force(num_vars, clauses, assumptions=()):
    """Whether some assignment satisfies the clauses and the assumptions."""
    for bits in itertools.product((False, True), repeat=num_vars):
        model = [v + 1 if bits[v] else -(v + 1) for v in range(num_vars)]
        if satisfies(model, clauses) and all(a in model for a in assumptions):
            return True
    return False


def random_formula(rng, n, m, kmax=3):
    clauses = []
    for _ in range(m):
        k = rng.randint(1, min(kmax, n))
        clauses.append([v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), k)])
    return clauses


class TestSolverBasics(unittest.TestCase):
    def test_satisfiable(self):
        with Solver(bootstrap_with=[[1, 2], [-1, 2], [-2, 3]]) as s:
            self.assertIs(s.solve(), True)
            self.assertIs(s.status, True)
            model = s.model()
            self.assertEqual(len(model), 3)
            self.assertTrue(satisfies(model, [[1, 2], [-1, 2], [-2, 3]]))
            self.assertEqual([abs(lit) for lit in model], [1, 2, 3])
            self.assertIsNone(s.core())

    def test_unsatisfiable(self):
        s = Solver()
        self.assertTrue(s.add_clause([1]))
        self.assertFalse(s.add_clause([-1]))
        self.assertFalse(s.okay())
        self.assertIs(s.solve(), False)
        self.assertEqual(s.core(), [])
        self.assertIsNone(s.model())
        self.assertIs(s.status, False)

    def test_empty_solver_and_empty_clause(self):
        s = Solver()
        self.assertIs(s.status, None)
        self.assertIsNone(s.model())
        self.assertIs(s.solve(), True)
        self.assertEqual(s.model(), [])
        self.assertFalse(s.add_clause([]))
        self.assertIs(s.solve(), False)

    def test_tautologies_and_duplicates(self):
        s = Solver()
        s.add_clause([1, -1])
        s.add_clause([2, 2, 2])
        self.assertTrue(s.solve())
        self.assertIn(2, s.model())

    def test_new_var_numbers(self):
        s = Solver()
        self.assertEqual(s.new_var(), 1)
        self.assertEqual(s.new_var(), 2)
        s.add_clause([7])
        self.assertEqual(s.num_vars, 7)
        self.assertEqual(s.new_var(), 8)
        self.assertEqual(s.nof_vars(), 8)

    def test_counts_and_stats(self):
        s = Solver(bootstrap_with=[[1, 2, 3], [-1, -2], [2, 3]])
        self.assertEqual(s.num_clauses, 3)
        self.assertEqual(s.nof_clauses(), 3)
        s.solve()
        stats = s.stats
        for key in ("solves", "decisions", "propagations", "conflicts", "restarts", "blocked_restarts", "reductions",
                    "learnt_literals", "minimised_literals", "variables", "clauses", "learnts"):
            self.assertIsInstance(stats[key], int, key)
        self.assertEqual(stats["solves"], 1)
        self.assertEqual(s.accum_stats(), s.stats)

    def test_value(self):
        s = Solver(bootstrap_with=[[1], [-2]])
        self.assertIsNone(s.value(1))
        s.solve()
        self.assertIs(s.value(1), True)
        self.assertIs(s.value(-1), False)
        self.assertIs(s.value(-2), True)
        self.assertIsNone(s.value(3))

    def test_incremental(self):
        s = Solver(bootstrap_with=[[1, 2]])
        self.assertTrue(s.solve())
        s.add_clause([-1])
        self.assertTrue(s.solve())
        self.assertIn(2, s.model())
        s.add_clause([-2])
        self.assertFalse(s.solve())

    def test_enum_models(self):
        clauses = [[1, 2, 3], [-1, -2]]
        s = Solver(bootstrap_with=clauses)
        models = list(s.enum_models())
        expected = [m for m in itertools.product((1, -1), (2, -2), (3, -3)) if satisfies(m, clauses)]
        self.assertEqual(sorted(map(sorted, models)), sorted(map(sorted, map(list, expected))))
        self.assertEqual(len({tuple(m) for m in models}), len(models))

    def test_bootstrap_with_an_object_holding_clauses(self):
        class CNF:
            clauses = [[1], [-1, 2]]

        s = Solver(bootstrap_with=CNF())
        self.assertTrue(s.solve())
        self.assertEqual(s.get_model(), [1, 2])
        t = Solver()
        t.append_formula(CNF())
        self.assertEqual(t.solve(), True)

    def test_luby_restarts_and_options(self):
        n, clauses = sat.pigeonhole(6, 5)
        s = Solver(bootstrap_with=clauses, restarts="luby", luby_unit=8, variable_decay=0.9, clause_decay=0.99)
        self.assertIs(s.solve(), False)
        self.assertGreater(s.stats["restarts"], 0)

    def test_delete_and_context_manager(self):
        with Solver() as s:
            s.add_clause([1])
        with self.assertRaises(ValueError):
            s.solve()
        with self.assertRaises(ValueError):
            s.add_clause([1])
        self.assertIn("deleted", repr(s))
        t = Solver()
        self.assertIn("0 variables", repr(t))
        t.close()
        with self.assertRaises(ValueError):
            t.model()

    @unittest.skipIf(np is None, "NumPy is not installed")
    def test_numpy_integers(self):
        s = Solver()
        s.add_clause(np.array([1, -2], dtype=np.int64))
        s.add_clause([np.int32(2)])
        self.assertTrue(s.solve(assumptions=np.array([1])))
        self.assertEqual(s.model(), [1, 2])


class TestMaxSat(unittest.TestCase):
    def test_weighted_partial(self):
        s = sat.MaxSatSolver(am1=True, am1_budget=10_000_000)
        s.add_hard([-1, -2])
        s.add_soft([1], 7)
        s.add_soft([2], 3)
        self.assertEqual(s.solve(), "optimal")
        self.assertEqual(s.status, "optimal")
        self.assertEqual(s.cost, 3)
        self.assertEqual(s.lower_bound, 3)
        self.assertIsInstance(s.stats["cores"], int)
        self.assertIn("am1_constraints", s.stats)
        self.assertIn("am1_literals", s.stats)
        self.assertTrue(satisfies(s.model(), [[-1, -2]]))
        with self.assertRaises(_logical.error):
            s.add_hard([1])

    def test_hard_unsat_and_limit(self):
        s = sat.MaxSatSolver()
        s.add_hard([])
        self.assertEqual(s.solve(), "unsatisfiable")
        self.assertIsNone(s.model())
        limited = sat.MaxSatSolver(stratification=False, exhaustion=False, trim=0, minimisation=False)
        limited.add_hard([-1, -2])
        limited.add_soft([1], 1)
        limited.add_soft([2], 1)
        self.assertIn(limited.solve(conflict_limit=0), ("unknown", "satisfiable"))
        self.assertEqual(limited.solve(), "optimal")

    def test_wcnf_io(self):
        text = "c weighted\nh 1 -2 0\n5 -1 2 0\n"
        n, hard, soft = sat.read_wcnf(text)
        self.assertEqual((n, hard, soft), (2, [[1, -2]], [(5, [-1, 2])]))
        self.assertEqual(sat.read_wcnf(sat.to_wcnf(hard, soft, n)), (n, hard, soft))
        legacy = sat.read_wcnf("p wcnf 2 2 10\n10 1 0\n3 -2 0\n")
        self.assertEqual(legacy, (2, [[1]], [(3, [-2])]))
        with self.assertRaises(ValueError):
            sat.read_wcnf("h 1\n")
        with self.assertRaises(TypeError):
            sat.MaxSatSolver(trim=False)
        with self.assertRaises(ValueError):
            sat.MaxSatSolver(trim=-1)
        with self.assertRaises(TypeError):
            sat.MaxSatSolver(am1_budget=False)
        with self.assertRaises(ValueError):
            sat.MaxSatSolver(am1_budget=-1)


class TestAssumptions(unittest.TestCase):
    def test_core_is_a_failing_subset(self):
        clauses = [[-1, -2], [-2, -3], [1, 3, 4]]
        s = Solver(bootstrap_with=clauses)
        self.assertFalse(s.solve(assumptions=[1, 2, -4]))
        core = s.core()
        self.assertTrue(set(core) <= {1, 2, -4})
        self.assertFalse(brute_force(4, clauses, core))
        self.assertTrue(s.solve(assumptions=[1, -4]))
        self.assertIn(1, s.model())
        self.assertIsNone(s.core())

    def test_assumption_on_a_new_variable(self):
        s = Solver(bootstrap_with=[[1]])
        self.assertTrue(s.solve(assumptions=[-5]))
        self.assertEqual(s.num_vars, 5)
        self.assertIn(-5, s.model())

    def test_contradictory_assumptions(self):
        s = Solver(bootstrap_with=[[1, 2]])
        self.assertFalse(s.solve(assumptions=[3, -3]))
        self.assertTrue(set(s.core()) <= {3, -3})
        self.assertTrue(s.solve())

    def test_random_against_brute_force(self):
        rng = random.Random(7)
        for _ in range(300):
            n = rng.randint(1, 8)
            clauses = random_formula(rng, n, rng.randint(1, 30))
            assumptions = [v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), rng.randint(0, n))]
            s = Solver(bootstrap_with=clauses)
            answer = s.solve(assumptions=assumptions)
            self.assertEqual(answer, brute_force(n, clauses, assumptions))
            if answer:
                model = s.model()
                self.assertTrue(satisfies(model, clauses))
                self.assertTrue(set(assumptions) <= set(model))
            else:
                self.assertTrue(set(s.core()) <= set(assumptions))
                self.assertFalse(brute_force(n, clauses, s.core()))


class TestBudgetsAndInterrupts(unittest.TestCase):
    def hard(self):
        return Solver(bootstrap_with=sat.pigeonhole(11, 10)[1])

    def test_conflict_limit(self):
        s = self.hard()
        self.assertIsNone(s.solve(conflict_limit=0))
        self.assertEqual(s.stats["conflicts"], 1)  # at least one conflict
        self.assertIsNone(s.solve(conflict_limit=100))
        self.assertEqual(s.stats["conflicts"], 101)
        self.assertIsNone(s.status)
        self.assertIsNone(s.model())
        self.assertIsNone(s.core())

    def test_max_conflicts_and_its_alias(self):
        s = self.hard()
        self.assertIsNone(s.solve(max_conflicts=10))
        self.assertEqual(s.stats["conflicts"], 10)
        with self.assertRaises(TypeError):
            s.solve(conflict_limit=1, max_conflicts=1)
        with self.assertRaises(TypeError):
            s.solve(max_conflicts=True)
        m = sat.MaxSatSolver()
        m.add_soft([1], 1)
        self.assertEqual(m.solve(max_conflicts=100), "optimal")
        self.assertEqual(sat.solve([[1], [-1, 2]], max_conflicts=10), [1, 2])
        with self.assertRaisesRegex(sat.BudgetExhausted, "within 0 conflicts"):
            sat.solve(sat.pigeonhole(11, 10)[1], max_conflicts=0)

    def test_limit_larger_than_a_step(self):
        s = self.hard()
        self.assertIsNone(s.solve(conflict_limit=40000))
        self.assertEqual(s.stats["conflicts"], 40000)

    def test_solve_limited_and_conf_budget(self):
        s = self.hard()
        s.conf_budget(10)
        self.assertIsNone(s.solve_limited())
        self.assertIsNone(s.solve_limited(expect_interrupt=True))
        self.assertEqual(s.stats["conflicts"], 20)
        s.conf_budget(-1)
        t = Solver(bootstrap_with=sat.pigeonhole(5, 4)[1])
        t.conf_budget()
        self.assertIs(t.solve_limited(), False)
        with self.assertRaises(TypeError):
            s.conf_budget(1.5)
        with self.assertRaises(TypeError):
            s.conf_budget(True)

    def test_module_solve_budget(self):
        with self.assertRaises(sat.BudgetExhausted):
            sat.solve(sat.pigeonhole(10, 9)[1], conflict_limit=10)
        self.assertIsNone(sat.solve([[1], [-1]]))
        self.assertEqual(sat.solve([[1, 2], [-1]], assumptions=[2]), [-1, 2])

    def test_interrupt_from_another_thread(self):
        s = Solver(bootstrap_with=sat.pigeonhole(13, 12)[1])  # minutes of search
        timer = threading.Timer(0.3, s.interrupt)
        timer.start()
        start = time.perf_counter()
        self.assertIsNone(s.solve())
        self.assertLess(time.perf_counter() - start, 30)
        timer.join()
        self.assertIsNone(s.solve())  # still interrupted
        s.clear_interrupt()
        self.assertIsNone(s.solve(conflict_limit=10))
        self.assertEqual(s.get_status(), None)

    def test_a_busy_solver_refuses_a_second_caller(self):
        s = Solver(bootstrap_with=sat.pigeonhole(20, 19)[1])
        done = threading.Event()
        worker = threading.Thread(target=lambda: (s.solve(), done.set()))
        worker.start()
        try:
            deadline = time.perf_counter() + 10
            while time.perf_counter() < deadline:
                if s.is_busy():
                    try:
                        s.solve()
                        self.fail("Expected RuntimeError when calling solve on busy solver")
                    except RuntimeError as error:
                        self.assertIn("in use", str(error))
                        break
                time.sleep(0.001)
            else:
                self.fail("Solver never became busy")
        finally:
            s.interrupt()
            worker.join()
        self.assertTrue(done.is_set())


class TestProofs(unittest.TestCase):
    def test_no_proof_unless_asked(self):
        s = Solver(bootstrap_with=[[1], [-1]])
        s.solve()
        self.assertIsNone(s.proof())
        self.assertIsNone(s.get_proof())

    def test_unsat_proof_checks(self):
        for pigeons, holes in ((3, 2), (5, 4), (6, 5)):
            _, clauses = sat.pigeonhole(pigeons, holes)
            s = Solver(bootstrap_with=clauses, proof=True)
            self.assertFalse(s.solve())
            text = s.proof()
            self.assertTrue(text.endswith("0\n"))
            self.assertTrue(sat.check_proof(clauses, text))
            self.assertTrue(sat.check_proof(clauses, s.get_proof()))
            self.assertEqual(s.get_proof(), text.splitlines())

    def test_a_wrong_proof_fails(self):
        _, clauses = sat.pigeonhole(3, 2)
        self.assertFalse(sat.check_proof(clauses, "0\n"))
        self.assertFalse(sat.check_proof(clauses, "d 1 2 3 0\n0\n"))
        self.assertFalse(sat.check_proof([[1, 2]], "1 0\n"))
        self.assertTrue(sat.check_proof([[1], [-1]], "c a comment\n\n0\n"))

    def test_malformed_proofs(self):
        for text in ("1 2\n", "x 0\n", "1 0 2 0\n", "d\n"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                sat.check_proof([[1]], text)

    def test_random_unsat_proofs(self):
        rng = random.Random(3)
        checked = 0
        for _ in range(60):
            clauses = random_formula(rng, 12, 70)
            s = Solver(bootstrap_with=clauses, proof=True)
            if s.solve() is False:
                self.assertTrue(sat.check_proof(clauses, s.proof()))
                checked += 1
        self.assertGreater(checked, 10)


class TestErrors(unittest.TestCase):
    def test_bad_literals(self):
        s = Solver()
        for clause, error in (([0], ValueError), ([1, 0], ValueError), ([2**31 - 1], ValueError),
                              ([-(2**31 - 1)], ValueError), ([10**30], ValueError), ([-(10**30)], ValueError),
                              ([1.0], TypeError), (["1"], TypeError), ([None], TypeError), ([True], TypeError),
                              (5, TypeError), (None, TypeError), ([[1]], TypeError)):
            with self.subTest(clause=clause), self.assertRaises(error):
                s.add_clause(clause)
        self.assertEqual(s.num_vars, 0)
        self.assertTrue(s.solve())

    def test_largest_literal_message(self):
        with self.assertRaisesRegex(ValueError, "2147483646"):
            Solver().add_clause([2**31])

    def test_add_clauses_is_atomic(self):
        s = Solver()
        with self.assertRaises(ValueError):
            s.add_clauses([[1, 2], [3, 0]])
        with self.assertRaises(TypeError):
            s.add_clauses([[1, 2], 3])
        with self.assertRaises(TypeError):
            s.add_clauses(7)
        self.assertEqual(s.num_vars, 0)
        self.assertEqual(s.num_clauses, 0)

    def test_an_iterable_that_raises(self):
        def clause():
            yield 1
            raise KeyError("from the generator")

        s = Solver()
        with self.assertRaises(KeyError):
            s.add_clause(clause())
        with self.assertRaises(KeyError):
            s.solve(assumptions=clause())

    def test_bad_solve_arguments(self):
        s = Solver(bootstrap_with=[[1]])
        with self.assertRaises(ValueError):
            s.solve(conflict_limit=-1)
        with self.assertRaises(TypeError):
            s.solve(conflict_limit=1.5)
        with self.assertRaises(TypeError):
            s.solve(conflict_limit=True)
        with self.assertRaises(ValueError):
            s.solve(conflict_limit=10**30)
        with self.assertRaises(ValueError):
            s.solve(assumptions=[0])
        with self.assertRaises(TypeError):
            s.solve(assumptions=3)
        self.assertTrue(s.solve())

    def test_bad_options(self):
        for kwargs, error in (({"restarts": "never"}, ValueError), ({"restarts": None}, ValueError),
                              ({"luby_unit": 0}, ValueError), ({"luby_unit": 2**32}, ValueError),
                              ({"luby_unit": 1.5}, TypeError), ({"luby_unit": True}, TypeError),
                              ({"variable_decay": 1.0}, ValueError), ({"variable_decay": 0}, ValueError),
                              ({"variable_decay": 0.49}, ValueError),
                              ({"clause_decay": float("nan")}, ValueError), ({"clause_decay": "0.5"}, TypeError),
                              ({"variable_decay": None}, TypeError)):
            with self.subTest(kwargs=kwargs), self.assertRaises(error):
                Solver(**kwargs)
        with self.assertRaises(TypeError):
            Solver([[1]], True)  # the options are keyword-only

    def test_native_refusals(self):
        with self.assertRaises(ValueError):
            _logical.SatSolver(False, False, 100, 1.5, 0.5)
        with self.assertRaises(ValueError):
            _logical.SatSolver(False, True, 0, 0.5, 0.5)
        with self.assertRaises(TypeError):
            _logical.SatSolver(False, False, -1, 0.5, 0.5)
        native = _logical.SatSolver()
        with self.assertRaises(TypeError):
            native.add_clause()
        with self.assertRaises(ValueError):
            native.add_cardinality(9, [1, 2], 1, 0)
        with self.assertRaises(ValueError):
            native.add_cardinality(0, [1, 2], 1, 7)
        with self.assertRaises(TypeError):
            native.solve([], "many")
        with self.assertRaises(TypeError):
            _logical.SatSolver.add_clause(object(), [1])
        with self.assertRaises(TypeError):
            _logical.SatSolver(proof=False, bogus=1)

    def test_reinitialisation_is_refused(self):
        native = _logical.SatSolver()
        with self.assertRaises(TypeError):
            native.__init__()


class TestEncodings(unittest.TestCase):
    def assert_encodes(self, clauses, lits, holds, n):
        """Each assignment of the variables 1..n extends to the auxiliary ones exactly when `holds(count)`."""
        s = Solver(bootstrap_with=clauses)
        for bits in itertools.product((False, True), repeat=n):
            assignment = [v + 1 if bits[v] else -(v + 1) for v in range(n)]
            count = sum(1 for lit in lits if (lit > 0) == bits[abs(lit) - 1])
            self.assertEqual(s.solve(assumptions=assignment), holds(count), (assignment, lits))

    def test_cardinality_semantics(self):
        rng = random.Random(11)
        for n in range(0, 7):
            for _ in range(3):
                lits = [v if rng.random() < 0.5 else -v for v in range(1, n + 1)]
                for encoding in ("auto", "pairwise", "sequential"):
                    self.assert_encodes(sat.at_most_one(lits, encoding=encoding), lits, lambda c: c <= 1, n)
                    self.assert_encodes(sat.exactly_one(lits, encoding=encoding), lits, lambda c: c == 1, n)
                for k in range(0, n + 2):
                    self.assert_encodes(sat.at_most_k(lits, k), lits, lambda c, k=k: c <= k, n)
                    self.assert_encodes(sat.at_least_k(lits, k), lits, lambda c, k=k: c >= k, n)
                    self.assert_encodes(sat.exactly_k(lits, k), lits, lambda c, k=k: c == k, n)
                self.assert_encodes(sat.at_least_one(lits), lits, lambda c: c >= 1, n)

    def test_multiplicity(self):
        self.assert_encodes(sat.at_most_k([1, 1, 2], 1), [1, 1, 2], lambda c: c <= 1, 2)

    def test_auxiliary_variables_start_after_top(self):
        clauses = sat.at_most_one(list(range(1, 9)), top=20)
        aux = {abs(lit) for c in clauses for lit in c} - set(range(1, 9))
        self.assertTrue(aux)
        self.assertEqual(min(aux), 21)
        clauses = sat.at_most_k([1, 2, 3], 1)
        self.assertEqual(min({abs(lit) for c in clauses for lit in c} - {1, 2, 3}), 4)

    def test_pairwise_has_no_auxiliary_variable(self):
        clauses = sat.at_most_one(list(range(1, 10)), encoding="pairwise")
        self.assertEqual(len(clauses), 36)
        self.assertTrue(all(len(c) == 2 for c in clauses))

    def test_solver_methods(self):
        for n in range(1, 6):
            lits = list(range(1, n + 1))
            for k in range(0, n + 1):
                for method, holds in (("add_at_most_k", lambda c, k=k: c <= k), ("add_at_least_k", lambda c, k=k: c >= k),
                                      ("add_exactly_k", lambda c, k=k: c == k)):
                    s = Solver()
                    getattr(s, method)(lits, k)
                    for bits in itertools.product((False, True), repeat=n):
                        assignment = [v + 1 if bits[v] else -(v + 1) for v in range(n)]
                        self.assertEqual(s.solve(assumptions=assignment), holds(sum(bits)))
            for method, holds in (("add_at_most_one", lambda c: c <= 1), ("add_exactly_one", lambda c: c == 1)):
                s = Solver()
                getattr(s, method)(lits, encoding="sequential")
                for bits in itertools.product((False, True), repeat=n):
                    assignment = [v + 1 if bits[v] else -(v + 1) for v in range(n)]
                    self.assertEqual(s.solve(assumptions=assignment), holds(sum(bits)))

    def test_encoding_errors(self):
        with self.assertRaises(ValueError):
            sat.at_most_one([1, 2], encoding="ladder")
        with self.assertRaises(ValueError):
            sat.at_most_one([1, 2], encoding=None)
        with self.assertRaises(ValueError):
            sat.at_most_one([1, 5], top=3)
        with self.assertRaises(ValueError):
            sat.at_most_k([1, 2], -1)
        with self.assertRaises(TypeError):
            sat.at_most_k([1, 2], 1.5)
        with self.assertRaises(ValueError):
            sat.exactly_k([0, 1], 1)
        with self.assertRaises(ValueError):
            sat.at_most_one([1, 2], top=-1)
        with self.assertRaises(ValueError):
            Solver().add_at_most_one([1, 2], encoding="x")
        with self.assertRaises(ValueError):
            sat.at_least_one([1, 0])
        with self.assertRaises(TypeError):
            sat.at_least_one([1, "2"])
        with self.assertRaises(TypeError):
            sat.at_least_one([True])
        with self.assertRaises(ValueError):
            sat.at_least_one([2**31])
        self.assertEqual(sat.at_least_one([]), [[]])


class TestDimacs(unittest.TestCase):
    def test_round_trip(self):
        rng = random.Random(5)
        for _ in range(50):
            clauses = random_formula(rng, 9, rng.randint(0, 20))
            text = sat.to_dimacs(clauses, 9)
            self.assertEqual(sat.read_dimacs(text), (9, clauses))

    def test_read(self):
        text = "c a comment\np cnf 3 2\n1 -2\n 0 3 0\nc trailing\n%\n0\n"
        self.assertEqual(sat.read_dimacs(text), (3, [[1, -2], [3]]))
        self.assertEqual(sat.read_dimacs(text.encode()), (3, [[1, -2], [3]]))
        self.assertEqual(sat.read_dimacs(bytearray(b"p cnf 0 0\n")), (0, []))

    def test_write(self):
        self.assertEqual(sat.to_dimacs([[1, -2], [3]]), "p cnf 3 2\n1 -2 0\n3 0\n")
        self.assertEqual(sat.to_dimacs([]), "p cnf 0 0\n")
        self.assertEqual(sat.to_dimacs([[1]], num_vars=5), "p cnf 5 1\n1 0\n")

        class CNF:
            clauses = [[2]]

        self.assertEqual(sat.to_dimacs(CNF()), "p cnf 2 1\n2 0\n")

    def test_read_errors_name_the_line(self):
        for text in ("", "1 2 0\n", "p cnf 2 1\n1 3 0\n", "p cnf 2 1\n1 x 0\n", "p cnf 2 2\n1 0\n",
                     "p cnf 2 1\n1 2\n", "p cnf 2 1\np cnf 2 1\n", "p dnf 2 1\n", "p cnf -1 0\n"):
            with self.subTest(text=text), self.assertRaisesRegex(ValueError, "line"):
                sat.read_dimacs(text)

    def test_type_errors(self):
        with self.assertRaises(TypeError):
            sat.read_dimacs(None)
        with self.assertRaises(TypeError):
            sat.read_dimacs(12)
        with self.assertRaises(UnicodeDecodeError):
            sat.read_dimacs("p cnf 1 1\n1 0\n".encode("utf-16"))
        with self.assertRaises(ValueError):
            sat.to_dimacs([[0]])
        with self.assertRaises(ValueError):
            sat.to_dimacs([[1]], num_vars=-1)
        with self.assertRaises(TypeError):
            _logical.sat_parse_dimacs(b"p cnf 0 0")


class TestGenerators(unittest.TestCase):
    def test_pigeonhole(self):
        for pigeons in range(1, 6):
            for holes in range(1, 6):
                n, clauses = sat.pigeonhole(pigeons, holes)
                self.assertEqual(n, pigeons * holes)
                self.assertEqual(sat.solve(clauses) is not None, pigeons <= holes)
        self.assertEqual(sat.pigeonhole(0, 0), (0, []))
        with self.assertRaises(ValueError):
            sat.pigeonhole(-1, 2)
        with self.assertRaises(ValueError):
            sat.pigeonhole(2**31, 2)
        with self.assertRaises(ValueError):
            sat.pigeonhole(2**20, 2**20)

    def test_random_k_cnf(self):
        n, clauses = sat.random_k_cnf(20, 85, 3, seed=42)
        self.assertEqual(n, 20)
        self.assertEqual(len(clauses), 85)
        self.assertTrue(all(len(c) == 3 and len({abs(lit) for lit in c}) == 3 for c in clauses))
        self.assertEqual(sat.random_k_cnf(20, 85, 3, seed=42), (n, clauses))
        self.assertNotEqual(sat.random_k_cnf(20, 85, 3, seed=43)[1], clauses)
        self.assertEqual(sat.random_k_cnf(5, 3, 2, seed=-1), sat.random_k_cnf(5, 3, 2, seed=2**64 - 1))
        with self.assertRaises(ValueError):
            sat.random_k_cnf(3, 5, 4)
        with self.assertRaises(ValueError):
            sat.random_k_cnf(3, 5, 0)
        with self.assertRaises(TypeError):
            sat.random_k_cnf(3, 5, 2, seed=1.0)


@unittest.skipIf(Minisat22 is None, "PySAT is not installed")
class TestAgainstPySAT(unittest.TestCase):
    def test_same_calls_same_answers(self):
        rng = random.Random(2026)
        for case in range(150):
            n = rng.randint(3, 40)
            clauses = random_formula(rng, n, rng.randint(n, 6 * n), kmax=4)
            assumptions = [v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), rng.randint(0, 4))]
            oracle_type = Minisat22 if case % 2 else Cadical153
            with Solver(bootstrap_with=clauses) as ours, oracle_type(bootstrap_with=clauses) as theirs:
                answer = ours.solve(assumptions=assumptions)
                self.assertEqual(answer, theirs.solve(assumptions=assumptions), clauses)
                if answer:
                    self.assertTrue(satisfies(ours.get_model(), clauses + [[a] for a in assumptions]))
                else:
                    core = ours.get_core()
                    self.assertTrue(set(core) <= set(assumptions))
                    with Minisat22(bootstrap_with=clauses) as check:
                        self.assertFalse(check.solve(assumptions=core))
                ours.add_clause([1, -2])
                theirs.add_clause([1, -2])
                self.assertEqual(ours.solve(), theirs.solve())

    def test_pysat_method_names_exist(self):
        names = ["add_clause", "append_formula", "solve", "solve_limited", "conf_budget", "interrupt",
                 "clear_interrupt", "get_model", "get_core", "get_proof", "get_status", "nof_vars", "nof_clauses",
                 "accum_stats", "enum_models", "delete", "__enter__", "__exit__"]
        for name in names:
            self.assertTrue(hasattr(Minisat22, name), name)
            self.assertTrue(hasattr(Solver, name), name)

    def test_enum_models_count(self):
        rng = random.Random(9)
        for _ in range(20):
            clauses = random_formula(rng, 6, 8)
            with Solver(bootstrap_with=clauses) as ours, Minisat22(bootstrap_with=clauses) as theirs:
                self.assertEqual(len(list(ours.enum_models())), len(list(theirs.enum_models())))


class TestThreads(unittest.TestCase):
    def test_independent_solvers_in_threads(self):
        formulas = [sat.random_k_cnf(60, 255, 3, seed=s)[1] for s in range(8)]
        expected = [Solver(bootstrap_with=f).solve() for f in formulas]
        results = [None] * len(formulas)

        def work(i):
            for _ in range(3):
                with Solver(bootstrap_with=formulas[i]) as s:
                    answer = s.solve()
                    if answer:
                        assert satisfies(s.model(), formulas[i])
                    results[i] = answer

        threads = [threading.Thread(target=work, args=(i,)) for i in range(len(formulas))]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(results, expected)


@unittest.skipUnless(sysconfig.get_config_var("Py_GIL_DISABLED"), "not a free-threaded CPython")
class TestFreeThreading(unittest.TestCase):
    def test_the_gil_stays_disabled(self):
        self.assertFalse(sys._is_gil_enabled())  # pylint: disable=protected-access

    def test_threads_share_a_graph_and_solve_apart(self):
        g = logical.graph.Graph(500, [(i % 500, (i * 7 + 1) % 500) for i in range(2000)])
        expected = (logical.graph.shortest_path_lengths(g, 0), sat.solve(sat.random_k_cnf(80, 300, 3, 1)[1]))
        mismatches = []

        def work():
            for _ in range(20):
                got = (logical.graph.shortest_path_lengths(g, 0), sat.solve(sat.random_k_cnf(80, 300, 3, 1)[1]))
                if got != expected:
                    mismatches.append(got)

        threads = [threading.Thread(target=work) for _ in range(8)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(mismatches, [])


class TestSurface(unittest.TestCase):
    def test_public_names(self):
        for name in sat.__all__:
            self.assertTrue(hasattr(sat, name), name)
        self.assertIs(logical.sat, sat)

    def test_stub_names_match(self):
        here = os.path.dirname(sat.__file__)
        with open(os.path.join(here, "sat.pyi"), encoding="utf-8") as f:
            stub = ast.parse(f.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        self.assertTrue(set(sat.__all__) - {"MAX_VARIABLES"} <= declared)
        solver = next(node for node in stub.body if isinstance(node, ast.ClassDef) and node.name == "Solver")
        stub_methods = {node.name for node in solver.body if isinstance(node, ast.FunctionDef)}
        runtime = {name for name in dir(Solver) if not name.startswith("_")} | {"__init__", "__enter__", "__exit__"}
        self.assertEqual(stub_methods, runtime)

    def test_docstring_example(self):
        with Solver(bootstrap_with=[[1, 2], [-1, 2], [-2, 3]]) as s:
            self.assertIs(s.solve(), True)
            self.assertEqual(s.model(), [-1, 2, 3])
            self.assertIs(s.solve(assumptions=[-3]), False)
            self.assertEqual(s.core(), [-3])
        self.assertEqual(logical.sat.solve([[1, 2], [-1]]), [-1, 2])


if __name__ == "__main__":
    unittest.main()

"""logical.csp: models built with Python's operators, every constraint on hand-checked cases and against brute
force, optimisation, enumeration, root propagation, budgets and interrupts, every refusal a Python exception never a
crash; and, where importable, the same answers as OR-Tools CP-SAT and python-constraint."""
import ast
import itertools
import os
import random
import threading
import time
import unittest

import logical
from logical import _logical, csp
from logical.csp import Model

try:
    from ortools.sat.python import cp_model
except ImportError:  # pragma: no cover - the oracle is optional
    cp_model = None

try:
    import constraint as python_constraint
except ImportError:  # pragma: no cover
    python_constraint = None

try:
    import numpy as np
except ImportError:  # pragma: no cover
    np = None


def queens(n, consistency="domain"):
    m = Model()
    q = m.int_vars(n, 0, n - 1, "q")
    m.all_different(q, consistency)
    m.all_different(q, consistency, offsets=range(n))
    m.all_different(q, consistency, offsets=[-i for i in range(n)])
    return m, q


class TestModelling(unittest.TestCase):
    def test_docstring_example(self):
        m = Model()
        x = m.int_var(0, 9, "x")
        y = m.int_var(0, 9, "y")
        m.add(2 * x + 3 * y <= 20)
        m.add(x != y)
        m.maximize(x + y)
        r = csp.solve(m)
        self.assertEqual(r.status, "optimal")
        self.assertEqual((r[x], r[y]), (9, 0))
        self.assertEqual(r.objective, 9)
        self.assertEqual(r.values, {x: 9, y: 0})
        self.assertTrue(r)

    def test_expressions(self):
        m = Model()
        x, y = m.int_var(0, 5, "x"), m.int_var(0, 5, "y")
        e = 3 * x - (y - 2) * 2 + 1
        self.assertEqual(e._terms, {x.index: 3, y.index: -2})
        self.assertEqual(e._constant, 5)
        self.assertEqual((sum([x, y]) + 0)._terms, {0: 1, 1: 1})
        self.assertEqual((-x)._terms, {0: -1})
        self.assertIs(+x, x)
        self.assertEqual((7 - x)._constant, 7)
        self.assertEqual(repr(x), "x")
        self.assertIn("x", repr(2 * x + 1))
        self.assertIn("==", repr(x == y))
        with self.assertRaises(TypeError):
            x * y
        with self.assertRaises(TypeError):
            x + 1.5
        with self.assertRaises(TypeError):
            x + True
        with self.assertRaises(TypeError):
            bool(x + 1)
        with self.assertRaises(TypeError):
            bool(x <= y)
        with self.assertRaises(TypeError):
            if x == 3:
                pass
        self.assertEqual(x.__eq__("a"), NotImplemented)

    def test_variables_are_dict_keys(self):
        m = Model()
        x, y = m.int_var(0, 1), m.int_var(0, 1)
        d = {x: "x", y: "y"}
        self.assertEqual(d[x], "x")
        self.assertEqual(d[y], "y")
        self.assertTrue(x == x)
        self.assertFalse(x == y)
        self.assertTrue(x != y)
        self.assertEqual(len({x, y, x}), 2)
        self.assertEqual(x.index, 0)
        self.assertTrue(x.is_bool)

    def test_wide_domains_and_large_values(self):
        m = Model()
        x = m.int_var(0, 100_000)
        y = m.int_var(2**40, 2**40)
        m.add(x == 77_777)
        m.add(y == 2**40)
        result = csp.solve(m)
        self.assertEqual((result[x], result[y]), (77_777, 2**40))

    def test_domains_wider_than_32_bits(self):
        # A 32-bit wheel (Windows) took a width of 2**32 or a little more for a narrow domain: `x == 1000` below was
        # unsatisfiable, or the process crashed. The C++ tests run in 64 bits only; these run in every wheel.
        for low, high in ((0, 2**32 - 1), (-(2**31), 2**31 - 1), (0, 2**32), (0, 2**32 + 9)):
            m = Model()
            x, y = m.int_var(low, high), m.int_var(0, 10)
            m.add(x == 1000 * y + 7)
            m.maximize(y)
            result = csp.solve(m)
            self.assertEqual((result.status, result[x], result[y]), ("optimal", 10007, 10))
        big = 2**32
        values = [0, 3, big, big + 1, 2 * big]
        m = Model()
        x, y, z = m.int_var(values), m.int_var(values), m.int_var(0, 1)
        m.table([x, y], [(0, big), (big, 0), (big + 1, 2 * big), (3, 3)])
        m.all_different([x, y, z])
        got = sorted((s[x], s[y], s[z]) for s in csp.solve_all(m))
        self.assertEqual(got, [(0, big, 1), (big, 0, 1), (big + 1, 2 * big, 0), (big + 1, 2 * big, 1)])

    def test_strict_and_reverse_comparisons(self):
        for build, holds in ((lambda x, y: x < y, lambda a, b: a < b), (lambda x, y: x > y, lambda a, b: a > b),
                             (lambda x, y: x >= y, lambda a, b: a >= b), (lambda x, y: 3 <= x, lambda a, b: a >= 3),
                             (lambda x, y: 3 > x, lambda a, b: a < 3), (lambda x, y: 2 == x, lambda a, b: a == 2),
                             (lambda x, y: x + y != 4, lambda a, b: a + b != 4)):
            m = Model()
            x, y = m.int_var(0, 4), m.int_var(0, 4)
            m.add(build(x, y))
            got = sorted((s[x], s[y]) for s in csp.solve_all(m))
            self.assertEqual(got, [(a, b) for a in range(5) for b in range(5) if holds(a, b)])

    def test_value_domains_and_bools(self):
        m = Model()
        x = m.int_var([5, 1, 9, 5])
        b = m.int_var([0, 1])
        self.assertEqual(m.domain(x), [1, 5, 9])
        self.assertTrue(b.is_bool)
        self.assertFalse(x.is_bool)
        self.assertEqual(sorted(s[x] for s in csp.solve_all(m) if s[b] == 0), [1, 5, 9])
        self.assertEqual(len(m.variables), 2)
        self.assertIn("2 variables", repr(m))

    def test_add_takes_an_iterable(self):
        m = Model()
        xs = m.int_vars(3, 0, 3)
        m.add(xs[i] < xs[i + 1] for i in range(2))
        self.assertEqual([[s[x] for x in xs] for s in csp.solve_all(m)][:1], [[0, 1, 2]])

    @unittest.skipIf(np is None, "NumPy is not installed")
    def test_numpy_integers(self):
        m = Model()
        x = m.int_var(np.int64(0), np.int32(4))
        m.add(np.int64(2) * x == np.int64(6))
        self.assertEqual(csp.solve(m)[x], 3)


class TestConstraints(unittest.TestCase):
    def all_of(self, m, xs):
        return sorted(tuple(s[x] for x in xs) for s in csp.solve_all(m))

    def test_reify_and_imply(self):
        m = Model()
        x = m.int_var(0, 3)
        b = m.bool_var()
        m.reify(b, x >= 2)
        self.assertEqual(self.all_of(m, [x, b]), [(0, 0), (1, 0), (2, 1), (3, 1)])
        m = Model()
        x = m.int_var(0, 3)
        b = m.bool_var()
        m.imply(b, x == 3)
        self.assertEqual(self.all_of(m, [x, b]), [(0, 0), (1, 0), (2, 0), (3, 0), (3, 1)])

    def test_all_different_both_levels(self):
        for level in ("domain", "value"):
            m = Model()
            xs = m.int_vars(3, 0, 2)
            m.all_different(xs, level)
            self.assertEqual(self.all_of(m, xs), sorted(itertools.permutations(range(3))))
        m = Model()
        xs = m.int_vars(4, 0, 2)
        m.all_different(xs)
        self.assertEqual(csp.solve(m).status, "unsatisfiable")
        self.assertIsNone(csp.propagate(m))

    def test_queens(self):
        for n, count in ((1, 1), (4, 2), (6, 4), (8, 92)):
            for level in ("domain", "value"):
                m, q = queens(n, level)
                self.assertEqual(len(list(csp.solve_all(m))), count)
                r = csp.solve(m)
                cols = [r[x] for x in q]
                self.assertEqual(len(set(cols)), n)
                self.assertEqual(len({c + i for i, c in enumerate(cols)}), n)

    def test_element_table_clause(self):
        m = Model()
        i, r = m.int_var(0, 4), m.int_var(-10, 10)
        m.element(i, [3, -1, 4, 1, 5], r)
        self.assertEqual(self.all_of(m, [i, r]), [(0, 3), (1, -1), (2, 4), (3, 1), (4, 5)])
        m = Model()
        xs = m.int_vars(2, 0, 3)
        m.table(xs, [(0, 1), (2, 3), (3, 3)])
        self.assertEqual(self.all_of(m, xs), [(0, 1), (2, 3), (3, 3)])
        m = Model()
        xs = m.int_vars(2, 0, 1)
        m.table(xs, [])
        self.assertEqual(csp.solve(m).status, "unsatisfiable")
        m = Model()
        a, b, c = m.bool_var(), m.bool_var(), m.bool_var()
        m.clause([a, b], [c])
        self.assertEqual(len(list(csp.solve_all(m))), 7)
        m = Model()
        m.bool_var()
        m.clause([])
        self.assertEqual(csp.solve(m).status, "unsatisfiable")

    def test_arithmetic(self):
        m = Model()
        xs = m.int_vars(3, -2, 2)
        lo, hi = m.int_var(-5, 5), m.int_var(-5, 5)
        m.minimum(lo, xs)
        m.maximum(hi, xs)
        for s in csp.solve_all(m):
            values = [s[x] for x in xs]
            self.assertEqual((s[lo], s[hi]), (min(values), max(values)))
        m = Model()
        x, y, z = m.int_var(-3, 3), m.int_var(-3, 3), m.int_var(-9, 9)
        a = m.int_var(0, 3)
        m.times(z, x, y)
        m.abs(a, x)
        solutions = list(csp.solve_all(m))
        self.assertEqual(len(solutions), 49)
        self.assertTrue(all(s[z] == s[x] * s[y] and s[a] == abs(s[x]) for s in solutions))

    def test_count(self):
        m = Model()
        xs = m.int_vars(4, 0, 2)
        n = m.int_var(0, 4)
        m.count(xs, 1, n)
        m.add(n == 2)
        solutions = list(csp.solve_all(m))
        self.assertEqual(len(solutions), 6 * 4)
        self.assertTrue(all(sum(s[x] == 1 for x in xs) == 2 for s in solutions))
        self.assertEqual(set(solutions[0]), set(xs) | {n})  # the indicators stay hidden
        self.assertEqual(len(m.variables), 5)

    def test_optimisation(self):
        m = Model()
        x, y = m.int_var(0, 10), m.int_var(0, 10)
        m.add(x + 2 * y <= 14)
        m.add(3 * x - y >= 0)
        m.add(x - y <= 2)
        m.maximize(3 * x + 4 * y + 7)
        r = csp.solve(m)
        best = max(3 * a + 4 * b + 7 for a in range(11) for b in range(11)
                   if a + 2 * b <= 14 and 3 * a - b >= 0 and a - b <= 2)
        self.assertEqual((r.status, r.objective), ("optimal", best))
        self.assertEqual(r[3 * x + 4 * y + 7], best)
        m.minimize(x + y)
        self.assertEqual(csp.solve(m).objective, 0)
        m.minimize(5)
        self.assertEqual(csp.solve(m).objective, 5)

    def test_empty_model(self):
        r = csp.solve(Model())
        self.assertEqual(r.status, "satisfiable")
        self.assertEqual(r.values, {})
        m = Model()
        m.minimize(3)
        self.assertEqual(csp.solve(m).status, "optimal")

    def test_aliased_variables(self):
        m = Model()
        x = m.int_var(0, 3)
        m.add(x + x == 4)
        self.assertEqual(csp.solve(m)[x], 2)
        m = Model()
        x = m.int_var(0, 3)
        m.all_different([x, x])
        self.assertEqual(csp.solve(m).status, "unsatisfiable")
        m = Model()
        x, y = m.int_var(-3, 3), m.int_var(0, 9)
        m.times(y, x, x)
        self.assertEqual(sorted(s[y] for s in csp.solve_all(m)), sorted(v * v for v in range(-3, 4)))
        m = Model()
        x = m.int_var(0, 2)
        m.table([x, x], [(0, 1), (2, 2)])
        self.assertEqual([s[x] for s in csp.solve_all(m)], [2])

    def test_propagate(self):
        m = Model()
        x, y = m.int_var(0, 9), m.int_var(0, 9)
        m.add(x + y == 10)
        m.add(x - y >= 4)
        domains = csp.propagate(m)
        self.assertEqual(domains, {x: [5, 6, 7, 8, 9], y: [1, 2, 3, 4, 5]})  # bounds reasoning only
        with self.assertRaises(TypeError):
            csp.propagate(None)


class TestSearch(unittest.TestCase):
    def test_heuristics_agree(self):
        m, q = queens(10)
        for var in ("first_fail", "dom_wdeg", "input_order"):
            for value in ("min", "max", "split", "random"):
                for restarts in (False, True, 7):
                    r = csp.solve(m, var_heuristic=var, value_heuristic=value, restarts=restarts, seed=5)
                    self.assertEqual(r.status, "satisfiable")
                    cols = [r[x] for x in q]
                    self.assertEqual(len({c - i for i, c in enumerate(cols)}), 10)

    def test_lns(self):
        # A knapsack: dives (stats["dives"]) find solutions, the complete search proves the same optimum.
        m = Model()
        items = [m.bool_var() for _ in range(26)]
        weights = [20 + (7 * i * i + 3 * i) % 60 for i in range(26)]
        values = [10 + (11 * i * i + 5 * i) % 90 for i in range(26)]
        m.add(sum(w * x for w, x in zip(weights, items)) <= 400)
        m.maximize(sum(v * x for v, x in zip(values, items)))
        plain = csp.solve(m, var_heuristic="dom_wdeg")
        self.assertEqual(plain.stats["dives"], 0)
        self.assertEqual(plain.stats["dive_fails"], 0)
        for lns in (True, 6):
            r = csp.solve(m, var_heuristic="dom_wdeg", lns=lns, seed=3)
            self.assertEqual(r.status, "optimal")
            self.assertEqual(r.objective, plain.objective)
            self.assertGreater(r.stats["dives"], 0)
            self.assertGreater(r.stats["dive_fails"], 0)
            self.assertLess(r.stats["dive_fails"], r.stats["fails"])

    def test_budgets(self):
        m = Model()
        m.all_different(m.int_vars(12, 0, 10), "value")
        r = csp.solve(m, max_nodes=1000)
        self.assertEqual((r.status, r.stats["nodes"], r.stats["runs"]), ("unknown", 1000, 1))
        r = csp.solve(m, max_fails=50)
        self.assertEqual(r.status, "unknown")
        self.assertEqual(r.stats["fails"], 50)
        self.assertFalse(r)
        with self.assertRaises(KeyError):
            r[m.variables[0]]
        r = csp.solve(m, max_nodes=0)
        self.assertEqual(r.status, "unknown")

    def test_runs_double_without_a_node_budget(self):
        m, _ = queens(5, "value")
        # An even sum that must equal an odd variable: no propagation or learnt clause cuts it short, so the search
        # takes more than one slice of nodes. (The all_different pigeonhole once used here now takes a single slice;
        # an odd constant would be refuted at once, its coefficients' gcd not dividing it.)
        m2 = Model()
        xs = m2.int_vars(20, 0, 1)
        odd = m2.int_var([21, 23])
        m2.add(sum(2 * x for x in xs) == odd)
        r = csp.solve(m2)
        self.assertEqual(r.status, "unsatisfiable")
        self.assertGreater(r.stats["runs"], 1)
        self.assertEqual(csp.solve(m).stats["runs"], 1)

    def test_optimum_carried_across_runs(self):
        # Golomb ruler of 6 marks: length 17, beyond one run's budget with value consistency.
        m = Model()
        marks = m.int_vars(6, 0, 20)
        m.add(marks[0] == 0)
        m.add(marks[i] < marks[i + 1] for i in range(5))
        diffs = []
        for i, j in itertools.combinations(range(6), 2):
            d = m.int_var(1, 20)
            m.add(d == marks[j] - marks[i])
            diffs.append(d)
        m.all_different(diffs, "value")
        m.minimize(marks[-1])
        r = csp.solve(m)
        self.assertEqual((r.status, r.objective), ("optimal", 17))

    def test_solve_all_limits(self):
        m, _ = queens(8)
        self.assertEqual(len(list(csp.solve_all(m, limit=10))), 10)
        self.assertEqual(list(csp.solve_all(m, limit=0)), [])
        self.assertLess(len(list(csp.solve_all(m, max_nodes=50))), 92)
        it = csp.solve_all(m)
        first = next(it)
        self.assertEqual(len(first), 8)
        self.assertEqual(len(list(it)), 91)

    def test_solve_all_keeps_the_variables_it_started_with(self):
        # L-45: a variable declared after the enumeration began is not in its solutions, and raises nothing.
        m = csp.Model()
        x = m.int_var(0, 2)
        solutions = csp.solve_all(m)
        self.assertEqual(next(solutions), {x: 0})
        m.int_var(0, 1)
        self.assertEqual(list(solutions), [{x: 1}, {x: 2}])

    def test_solve_all_goes_on_past_any_number_of_nodes(self):
        # b = 0 is a pigeonhole (8 values for 9 variables) refuted in more than 32 768 nodes; b = 1 has one solution.
        m = Model()
        b = m.int_var(0, 1)
        q = m.int_vars(9, 0, 7)
        rows = [(0, x, y) for x in range(8) for y in range(8) if x != y] + [(1, 0, 0)]
        for x, y in itertools.combinations(q, 2):
            m.table([b, x, y], rows)
        solutions = csp.solve_all(m, var_heuristic="input_order")
        self.assertEqual([s[b] for s in solutions], [1])

    def test_solve_all_hands_over_a_solution_before_a_long_search(self):
        # b = 0 has one solution, found at once; b = 1 is a pigeonhole whose refutation takes long. The first solution
        # comes before it, and the whole list after it.
        def pigeons(holes):
            m = Model()
            b = m.int_var(0, 1)
            q = m.int_vars(holes + 1, 0, holes - 1)
            rows = [(0, 0, 0)] + [(1, x, y) for x in range(holes) for y in range(holes) if x != y]
            for x, y in itertools.combinations(q, 2):
                m.table([b, x, y], rows)
            return m, b

        m, b = pigeons(10)
        start = time.perf_counter()
        first = next(csp.solve_all(m, var_heuristic="input_order"))
        self.assertLess(time.perf_counter() - start, 2.0)
        self.assertEqual(first[b], 0)
        m, b = pigeons(7)
        self.assertEqual([s[b] for s in csp.solve_all(m, var_heuristic="input_order")], [0])

    def test_interrupt(self):
        m = Model()
        m.all_different(m.int_vars(14, 0, 12), "value")  # hours of search
        timer = threading.Timer(0.3, m.interrupt)
        timer.start()
        start = time.perf_counter()
        r = csp.solve(m)
        self.assertLess(time.perf_counter() - start, 30)
        timer.join()
        self.assertEqual(r.status, "unknown")
        self.assertTrue(r.stats["interrupted"])
        self.assertEqual(csp.solve(m, max_nodes=10).status, "unknown")  # a new search starts uninterrupted

    def test_model_changes_during_a_search(self):
        m = Model()
        m.all_different(m.int_vars(14, 0, 12), "value")
        results = []
        worker = threading.Thread(target=lambda: results.append(csp.solve(m)))
        worker.start()
        time.sleep(0.2)
        x = m.int_var(0, 1)  # the search runs on a copy: the model stays free
        m.add(x == 1)
        m.interrupt()
        worker.join()
        self.assertEqual(results[0].status, "unknown")
        self.assertEqual(len(results[0].values), 0)

    def test_threads_solve_one_model(self):
        m, q = queens(9)
        expected = [csp.solve(m)[x] for x in q]
        found = []

        def work():
            for _ in range(10):
                found.append([csp.solve(m)[x] for x in q])

        threads = [threading.Thread(target=work) for _ in range(6)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(found, [expected] * 60)


class TestErrors(unittest.TestCase):
    def test_variable_errors(self):
        m = Model()
        for call, error in ((lambda: m.int_var(3, 1), ValueError), (lambda: m.int_var(0, 2**53), ValueError),
                            (lambda: m.int_var(-(2**53), 0), ValueError), (lambda: m.int_var(0, 2**53), ValueError),
                            (lambda: m.int_var([]), ValueError), (lambda: m.int_var([1, 2**53]), ValueError),
                            (lambda: m.int_var(0.5, 2), TypeError), (lambda: m.int_var("09"), TypeError),
                            (lambda: m.int_var(["a"]), TypeError), (lambda: m.int_var(0), TypeError),
                            (lambda: m.int_var(True, 2), TypeError), (lambda: m.int_var(0, 1, name=3), TypeError),
                            (lambda: m.int_var(0, 10**30), ValueError), (lambda: m.int_vars(-1, 0, 1), ValueError)):
            with self.assertRaises(error):
                call()
        self.assertEqual(m.variables, [])

    def test_constraint_errors(self):
        m = Model()
        x, y = m.int_var(0, 3), m.int_var(0, 3)
        b = m.bool_var()
        other = Model().int_var(0, 1)
        for call, error in ((lambda: m.add(True), TypeError), (lambda: m.add(5), TypeError),
                            (lambda: m.add(x), TypeError), (lambda: m.add(x + other <= 1), ValueError),
                            (lambda: m.add(other <= 1), ValueError), (lambda: m.reify(x, y <= 1), ValueError),
                            (lambda: m.reify(3, y <= 1), TypeError), (lambda: m.imply(b, 3), TypeError),
                            (lambda: m.add(2**62 * x <= 1), ValueError), (lambda: m.add(x <= 2**62), ValueError),
                            (lambda: m.all_different(x), TypeError), (lambda: m.all_different([x, 3]), TypeError),
                            (lambda: m.all_different([x, other]), ValueError),
                            (lambda: m.all_different([x, y], "bounds"), ValueError),
                            (lambda: m.all_different([x, y], offsets=[1]), ValueError),
                            (lambda: m.all_different([x, y], offsets=[2**53, 0]), ValueError),
                            (lambda: m.element(x, [], y), ValueError), (lambda: m.element(x, ["a"], y), TypeError),
                            (lambda: m.element(x, [1], 2), TypeError), (lambda: m.table([], [()]), ValueError),
                            (lambda: m.table([x, y], [(1,)]), ValueError), (lambda: m.table([x], [("a",)]), TypeError),
                            (lambda: m.clause([x]), ValueError), (lambda: m.minimum(x, []), ValueError),
                            (lambda: m.maximum(1, [x]), TypeError), (lambda: m.abs(x, None), TypeError),
                            (lambda: m.times(x, y, "z"), TypeError), (lambda: m.count([x], 2**53, y), ValueError),
                            (lambda: m.count([x], 1.0, y), TypeError), (lambda: m.minimize(x * 1.5), TypeError),
                            (lambda: m.maximize(other), ValueError), (lambda: m.minimize("x"), TypeError)):
            with self.assertRaises(error):
                call()
        self.assertEqual(csp.solve(m).status, "satisfiable")  # nothing was posted

    def test_solve_errors(self):
        m = Model()
        m.int_var(0, 1)
        for kwargs, error in (({"var_heuristic": "random"}, ValueError), ({"value_heuristic": "median"}, ValueError),
                              ({"seed": 1.0}, TypeError), ({"max_nodes": -1}, ValueError),
                              ({"max_fails": "x"}, TypeError), ({"restarts": 0}, ValueError),
                              ({"restarts": "yes"}, TypeError), ({"max_nodes": 10**30}, ValueError),
                              ({"lns": 0}, ValueError), ({"lns": "yes"}, TypeError)):
            with self.assertRaises(error):
                csp.solve(m, **kwargs)
        with self.assertRaises(TypeError):
            csp.solve(None)
        with self.assertRaises(TypeError):
            csp.solve(m, "first_fail")
        with self.assertRaises(ValueError):
            csp.solve_all(m, limit=-1)
        with self.assertRaises(ValueError):
            csp.solve_all(m, var_heuristic="x")
        self.assertEqual(csp.solve(m, seed=-1).status, "satisfiable")
        self.assertEqual(m.solve().status, "satisfiable")

    def test_native_errors(self):
        native = _logical.csp_model()
        with self.assertRaises(IndexError):
            native.domain(0)
        with self.assertRaises(ValueError):
            native.linear(5, [], [], 0, 0, None)
        with self.assertRaises(ValueError):
            native.linear(0, [], [], 0, 9, None)
        x = native.int_var(0, 1)
        with self.assertRaises(ValueError):
            native.extremum(3, x, [x])
        with self.assertRaises(ValueError):
            native.linear(0, [x], [], 0, 0, None)
        with self.assertRaises(TypeError):
            native.linear(1, [x], [1], 0, 0, None)
        with self.assertRaises(ValueError):
            _logical.csp_solve(native, 9, 0, 0, False, 100, None, None, None)
        with self.assertRaises(ValueError):
            _logical.csp_solve(native, 0, 9, 0, False, 100, None, None, None)
        with self.assertRaises(TypeError):
            _logical.csp_solve(object(), 0, 0, 0, False, 100, None, None, None)
        with self.assertRaises(TypeError):
            _logical.CspModel()
        with self.assertRaises(TypeError):
            _logical.CspEnumeration(native, 0, 0, 0, None, None).__init__(native, 0, 0, 0, None, None)


@unittest.skipIf(cp_model is None, "OR-Tools is not installed")
class TestAgainstCPSAT(unittest.TestCase):
    def test_random_models(self):
        rng = random.Random(42)
        for _ in range(120):
            n = rng.randint(1, 6)
            ours, theirs = Model(), cp_model.CpModel()
            bounds = [(lo, lo + rng.randint(0, 6)) for lo in (rng.randint(-4, 2) for _ in range(n))]
            xs = [ours.int_var(lo, hi) for lo, hi in bounds]
            ys = [theirs.NewIntVar(lo, hi, f"y{i}") for i, (lo, hi) in enumerate(bounds)]
            for _ in range(rng.randint(0, 4)):
                k = rng.randint(1, n)
                idx = rng.sample(range(n), k)
                coefs = [rng.choice([-3, -2, -1, 1, 2, 3]) for _ in idx]
                rhs = rng.randint(-6, 6)
                rel = rng.choice(["<=", "==", "!="])
                lhs = sum(c * xs[i] for c, i in zip(coefs, idx))
                tl = sum(c * ys[i] for c, i in zip(coefs, idx))
                ours.add({"<=": lhs <= rhs, "==": lhs == rhs, "!=": lhs != rhs}[rel])
                theirs.Add({"<=": tl <= rhs, "==": tl == rhs, "!=": tl != rhs}[rel])
            if rng.random() < 0.5 and n > 1:
                ours.all_different(xs)
                theirs.AddAllDifferent(ys)
            objective = rng.random() < 0.5
            if objective:
                coefs = [rng.randint(-3, 3) for _ in range(n)]
                ours.maximize(sum(c * x for c, x in zip(coefs, xs)))
                theirs.Maximize(sum(c * y for c, y in zip(coefs, ys)))
            solver = cp_model.CpSolver()
            solver.parameters.num_workers = 1
            # Its own SIGINT handler would leave SIG_DFL behind it (ortools/util/sigint.cc), and a later Ctrl-C test
            # would end the process instead of raising KeyboardInterrupt.
            solver.parameters.catch_sigint_signal = False
            status = solver.Solve(theirs)
            r = csp.solve(ours)
            feasible = status in (cp_model.OPTIMAL, cp_model.FEASIBLE)
            self.assertEqual(r.status in ("optimal", "satisfiable"), feasible)
            if feasible and objective:
                self.assertEqual(r.status, "optimal")
                self.assertEqual(r.objective, round(solver.ObjectiveValue()))


@unittest.skipIf(python_constraint is None, "python-constraint is not installed")
class TestAgainstPythonConstraint(unittest.TestCase):
    def test_solution_counts(self):
        rng = random.Random(7)
        for _ in range(60):
            n = rng.randint(1, 4)
            ours = Model()
            problem = python_constraint.Problem()
            xs = [ours.int_var(0, 3) for _ in range(n)]
            for i in range(n):
                problem.addVariable(i, list(range(4)))
            for _ in range(rng.randint(0, 3)):
                i, j = rng.randrange(n), rng.randrange(n)
                a, c = rng.randint(-2, 2), rng.randint(-3, 3)
                ours.add(xs[i] + a * xs[j] <= c)
                if i != j:
                    problem.addConstraint(lambda u, v, a=a, c=c: u + a * v <= c, (i, j))
                else:
                    problem.addConstraint(lambda u, a=a, c=c: u + a * u <= c, (i,))
            if n > 1 and rng.random() < 0.5:
                ours.all_different(xs)
                problem.addConstraint(python_constraint.AllDifferentConstraint())
            self.assertEqual(len(list(csp.solve_all(ours))), len(problem.getSolutions()))


class TestSurface(unittest.TestCase):
    def test_public_names_and_stub(self):
        for name in csp.__all__:
            self.assertTrue(hasattr(csp, name), name)
        self.assertIs(logical.csp, csp)
        with open(os.path.join(os.path.dirname(csp.__file__), "csp.pyi"), encoding="utf-8") as f:
            stub = ast.parse(f.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        self.assertTrue(set(csp.__all__) <= declared)
        model = next(node for node in stub.body if isinstance(node, ast.ClassDef) and node.name == "Model")
        stub_methods = {node.name for node in model.body if isinstance(node, ast.FunctionDef)}
        runtime = {name for name in dir(Model) if not name.startswith("_")} | {"__init__"}
        self.assertEqual(stub_methods, runtime)


if __name__ == "__main__":
    unittest.main()

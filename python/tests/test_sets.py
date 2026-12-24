"""logical.sets: relations (shape, pairs, properties, closures, equivalences, orders) against brute force on random
relations, the counts exact at every size (against math and brute-force recurrences), the enumerators against
itertools, and every refusal a Python exception, never a crash."""
import ast
import itertools
import math
import os
import random
import threading
import unittest

import logical
from logical import _logical, sets
from logical.sets import Relation


def random_relation(rng, n, density=None):
    density = rng.random() if density is None else density
    return {(a, b) for a in range(n) for b in range(n) if rng.random() < density}


def closure(pairs, n):
    """The transitive closure, by repeated composition."""
    out = set(pairs)
    while True:
        extra = {(a, d) for a, b in out for c, d in out if b == c} - out
        if not extra:
            return out
        out |= extra


def random_order(rng, n):
    """A random partial order: the reflexive transitive closure of a random DAG on a shuffled order."""
    perm = list(range(n))
    rng.shuffle(perm)
    dag = {(perm[i], perm[j]) for i in range(n) for j in range(i + 1, n) if rng.random() < 0.3}
    return closure(dag, n) | {(a, a) for a in range(n)}


class TestRelation(unittest.TestCase):
    def test_shape_and_pairs(self):
        r = Relation(3, [(0, 1), (1, 2), (0, 1)])
        self.assertEqual(r.n, 3)
        self.assertEqual(r.m, 3)
        self.assertTrue(r.is_homogeneous())
        self.assertEqual(len(r), 2)
        self.assertEqual(r.pairs(), [(0, 1), (1, 2)])
        self.assertEqual(list(r), [(0, 1), (1, 2)])
        self.assertIn((0, 1), r)
        self.assertNotIn((1, 0), r)
        for absent in ((5, 0), (-1, 0), ("a", 0), (0,), None, (True, 1), (0, 10**30)):
            self.assertNotIn(absent, r)
        self.assertEqual(r.successors(0), {1})
        self.assertEqual(r.predecessors(2), {1})
        self.assertEqual(r.domain(), {0, 1})
        self.assertEqual(r.range(), {1, 2})
        self.assertEqual(r.image([0, 1]), {1, 2})
        self.assertEqual(r.preimage({2}), {1})
        self.assertEqual(repr(r), "Relation(3, [(0, 1), (1, 2)])")

    def test_heterogeneous(self):
        r = Relation(2, [(0, 4), (1, 0)], m=5)
        self.assertEqual((r.n, r.m), (2, 5))
        self.assertFalse(r.is_homogeneous())
        self.assertEqual(r.inverse().pairs(), [(0, 1), (4, 0)])
        self.assertTrue(r.is_function())
        self.assertFalse(r.is_surjective())
        self.assertEqual(repr(r), "Relation(2, m=5, [(0, 4), (1, 0)])")
        with self.assertRaises(ValueError):
            r.is_reflexive()
        with self.assertRaises(ValueError):
            r.transitive_closure()
        with self.assertRaises(ValueError):
            r.compose(r)
        self.assertEqual(r.compose(Relation(5, [(4, 1)], m=2)).pairs(), [(0, 1)])

    def test_constructors(self):
        self.assertEqual(Relation.identity(3).pairs(), [(0, 0), (1, 1), (2, 2)])
        self.assertEqual(len(Relation.universal(2, 3)), 6)
        self.assertEqual(len(Relation.universal(3)), 9)
        e = Relation.from_partition(4, [[0, 2], [1], [3]])
        self.assertTrue(e.is_equivalence())
        self.assertEqual(e.equivalence_classes(), [{0, 2}, {1}, {3}])
        self.assertEqual(Relation.from_labels([5, 1, 5]), Relation.from_partition(3, [{0, 2}, {1}]))
        with self.assertRaises(ValueError):
            Relation.from_partition(3, [[0], [0, 1, 2]])
        with self.assertRaises(ValueError):
            Relation.from_partition(3, [[0]])
        with self.assertRaises(IndexError):
            Relation.from_partition(2, [[0, 2]])
        with self.assertRaises(ValueError):
            Relation.from_labels([-1])
        with self.assertRaises(TypeError):
            Relation.from_partition(2, ["01"])

    def test_operators_and_hashing(self):
        a = Relation(3, [(0, 1)])
        b = Relation(3, [(1, 2)])
        self.assertEqual((a | b).pairs(), [(0, 1), (1, 2)])
        self.assertEqual(len(a & b), 0)
        self.assertEqual(a, Relation(3, [(0, 1)]))
        self.assertNotEqual(a, Relation(4, [(0, 1)]))
        self.assertEqual(hash(a), hash(Relation(3, [(0, 1)])))
        self.assertEqual(len({a, Relation(3, [(0, 1)]), b}), 2)
        self.assertEqual(a.__eq__(5), NotImplemented)
        self.assertEqual(a.__or__(5), NotImplemented)
        self.assertEqual(a.__and__(5), NotImplemented)
        with self.assertRaises(ValueError):
            a | Relation(2)
        with self.assertRaises(TypeError):
            a.compose([(1, 2)])

    def test_construction_errors(self):
        for make, error in ((lambda: Relation(-1), ValueError), (lambda: Relation(2**40), ValueError),
                            (lambda: Relation(2, [(0, 2)]), IndexError), (lambda: Relation(2, [(-1, 0)]), IndexError),
                            (lambda: Relation(2, [(0, 1, 1)]), ValueError), (lambda: Relation(2, [(0,)]), ValueError),
                            (lambda: Relation(2, [5]), TypeError), (lambda: Relation(2, 5), TypeError),
                            (lambda: Relation(2, [("a", 0)]), TypeError), (lambda: Relation(2, [(0.0, 1)]), TypeError),
                            (lambda: Relation(1.5), TypeError), (lambda: Relation(None), TypeError),
                            (lambda: Relation(2, [(0, 1)], m=-1), ValueError),
                            (lambda: Relation(2, [(0, 1)], m=1), IndexError)):
            with self.assertRaises(error):
                make()
        r = Relation(2, [(0, 1)])
        for call, error in ((lambda: r.successors(2), IndexError), (lambda: r.predecessors(-1), IndexError),
                            (lambda: r.image([2]), IndexError), (lambda: r.image(3), TypeError),
                            (lambda: r.image("01"), TypeError), (lambda: r.successors("0"), TypeError)):
            with self.assertRaises(error):
                call()

    def test_native_errors(self):
        native = _logical.Relation(2, [])
        with self.assertRaises(TypeError):
            native.__init__(2, [])
        with self.assertRaises(TypeError):
            native.compose(5)
        uninitialised = _logical.Relation.__new__(_logical.Relation)
        with self.assertRaises(TypeError):
            uninitialised.pairs()
        self.assertEqual(native == native, True)
        self.assertEqual(native.__eq__(3), NotImplemented)
        self.assertNotEqual(native, uninitialised)

    def test_properties_against_brute_force(self):
        rng = random.Random(1)
        for _ in range(300):
            n = rng.randint(0, 6)
            pairs = random_relation(rng, n)
            r = Relation(n, pairs)
            u = range(n)
            reflexive = all((a, a) in pairs for a in u)
            symmetric = all((b, a) in pairs for a, b in pairs)
            antisymmetric = all(a == b or (b, a) not in pairs for a, b in pairs)
            transitive = closure(pairs, n) == pairs
            connex = all((a, b) in pairs or (b, a) in pairs for a in u for b in u)
            self.assertEqual(r.is_reflexive(), reflexive)
            self.assertEqual(r.is_irreflexive(), all((a, a) not in pairs for a in u))
            self.assertEqual(r.is_symmetric(), symmetric)
            self.assertEqual(r.is_antisymmetric(), antisymmetric)
            self.assertEqual(r.is_asymmetric(), all((b, a) not in pairs for a, b in pairs))
            self.assertEqual(r.is_transitive(), transitive)
            self.assertEqual(r.is_connex(), connex)
            self.assertEqual(r.is_equivalence(), reflexive and symmetric and transitive)
            self.assertEqual(r.is_preorder(), reflexive and transitive)
            self.assertEqual(r.is_partial_order(), reflexive and antisymmetric and transitive)
            self.assertEqual(r.is_total_order(), reflexive and antisymmetric and transitive and connex)
            images = [{b for a2, b in pairs if a2 == a} for a in u]
            preimages = [{a for a, b2 in pairs if b2 == b} for b in u]
            self.assertEqual(r.is_functional(), all(len(i) <= 1 for i in images))
            self.assertEqual(r.is_left_total(), all(len(i) >= 1 for i in images))
            self.assertEqual(r.is_function(), all(len(i) == 1 for i in images))
            self.assertEqual(r.is_injective(), all(len(p) <= 1 for p in preimages))
            self.assertEqual(r.is_surjective(), all(len(p) >= 1 for p in preimages))
            self.assertEqual(r.is_bijective(), all(len(i) == 1 for i in images) and all(len(p) == 1 for p in preimages))
            self.assertEqual(set(r.transitive_closure()), closure(pairs, n))
            self.assertEqual(set(r.reflexive_closure()), pairs | {(a, a) for a in u})
            self.assertEqual(set(r.symmetric_closure()), pairs | {(b, a) for a, b in pairs})
            self.assertEqual(set(r.reflexive_transitive_closure()), closure(pairs, n) | {(a, a) for a in u})
            self.assertEqual(set(r.inverse()), {(b, a) for a, b in pairs})
            s = random_relation(rng, n)
            self.assertEqual(set(r.compose(Relation(n, s))), {(a, d) for a, b in pairs for c, d in s if b == c})

    def test_equivalence_classes(self):
        rng = random.Random(2)
        for _ in range(100):
            n = rng.randint(0, 9)
            labels = [rng.randrange(4) for _ in range(n)]
            r = Relation(n, [(a, b) for a in range(n) for b in range(n) if labels[a] == labels[b]])
            expected = []
            for a in range(n):
                block = {b for b in range(n) if labels[b] == labels[a]}
                if block not in expected:
                    expected.append(block)
            self.assertEqual(sets.equivalence_classes(r), expected)
            self.assertEqual(r.equivalence_classes(), expected)
        with self.assertRaises(ValueError):
            sets.equivalence_classes(Relation(2, [(0, 1)]))
        with self.assertRaises(TypeError):
            sets.equivalence_classes([(0, 0)])


class TestOrders(unittest.TestCase):
    def test_divisibility(self):
        divides = sets.Relation(7, [(a, b) for a in range(1, 7) for b in range(1, 7) if b % a == 0])
        self.assertFalse(divides.is_partial_order())
        order = divides.reflexive_closure()
        self.assertEqual(sets.hasse_diagram(order).pairs(), [(1, 2), (1, 3), (1, 5), (2, 4), (2, 6), (3, 6)])
        self.assertEqual(order.hasse_diagram(), sets.hasse_diagram(order))
        self.assertEqual(sets.minimal_elements(order), {0, 1})
        self.assertEqual(sets.maximal_elements(order, [1, 2, 3]), {2, 3})
        self.assertEqual(sets.least_element(order, [1, 2, 4]), 1)
        self.assertIsNone(sets.least_element(order))
        self.assertEqual(sets.greatest_element(order, [1, 2, 4]), 4)
        self.assertEqual(sets.upper_bounds(order, [2, 3]), {6})
        self.assertEqual(sets.lower_bounds(order, [4, 6]), {1, 2})
        self.assertEqual(sets.supremum(order, [2, 3]), 6)
        self.assertEqual(sets.infimum(order, [4, 6]), 2)
        self.assertIsNone(sets.supremum(order, [4, 6]))
        self.assertFalse(sets.is_lattice(order))
        self.assertTrue(sets.is_chain(order, [1, 2, 4]))
        self.assertFalse(sets.is_chain(order))
        self.assertTrue(sets.is_antichain(order, [4, 5, 6]))
        self.assertEqual(len(sets.longest_chain(order)), 3)
        self.assertEqual(len(sets.maximum_antichain(order)), len(sets.minimum_chain_partition(order)))
        with self.assertRaises(ValueError):
            sets.hasse_diagram(divides)
        with self.assertRaises(IndexError):
            sets.minimal_elements(order, [7])
        with self.assertRaises(TypeError):
            sets.minimal_elements(order, "12")
        with self.assertRaises(TypeError):
            sets.minimal_elements([(0, 0)])

    def test_random_orders_against_brute_force(self):
        rng = random.Random(3)
        for _ in range(150):
            n = rng.randint(0, 8)
            pairs = random_order(rng, n)
            order = Relation(n, pairs)
            self.assertTrue(order.is_partial_order())
            le = lambda a, b: (a, b) in pairs  # noqa: E731
            hasse = {(a, b) for a, b in pairs if a != b
                     and not any(c not in (a, b) and le(a, c) and le(c, b) for c in range(n))}
            self.assertEqual(set(sets.hasse_diagram(order)), hasse)
            subset = {a for a in range(n) if rng.random() < 0.5}
            minimal = {a for a in subset if not any(b != a and le(b, a) for b in subset)}
            self.assertEqual(sets.minimal_elements(order, subset), minimal)
            maximal = {a for a in subset if not any(b != a and le(a, b) for b in subset)}
            self.assertEqual(sets.maximal_elements(order, subset), maximal)
            upper = {u for u in range(n) if all(le(a, u) for a in subset)}
            self.assertEqual(sets.upper_bounds(order, subset), upper)
            least_upper = [u for u in upper if all(le(u, v) for v in upper)]
            self.assertEqual(sets.supremum(order, subset), least_upper[0] if least_upper else None)
            chain = all(le(a, b) or le(b, a) for a in subset for b in subset)
            self.assertEqual(sets.is_chain(order, subset), chain)
            extension = sets.linear_extension(order)
            position = {v: i for i, v in enumerate(extension)}
            self.assertEqual(sorted(extension), list(range(n)))
            self.assertTrue(all(position[a] <= position[b] for a, b in pairs))
            longest = sets.longest_chain(order)
            self.assertTrue(all(le(longest[i], longest[i + 1]) for i in range(len(longest) - 1)))
            height = max((len(c) for k in range(n + 1) for c in itertools.combinations(range(n), k)
                          if all(le(a, b) or le(b, a) for a in c for b in c)), default=0) if n <= 7 else len(longest)
            self.assertEqual(len(longest), height)
            chains = sets.minimum_chain_partition(order)
            antichain = sets.maximum_antichain(order)
            self.assertEqual(len(chains), len(antichain))  # Dilworth
            self.assertEqual(sorted(v for c in chains for v in c), list(range(n)))
            self.assertTrue(sets.is_antichain(order, antichain))
            lattice = all(sets.supremum(order, [a, b]) is not None and sets.infimum(order, [a, b]) is not None
                          for a in range(n) for b in range(n))
            self.assertEqual(sets.is_lattice(order), lattice)

    def test_linear_extension_refuses_a_cycle(self):
        with self.assertRaises(ValueError):
            sets.linear_extension(Relation(2, [(0, 1), (1, 0)]))
        self.assertEqual(sets.linear_extension(Relation(3, [(2, 0), (0, 0)])), [1, 2, 0])


class TestCounting(unittest.TestCase):
    @staticmethod
    def stirling(n, k):
        return sum((-1) ** i * math.comb(k, i) * (k - i) ** n for i in range(k + 1)) // math.factorial(k)

    def test_exact_at_every_size(self):
        for n in range(0, 70):
            self.assertEqual(sets.factorial(n), math.factorial(n))
            self.assertEqual(sets.bell(n), sum(self.stirling(n, k) for k in range(n + 1)))
            for k in range(0, n + 3):
                self.assertEqual(sets.binomial(n, k), math.comb(n, k))
                self.assertEqual(sets.stirling2(n, k), self.stirling(n, k) if k <= n else 0)
        self.assertEqual(sets.binomial(10**30, 2), math.comb(10**30, 2))
        self.assertEqual(sets.bell(0), 1)
        self.assertEqual(sets.stirling2(0, 0), 1)

    def test_errors(self):
        for f, args in ((sets.binomial, (-1, 2)), (sets.binomial, (3, -1)), (sets.factorial, (-5,)),
                        (sets.stirling2, (-1, 0)), (sets.bell, (-1,))):
            with self.assertRaises(ValueError):
                f(*args)
        for f, args in ((sets.binomial, (1.0, 2)), (sets.factorial, ("3",)), (sets.bell, (None,)),
                        (sets.stirling2, (True, 1))):
            with self.assertRaises(TypeError):
                f(*args)
        with self.assertRaises(OverflowError):
            _logical.sets_factorial(21)
        with self.assertRaises(OverflowError):
            _logical.sets_binomial(10**30, 2)
        with self.assertRaises(ValueError):
            _logical.sets_bell(-1)


class TestEnumerators(unittest.TestCase):
    def test_against_itertools(self):
        for n in range(0, 7):
            items = "abcdefg"[:n]
            for r in range(0, n + 2):
                self.assertEqual(list(sets.combinations(n, r)), list(itertools.combinations(range(n), r)))
                self.assertEqual(list(sets.combinations(items, r)), list(itertools.combinations(items, r)))
            self.assertEqual(list(sets.permutations(n)), list(itertools.permutations(range(n))))
            self.assertEqual(list(sets.permutations(items)), list(itertools.permutations(items)))
            self.assertEqual(list(sets.product(n, items)), list(itertools.product(range(n), items)))
            self.assertEqual(list(sets.product(items, repeat=2)), list(itertools.product(items, repeat=2)))
        self.assertEqual(list(sets.product()), [()])
        self.assertEqual(list(sets.product(3, 0)), [])

    def test_power_set(self):
        for n in range(0, 9):
            subsets = list(sets.power_set(n))
            self.assertEqual(len(subsets), 2**n)
            self.assertEqual(subsets[:2], [(), (0,)] if n else [()])
            self.assertEqual(sorted(subsets), sorted(c for k in range(n + 1) for c in itertools.combinations(range(n), k)))
            gray = list(sets.power_set(n, "gray"))
            self.assertEqual(sorted(gray), sorted(subsets))
            self.assertTrue(all(len(set(a) ^ set(b)) == 1 for a, b in zip(gray, gray[1:])))
        self.assertEqual(list(sets.power_set("ab")), [(), ("a",), ("b",), ("a", "b")])
        with self.assertRaises(ValueError):
            sets.power_set(64)
        with self.assertRaises(ValueError):
            sets.power_set(3, "lex")

    def test_set_partitions(self):
        for n in range(0, 9):
            partitions = list(sets.set_partitions(n))
            self.assertEqual(len(partitions), sets.bell(n))
            self.assertEqual(len({tuple(map(tuple, p)) for p in partitions}), len(partitions))
            for p in partitions:
                self.assertEqual(sorted(v for block in p for v in block), list(range(n)))
            for k in range(0, n + 1):
                self.assertEqual(len(list(sets.set_partitions(n, k))), sets.stirling2(n, k))
        self.assertEqual(list(sets.set_partitions("ab")), [[["a", "b"]], [["a"], ["b"]]])

    def test_long_enumerations_cross_batches(self):
        self.assertEqual(sum(1 for _ in sets.permutations(8)), 40320)
        self.assertEqual(sum(1 for _ in sets.combinations(20, 4)), math.comb(20, 4))
        it = sets.combinations(30, 2)
        self.assertEqual(next(it), (0, 1))
        self.assertEqual(len(list(it)), math.comb(30, 2) - 1)

    def test_errors_are_eager(self):
        for call, error in ((lambda: sets.combinations(-1, 2), ValueError), (lambda: sets.combinations(3, -1), ValueError),
                            (lambda: sets.combinations(None, 1), TypeError), (lambda: sets.combinations(3, 1.0), TypeError),
                            (lambda: sets.permutations(True), TypeError), (lambda: sets.permutations(2**40), ValueError),
                            (lambda: sets.set_partitions(3, -1), ValueError), (lambda: sets.product(3, repeat=-1), ValueError),
                            (lambda: sets.product(-2), ValueError), (lambda: sets.product(None), TypeError),
                            (lambda: sets.power_set(1.5), TypeError)):
            with self.assertRaises(error):
                call()
        with self.assertRaises(ValueError):
            _logical.CombinationEnumerator(3, 2).take(-1)
        e = _logical.PermutationEnumerator(3)
        with self.assertRaises(TypeError):
            e.__init__(3)
        self.assertEqual(e.take(0), [])
        self.assertEqual(len(e.take(100)), 6)
        self.assertEqual(e.take(5), [])

    def test_iterators_in_threads(self):
        results = []

        def work():
            results.append(sum(1 for _ in sets.set_partitions(9)))

        threads = [threading.Thread(target=work) for _ in range(6)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(results, [sets.bell(9)] * 6)


class TestSurface(unittest.TestCase):
    def test_public_names_and_stub(self):
        for name in sets.__all__:
            self.assertTrue(hasattr(sets, name), name)
        self.assertIs(logical.sets, sets)
        with self.assertRaises(AttributeError):
            logical.nothing  # pylint: disable=pointless-statement
        here = os.path.dirname(sets.__file__)
        with open(os.path.join(here, "sets.pyi"), encoding="utf-8") as f:
            stub = ast.parse(f.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        self.assertTrue(set(sets.__all__) <= declared)
        relation = next(node for node in stub.body if isinstance(node, ast.ClassDef) and node.name == "Relation")
        stub_methods = {node.name for node in relation.body if isinstance(node, ast.FunctionDef)}
        runtime = {name for name in dir(Relation) if not name.startswith("_")}
        self.assertEqual({m for m in stub_methods if not m.startswith("_")}, runtime)

    def test_typed_package(self):
        here = os.path.dirname(logical.__file__)
        for name in ("py.typed", "__init__.pyi", "_logical.pyi", "sat.pyi", "graph.pyi", "sets.pyi", "csp.pyi",
                     "logic.pyi", "asp.pyi"):
            self.assertTrue(os.path.isfile(os.path.join(here, name)), name)

    def test_docstring_example(self):
        self.assertEqual(sets.bell(10), 115975)
        self.assertEqual(list(sets.combinations("abcd", 2)), list(itertools.combinations("abcd", 2)))


if __name__ == "__main__":
    unittest.main()

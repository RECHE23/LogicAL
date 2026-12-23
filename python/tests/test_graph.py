"""logical.graph: construction from every input shape (vertex count and edges, networkx graphs, adjacency dicts,
labelled edge lists), every algorithm on hand-checked cases and against networkx on random graphs (where importable),
labels carried through, and every refusal a Python exception, never a crash."""
import _thread
import ast
import itertools
import os
import random
import threading
import time
import unittest

import logical
from logical import _logical, graph
from logical.graph import DiGraph, Graph

try:
    import networkx as nx
except ImportError:  # pragma: no cover - the oracle is optional
    nx = None

try:
    import numpy as np
except ImportError:  # pragma: no cover
    np = None


def random_edges(rng, n, m, wmin=1, wmax=20, loops=False):
    edges = []
    for _ in range(m):
        u = rng.randrange(n)
        v = rng.randrange(n)
        if u == v and not loops:
            continue
        edges.append((u, v, rng.randint(wmin, wmax)))
    return edges


def to_nx(n, edges, directed, multi=True):
    g = (nx.MultiDiGraph() if directed else nx.MultiGraph()) if multi else (nx.DiGraph() if directed else nx.Graph())
    g.add_nodes_from(range(n))
    g.add_weighted_edges_from(edges)
    return g


class TestConstruction(unittest.TestCase):
    def test_vertex_count_and_edges(self):
        g = Graph(4, [(0, 1), (1, 2, 5), [2, 3]])
        self.assertEqual(len(g), 4)
        self.assertEqual(g.number_of_nodes(), 4)
        self.assertEqual(g.number_of_edges(), 3)
        self.assertEqual(g.nodes, [0, 1, 2, 3])
        self.assertEqual(g.edges(), [(0, 1), (1, 2), (2, 3)])
        self.assertEqual(g.edges(weights=True), [(0, 1, 1), (1, 2, 5), (2, 3, 1)])
        self.assertEqual(g.neighbors(1), [0, 2])
        self.assertEqual(g.degree(1), 2)
        self.assertEqual(g.degree(), {0: 1, 1: 2, 2: 2, 3: 1})
        self.assertTrue(g.has_node(3))
        self.assertNotIn(4, g)
        self.assertNotIn("a", g)
        self.assertEqual(list(g), [0, 1, 2, 3])
        self.assertFalse(g.is_directed())
        self.assertEqual(repr(g), "Graph(4 vertices, 3 edges)")

    def test_weights_argument(self):
        g = DiGraph(3, [(0, 1), (1, 2)], weights=[4, -7])
        self.assertEqual(g.edges(weights=True), [(0, 1, 4), (1, 2, -7)])
        self.assertTrue(g.is_directed())
        self.assertEqual(g.neighbors(0), [1])
        self.assertEqual(g.successors(1), [2])
        self.assertEqual(g.degree(2), 0)

    def test_empty_and_self_loops_and_parallel_edges(self):
        self.assertEqual(len(Graph()), 0)
        self.assertEqual(Graph(0).edges(), [])
        g = Graph(2, [(0, 0), (0, 1), (0, 1)])
        self.assertEqual(g.degree(0), 4)
        self.assertEqual(g.neighbors(0), [0, 0, 1, 1])

    def test_adjacency_dict(self):
        g = Graph({"a": ["b", "c"], "b": ["a"], "c": []})
        self.assertEqual(g.nodes, ["a", "b", "c"])
        self.assertEqual(sorted(g.edges()), [("a", "b"), ("a", "c")])  # a-b listed from both ends: once
        h = DiGraph({0: {1: {"weight": 3}}, 1: {2: 4}, 2: {}})
        self.assertEqual(h.edges(weights=True), [(0, 1, 3), (1, 2, 4)])
        self.assertEqual(repr(h), "DiGraph(3 vertices, 2 edges)")
        w = DiGraph({0: {1: {"cost": 3}}}, weight="cost")
        self.assertEqual(w.edges(weights=True), [(0, 1, 3)])

    def test_labelled_edge_list(self):
        g = Graph([("x", "y"), ("y", "z", 2), ("z", "x", {"weight": 3})])
        self.assertEqual(g.nodes, ["x", "y", "z"])
        self.assertEqual(g.edges(weights=True), [("x", "y", 1), ("y", "z", 2), ("z", "x", 3)])
        self.assertIn("labelled", repr(g))
        self.assertEqual(g.neighbors("y"), ["x", "z"])
        self.assertEqual(g.degree(), {"x": 2, "y": 2, "z": 2})

    def test_copy_and_conversions(self):
        g = Graph(3, [(0, 1, 2), (1, 2, 3)])
        self.assertEqual(Graph(g), g)
        d = DiGraph(g)
        self.assertEqual(sorted(d.edges(weights=True)), [(0, 1, 2), (1, 0, 2), (1, 2, 3), (2, 1, 3)])
        back = Graph(DiGraph(3, [(0, 1), (2, 1)]))
        self.assertEqual(back.edges(), [(0, 1), (2, 1)])
        self.assertEqual(DiGraph(3, [(0, 1), (2, 1)]).to_undirected(), back)
        self.assertEqual(DiGraph(3, [(0, 1, 5)]).reverse().edges(weights=True), [(1, 0, 5)])
        self.assertNotEqual(g, d)
        self.assertNotEqual(g, Graph(3, [(0, 1, 2)]))
        self.assertEqual(g.__eq__(3), NotImplemented)
        with self.assertRaises(TypeError):
            hash(g)

    def test_integral_float_weights(self):
        self.assertEqual(Graph([(0, 1, 2.0)]).edges(weights=True), [(0, 1, 2)])
        with self.assertRaises(TypeError):
            Graph([(0, 1, 2.5)])
        with self.assertRaises(TypeError):
            Graph([(0, 1, True)])

    @unittest.skipIf(nx is None, "networkx is not installed")
    def test_networkx_graphs(self):
        g = nx.Graph()
        g.add_edge("a", "b", weight=3)
        g.add_edge("b", "c")
        ours = Graph(g)
        self.assertEqual(ours.edges(weights=True), [("a", "b", 3), ("b", "c", 1)])
        self.assertEqual(len(DiGraph(g).edges()), 4)
        d = nx.DiGraph([(0, 1), (1, 2)])
        self.assertEqual(DiGraph(d).edges(), [(0, 1), (1, 2)])
        self.assertEqual(repr(DiGraph(d)), "DiGraph(3 vertices, 2 edges)")  # 0..n-1 in order: no labels kept
        back = ours.to_networkx()
        self.assertEqual(sorted(back.edges(data="weight")), [("a", "b", 3), ("b", "c", 1)])
        self.assertEqual(graph.shortest_path_lengths(g, "a"), {"a": 0, "b": 3, "c": 4})
        m = nx.MultiGraph([(0, 1), (0, 1)])
        self.assertEqual(Graph(m).number_of_edges(), 2)

    @unittest.skipIf(np is None, "NumPy is not installed")
    def test_numpy_integers(self):
        g = Graph(np.int64(3), np.array([[0, 1], [1, 2]]))
        self.assertEqual(g.edges(), [(0, 1), (1, 2)])
        self.assertEqual(graph.bfs(g, np.int32(0)), [0, 1, 2])

    def test_construction_errors(self):
        cases = [
            (lambda: Graph(-1), ValueError),
            (lambda: Graph(2**40), ValueError),
            (lambda: Graph(True), TypeError),
            (lambda: Graph(3, [(0, 3)]), IndexError),
            (lambda: Graph(3, [(-1, 0)]), IndexError),
            (lambda: Graph(3, [(0, 10**30)]), IndexError),
            (lambda: Graph(3, [(0,)]), ValueError),
            (lambda: Graph(3, [(0, 1, 2, 3)]), ValueError),
            (lambda: Graph(3, [(0, 1, 2)], weights=[1]), ValueError),
            (lambda: Graph(3, [(0, 1)], weights=[1, 2]), ValueError),
            (lambda: Graph(3, [(0, 1), (1, 2)], weights=[1]), ValueError),
            (lambda: Graph(3, [(0, 1, 2**63)]), OverflowError),
            (lambda: Graph(3, [(0, 1, "w")]), TypeError),
            (lambda: Graph(3, [(0.0, 1)]), TypeError),
            (lambda: Graph(3, [(True, 1)]), TypeError),
            (lambda: Graph(3, 5), TypeError),
            (lambda: Graph(3, [5]), TypeError),
            (lambda: Graph(3, [(0, 1)], weights=7), TypeError),
            (lambda: Graph(3, [(0, 1)], weights=[None]), TypeError),
            (lambda: Graph(1.5), TypeError),
            (lambda: Graph(None), TypeError),
            (lambda: Graph({"a": 5}), TypeError),
            (lambda: Graph([("a",)]), ValueError),
            (lambda: Graph([5]), TypeError),
            (lambda: Graph([([1], 2)]), TypeError),
            (lambda: Graph({"a": ["b"]}, [(0, 1)]), TypeError),
            (lambda: Graph(Graph(2), [(0, 1)]), TypeError),
        ]
        for make, error in cases:
            with self.assertRaises(error):
                make()

    def test_native_errors(self):
        with self.assertRaises(TypeError):
            _logical.Graph()
        g = _logical.Graph(2, [])
        with self.assertRaises(TypeError):
            g.__init__(2, [])
        with self.assertRaises(IndexError):
            g.neighbors(2)
        with self.assertRaises(IndexError):
            g.degree(-1)
        with self.assertRaises(TypeError):
            _logical.graph_bfs(object(), 0)
        with self.assertRaises(TypeError):
            _logical.graph_strongly_connected_components(g)
        with self.assertRaises(TypeError):
            _logical.graph_maximum_matching(_logical.DiGraph(1, []))
        with self.assertRaises(ValueError):
            _logical.graph_shortest_paths(g, 0, 7)
        uninitialised = _logical.Graph.__new__(_logical.Graph)
        with self.assertRaises(TypeError):
            uninitialised.edges()
        with self.assertRaises(TypeError):
            _logical.graph_bfs(uninitialised, 0)

    def test_vertex_errors(self):
        g = Graph(3, [(0, 1)])
        h = Graph([("a", "b")])
        for call, error in ((lambda: graph.bfs(g, 3), IndexError), (lambda: graph.bfs(g, -1), IndexError),
                            (lambda: graph.bfs(g, "0"), TypeError), (lambda: graph.bfs(g, None), TypeError),
                            (lambda: graph.bfs(g, 1.0), TypeError), (lambda: graph.bfs(g, True), TypeError),
                            (lambda: graph.bfs(h, "c"), IndexError), (lambda: graph.bfs(h, ["a"]), IndexError),
                            (lambda: g.neighbors(5), IndexError), (lambda: graph.bfs(3, 0), TypeError),
                            (lambda: graph.bfs({0: [1]}, 0), TypeError)):
            with self.assertRaises(error):
                call()


class TestAlgorithms(unittest.TestCase):
    def test_traversals(self):
        g = Graph(6, [(0, 1), (0, 2), (1, 3), (2, 4), (4, 5)])
        self.assertEqual(graph.bfs(g, 0), [0, 1, 2, 3, 4, 5])
        self.assertEqual(graph.bfs_edges(g, 0), [(0, 1), (0, 2), (1, 3), (2, 4), (4, 5)])
        self.assertEqual(graph.dfs_preorder_nodes(g, 0), [0, 1, 3, 2, 4, 5])
        self.assertEqual(graph.dfs_preorder_nodes(Graph(3, [(1, 2)])), [0, 1, 2])

    def test_components(self):
        g = Graph(5, [(0, 1), (3, 4)])
        self.assertEqual(graph.connected_components(g), [{0, 1}, {2}, {3, 4}])
        self.assertEqual(graph.number_connected_components(g), 3)
        self.assertFalse(graph.is_connected(g))
        self.assertTrue(graph.is_connected(Graph(2, [(0, 1)])))
        d = DiGraph(4, [(0, 1), (1, 0), (1, 2)])
        self.assertEqual(graph.weakly_connected_components(d), [{0, 1, 2}, {3}])
        self.assertEqual(graph.connected_components(d), [{0, 1, 2}, {3}])
        self.assertEqual(graph.strongly_connected_components(d), [{2}, {0, 1}, {3}])
        with self.assertRaises(TypeError):
            graph.strongly_connected_components(g)
        with self.assertRaises(TypeError):
            graph.weakly_connected_components(g)

    def test_topological_sort(self):
        d = DiGraph(4, [(2, 1), (1, 0), (3, 0)])
        self.assertEqual(graph.topological_sort(d), [2, 3, 1, 0])
        self.assertTrue(graph.is_directed_acyclic_graph(d))
        self.assertFalse(graph.is_directed_acyclic_graph(Graph(2)))
        loop = DiGraph(2, [(0, 1), (1, 1)])
        self.assertFalse(graph.is_directed_acyclic_graph(loop))
        with self.assertRaises(ValueError):
            graph.topological_sort(loop)
        with self.assertRaises(TypeError):
            graph.topological_sort(Graph(2))

    def test_bipartite(self):
        even = Graph(4, [(0, 1), (1, 2), (2, 3), (3, 0)])
        self.assertTrue(graph.is_bipartite(even))
        self.assertEqual(graph.bipartite_sets(even), ({0, 2}, {1, 3}))
        self.assertIsNone(graph.find_odd_cycle(even))
        odd = Graph(["a", "b", "c", "a"][i:i + 2] for i in range(3))
        self.assertFalse(graph.is_bipartite(odd))
        self.assertEqual(sorted(graph.find_odd_cycle(odd)), ["a", "b", "c"])
        with self.assertRaises(ValueError):
            graph.bipartite_sets(odd)
        self.assertEqual(graph.find_odd_cycle(Graph(1, [(0, 0)])), [0])
        self.assertTrue(graph.is_bipartite(DiGraph(2, [(0, 1), (1, 0)])))

    def test_shortest_paths(self):
        g = DiGraph(5, [(0, 1, 4), (0, 2, 1), (2, 1, 2), (1, 3, 1)])
        self.assertEqual(graph.shortest_path_lengths(g, 0), {0: 0, 1: 3, 2: 1, 3: 4})
        self.assertEqual(graph.shortest_path_lengths(g, 0, "bellman_ford"), {0: 0, 1: 3, 2: 1, 3: 4})
        self.assertEqual(graph.shortest_path_lengths(g, 0, "unweighted"), {0: 0, 1: 1, 2: 1, 3: 2})
        self.assertEqual(graph.shortest_path(g, 0, 3), [0, 2, 1, 3])
        self.assertEqual(graph.shortest_path(g, 0)[3], [0, 2, 1, 3])
        self.assertEqual(graph.shortest_path(g, 0, 0), [0])
        with self.assertRaises(ValueError):
            graph.shortest_path(g, 0, 4)
        self.assertEqual(graph.all_pairs_shortest_path_lengths(g)[2], {2: 0, 1: 2, 3: 3})
        with self.assertRaises(ValueError):
            graph.shortest_path_lengths(g, 0, "astar")
        with self.assertRaises(ValueError):
            graph.shortest_path_lengths(DiGraph(2, [(0, 1, -1)]), 0)  # Dijkstra refuses a negative weight

    def test_negative_cycles(self):
        d = DiGraph(3, [(0, 1, 1), (1, 2, -3), (2, 1, 1)])
        with self.assertRaises(graph.NegativeCycle) as caught:
            graph.shortest_path_lengths(d, 0, "bellman_ford")
        self.assertEqual(sorted(caught.exception.cycle), [1, 2])
        self.assertIsInstance(caught.exception, ValueError)
        with self.assertRaises(graph.NegativeCycle) as caught:
            graph.all_pairs_shortest_path_lengths(d)
        self.assertIsNone(caught.exception.cycle)
        self.assertEqual(graph.shortest_path_lengths(DiGraph(2, [(0, 1, -5)]), 0, "bellman_ford"), {0: 0, 1: -5})
        with self.assertRaises(graph.NegativeCycle):
            graph.shortest_path_lengths(Graph(2, [(0, 1, -5)]), 0, "bellman_ford")

    def test_overflow(self):
        big = 2**62
        d = DiGraph(3, [(0, 1, big), (1, 2, big)])
        for method in ("dijkstra", "bellman_ford"):
            with self.assertRaises(OverflowError):
                graph.shortest_path_lengths(d, 0, method)
        with self.assertRaises(OverflowError):
            graph.all_pairs_shortest_path_lengths(d)
        exact = DiGraph(2, [(0, 1, 2**63 - 1)])
        self.assertEqual(graph.shortest_path_lengths(exact, 0), {0: 0, 1: 2**63 - 1})
        self.assertEqual(graph.all_pairs_shortest_path_lengths(exact)[0], {0: 0, 1: 2**63 - 1})

    def test_minimum_spanning_tree(self):
        g = Graph(4, [(0, 1, 4), (1, 2, 1), (0, 2, 3), (2, 3, 2), (3, 3, -9)])
        for algorithm in ("kruskal", "prim"):
            tree = graph.minimum_spanning_tree(g, algorithm)
            self.assertEqual(sum(w for _, _, w in tree), 6)
            self.assertEqual(len(tree), 3)
        self.assertEqual(graph.minimum_spanning_tree(g), [(1, 2, 1), (2, 3, 2), (0, 2, 3)])
        with self.assertRaises(ValueError):
            graph.minimum_spanning_tree(g, "boruvka")
        with self.assertRaises(TypeError):
            graph.minimum_spanning_tree(DiGraph(2))

    def test_flows(self):
        d = DiGraph(4, [(0, 1, 3), (0, 2, 2), (1, 2, 5), (1, 3, 2), (2, 3, 3)])
        value, flow = graph.maximum_flow(d, 0, 3)
        self.assertEqual(value, 5)
        self.assertEqual(flow[0][1] + flow[0][2], 5)
        self.assertEqual(graph.maximum_flow_value(d, 0, 3), 5)
        cut, (s, t) = graph.minimum_cut(d, 0, 3)
        self.assertEqual(cut, 5)
        self.assertIn(0, s)
        self.assertIn(3, t)
        self.assertEqual(s | t, {0, 1, 2, 3})
        u = Graph(3, [(0, 1, 2), (2, 1, 3)])
        value, flow = graph.maximum_flow(u, 0, 2)
        self.assertEqual(value, 2)
        self.assertEqual(flow[1][2], 2)  # the undirected edge 2-1 carries it from 1 to 2
        with self.assertRaises(ValueError):
            graph.maximum_flow(d, 1, 1)
        with self.assertRaises(ValueError):
            graph.maximum_flow(DiGraph(2, [(0, 1, -1)]), 0, 1)
        with self.assertRaises(OverflowError):
            graph.maximum_flow_value(DiGraph(3, [(0, 2, 2**62), (0, 1, 2**62), (1, 2, 2**62)]), 0, 2)

    def test_matchings(self):
        self.assertEqual(graph.max_bipartite_matching([[0, 1], [0], []]), {0: 1, 1: 0})
        self.assertEqual(graph.max_bipartite_matching({"a": ["x"], "b": ["x", "y"]}), {"a": "x", "b": "y"})
        self.assertEqual(graph.max_bipartite_matching([]), {})
        g = Graph(4, [(0, 2), (0, 3), (1, 2)])
        both = graph.max_bipartite_matching(g, top_nodes=[0, 1])
        self.assertEqual(both, {0: 3, 3: 0, 1: 2, 2: 1})
        with self.assertRaises(TypeError):
            graph.max_bipartite_matching(g)
        with self.assertRaises(ValueError):
            graph.max_bipartite_matching(g, top_nodes=[0, 2])
        with self.assertRaises(IndexError):
            graph.max_bipartite_matching([[-1]])
        with self.assertRaises(TypeError):
            graph.max_bipartite_matching([["x"]])
        with self.assertRaises(TypeError):
            graph.max_bipartite_matching([5])
        with self.assertRaises(ValueError):
            _logical.graph_hopcroft_karp(2, 1, [[0]])
        with self.assertRaises(IndexError):
            _logical.graph_hopcroft_karp(1, 1, [[1]])
        petersen = Graph(10, [(i, (i + 1) % 5) for i in range(5)] + [(i, i + 5) for i in range(5)]
                         + [(5 + i, 5 + (i + 2) % 5) for i in range(5)])
        matching = graph.maximum_matching(petersen)
        self.assertEqual(len(matching), 5)
        self.assertEqual(len({v for e in matching for v in e}), 10)
        self.assertEqual(graph.maximum_matching(Graph(3, [(0, 0), (1, 2)])), {(1, 2)})

    def test_coloring(self):
        g = Graph(5, [(0, 1), (1, 2), (2, 0), (2, 3), (3, 4)])
        for strategy in ("largest_first", "sequential", "saturation_largest_first", "DSATUR",
                         "connected_sequential_bfs", [4, 3, 2, 1, 0]):
            colors = graph.greedy_color(g, strategy)
            self.assertTrue(all(colors[u] != colors[v] for u, v in g.edges()))
            self.assertEqual(max(colors.values()), 2)
        with self.assertRaises(ValueError):
            graph.greedy_color(g, "random")
        with self.assertRaises(ValueError):
            graph.greedy_color(g, [0, 1, 2])
        with self.assertRaises(ValueError):
            graph.greedy_color(g, [0, 0, 1, 2, 3])
        with self.assertRaises(ValueError):
            graph.greedy_color(Graph(1, [(0, 0)]))
        with self.assertRaises(IndexError):
            graph.greedy_color(g, [0, 1, 2, 3, 9])

    def test_cliques(self):
        g = Graph(6, [(0, 1), (0, 2), (1, 2), (2, 3), (3, 4), (4, 5), (3, 5), (2, 4), (2, 5)])
        self.assertEqual(graph.max_clique(g), [2, 3, 4, 5])
        clique, optimal = graph.max_clique_search(g)
        self.assertTrue(optimal)
        clique, optimal = graph.max_clique_search(g, node_limit=0)
        self.assertFalse(optimal)
        self.assertEqual(graph.max_clique(Graph(0)), [])
        with self.assertRaises(ValueError):
            graph.max_clique(g, node_limit=-1)

    def test_ctrl_c_stops_a_clique_search(self):
        # A dense random graph of 300 vertices: its search runs for minutes; Ctrl-C stops it at once.
        rng = random.Random(5)
        dense = Graph(300, [(u, v) for u in range(300) for v in range(u + 1, 300) if rng.random() < 0.9])
        timer = threading.Timer(0.2, _thread.interrupt_main)
        start = time.monotonic()
        timer.start()
        try:
            with self.assertRaises(KeyboardInterrupt):
                graph.max_clique(dense)
        finally:
            timer.cancel()
        self.assertLess(time.monotonic() - start, 10)

    def test_cuts(self):
        g = Graph(5, [(0, 1), (1, 2), (2, 0), (2, 3), (3, 4), (3, 4)])
        self.assertEqual(graph.articulation_points(g), [2, 3])
        self.assertEqual(graph.bridges(g), [(2, 3)])
        labelled = Graph([("a", "b"), ("b", "c")])
        self.assertEqual(graph.articulation_points(labelled), ["b"])
        self.assertEqual(graph.bridges(labelled), [("a", "b"), ("b", "c")])

    def test_euler(self):
        square = Graph(4, [(0, 1), (1, 2), (2, 3), (3, 0)])
        circuit = graph.eulerian_circuit(square)
        self.assertEqual(len(circuit), 4)
        self.assertEqual(circuit[0][0], circuit[-1][1])
        self.assertTrue(graph.is_eulerian(square))
        path = Graph(3, [(0, 1), (1, 2)])
        self.assertFalse(graph.is_eulerian(path))
        with self.assertRaises(ValueError):
            graph.eulerian_circuit(path)
        self.assertEqual(graph.eulerian_path(path), [(0, 1), (1, 2)])
        with self.assertRaises(ValueError):
            graph.eulerian_path(Graph(4, [(0, 1), (2, 3)]))
        self.assertEqual(graph.eulerian_circuit(Graph(3)), [])
        self.assertEqual(graph.eulerian_circuit(DiGraph(2, [(0, 1), (1, 0)])), [(0, 1), (1, 0)])

    def test_transitive_closure(self):
        d = DiGraph(4, [(0, 1), (1, 2), (2, 1)])
        self.assertEqual(graph.transitive_closure(d), {0: {1, 2}, 1: {1, 2}, 2: {1, 2}, 3: set()})
        with self.assertRaises(TypeError):
            graph.transitive_closure(Graph(2))


@unittest.skipIf(nx is None, "networkx is not installed")
class TestAgainstNetworkx(unittest.TestCase):
    """Random graphs, simple ones where networkx's simple graphs are the reference."""

    def cases(self, count, directed, loops=False, wmin=1):
        rng = random.Random(1000 + count + directed)
        for _ in range(count):
            n = rng.randint(1, 30)
            edges = random_edges(rng, n, rng.randint(0, 3 * n), wmin=wmin, loops=loops)
            seen, simple = set(), []
            for u, v, w in edges:
                key = (u, v) if directed else (min(u, v), max(u, v))
                if key not in seen:
                    seen.add(key)
                    simple.append((u, v, w))
            ours = (DiGraph if directed else Graph)(n, simple)
            yield n, simple, ours, to_nx(n, simple, directed, multi=False)

    def test_components_and_orders(self):
        for n, _, ours, theirs in self.cases(80, False):
            self.assertEqual(sorted(map(sorted, graph.connected_components(ours))),
                             sorted(map(sorted, nx.connected_components(theirs))))
            self.assertEqual(graph.is_bipartite(ours), nx.is_bipartite(theirs))
            self.assertEqual(set(graph.articulation_points(ours)), set(nx.articulation_points(theirs)))
            self.assertEqual({frozenset(e) for e in graph.bridges(ours)}, {frozenset(e) for e in nx.bridges(theirs)})
            self.assertEqual(graph.greedy_color(ours), nx.greedy_color(theirs))
            self.assertEqual(len(graph.maximum_matching(ours)), len(nx.max_weight_matching(theirs, maxcardinality=True)))
            self.assertEqual(len(graph.max_clique(ours)), max((len(c) for c in nx.find_cliques(theirs)), default=0))
            self.assertEqual(graph.bfs(ours, 0), [0] + [v for _, v in nx.bfs_edges(theirs, 0)])
            self.assertEqual(graph.dfs_preorder_nodes(ours, 0), list(nx.dfs_preorder_nodes(theirs, 0)))
            mst = graph.minimum_spanning_tree(ours)
            self.assertEqual(sum(w for *_, w in mst), nx.minimum_spanning_tree(theirs).size(weight="weight"))
            colors = graph.greedy_color(ours, "DSATUR")
            self.assertTrue(all(colors[u] != colors[v] for u, v in ours.edges()))

    def test_directed(self):
        for n, _, ours, theirs in self.cases(80, True):
            self.assertEqual(sorted(map(sorted, graph.strongly_connected_components(ours))),
                             sorted(map(sorted, nx.strongly_connected_components(theirs))))
            self.assertEqual(graph.is_directed_acyclic_graph(ours), nx.is_directed_acyclic_graph(theirs))
            if nx.is_directed_acyclic_graph(theirs):
                order = graph.topological_sort(ours)
                position = {v: i for i, v in enumerate(order)}
                self.assertTrue(all(position[u] < position[v] for u, v in ours.edges()))
            closure = graph.transitive_closure(ours)
            reference = nx.transitive_closure(theirs, reflexive=False)
            self.assertEqual(closure, {v: set(reference.successors(v)) for v in range(n)})
            for source in range(min(n, 3)):
                self.assertEqual(graph.shortest_path_lengths(ours, source),
                                 dict(nx.single_source_dijkstra_path_length(theirs, source)))
                self.assertEqual(graph.shortest_path_lengths(ours, source, "unweighted"),
                                 dict(nx.single_source_shortest_path_length(theirs, source)))
            if n > 1:
                self.assertEqual(graph.maximum_flow_value(ours, 0, n - 1),
                                 nx.maximum_flow_value(theirs, 0, n - 1, capacity="weight"))
            self.assertEqual(graph.all_pairs_shortest_path_lengths(ours),
                             {u: dict(d) for u, d in nx.all_pairs_dijkstra_path_length(theirs)})

    def test_bellman_ford_with_negative_weights(self):
        agreed = 0
        for _, _, ours, theirs in self.cases(80, True, wmin=-5):
            try:
                expected = dict(nx.single_source_bellman_ford_path_length(theirs, 0))
            except nx.NetworkXUnbounded:
                with self.assertRaises(graph.NegativeCycle):
                    graph.shortest_path_lengths(ours, 0, "bellman_ford")
                continue
            self.assertEqual(graph.shortest_path_lengths(ours, 0, "bellman_ford"), expected)
            agreed += 1
        self.assertGreater(agreed, 10)

    def test_bipartite_matching(self):
        rng = random.Random(4)
        for _ in range(50):
            left, right = rng.randint(0, 12), rng.randint(1, 12)
            adjacency = [rng.sample(range(right), rng.randint(0, right)) for _ in range(left)]
            g = nx.Graph()
            g.add_nodes_from(("L", i) for i in range(left))
            g.add_nodes_from(("R", j) for j in range(right))
            g.add_edges_from((("L", i), ("R", j)) for i, row in enumerate(adjacency) for j in row)
            expected = len(nx.bipartite.hopcroft_karp_matching(g, [("L", i) for i in range(left)])) // 2
            matching = graph.max_bipartite_matching(adjacency)
            self.assertEqual(len(matching), expected)
            self.assertEqual(len(set(matching.values())), len(matching))
            self.assertTrue(all(j in adjacency[i] for i, j in matching.items()))

    def test_euler_on_networkx_graphs(self):
        for _, _, ours, theirs in self.cases(60, False):
            walk = graph.eulerian_circuit(ours) if graph.is_eulerian(ours) else None
            if walk is not None:
                self.assertEqual(len(walk), theirs.number_of_edges())
                self.assertEqual(sorted(tuple(sorted(e)) for e in walk), sorted(tuple(sorted(e)) for e in theirs.edges()))

    def test_labels_round_trip(self):
        g = nx.les_miserables_graph()
        ours = Graph(g)
        self.assertEqual(set(graph.articulation_points(g)), set(nx.articulation_points(g)))
        self.assertEqual(graph.greedy_color(ours), nx.greedy_color(g))
        source = "Valjean"
        self.assertEqual(graph.shortest_path_lengths(ours, source, "unweighted"),
                         dict(nx.single_source_shortest_path_length(g, source)))


class TestThreads(unittest.TestCase):
    def test_one_graph_shared_by_threads(self):
        rng = random.Random(8)
        g = Graph(3000, random_edges(rng, 3000, 12000))
        expected = (graph.shortest_path_lengths(g, 0), graph.connected_components(g), len(graph.maximum_matching(g)))
        errors = []

        def work():
            for _ in range(3):
                got = (graph.shortest_path_lengths(g, 0), graph.connected_components(g),
                       len(graph.maximum_matching(g)))
                if got != expected:
                    errors.append(got)

        threads = [threading.Thread(target=work) for _ in range(6)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(errors, [])


class TestSurface(unittest.TestCase):
    def test_public_names_and_stub(self):
        for name in graph.__all__:
            self.assertTrue(hasattr(graph, name), name)
        self.assertIs(logical.graph, graph)
        here = os.path.dirname(graph.__file__)
        with open(os.path.join(here, "graph.pyi"), encoding="utf-8") as f:
            stub = ast.parse(f.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        self.assertTrue(set(graph.__all__) <= declared)
        public = {name for name in dir(graph) if not name.startswith("_") and callable(getattr(graph, name))
                  and getattr(getattr(graph, name), "__module__", None) == "logical.graph"}
        self.assertEqual(public, set(graph.__all__))

    def test_native_stub_names(self):
        here = os.path.dirname(_logical.__file__)
        with open(os.path.join(here, "_logical.pyi"), encoding="utf-8") as f:
            stub = ast.parse(f.read())
        declared = {node.name for node in stub.body if isinstance(node, (ast.FunctionDef, ast.ClassDef))}
        runtime = {name for name in dir(_logical) if not name.startswith("__")}
        self.assertEqual(declared, runtime)
        for node in stub.body:
            if isinstance(node, ast.ClassDef) and node.name != "error":
                methods = {f.name for f in node.body if isinstance(f, ast.FunctionDef)} - {"__init__", "__eq__",
                                                                                         "__hash__"}
                actual = {name for name in dir(getattr(_logical, node.name)) if not name.startswith("__")}
                self.assertEqual(methods, actual, node.name)

    def test_docstring_example(self):
        g = Graph(4, [(0, 1), (1, 2, 5), (2, 3)])
        self.assertEqual(graph.shortest_path_lengths(g, 0), {0: 0, 1: 1, 2: 6, 3: 7})
        h = DiGraph({"a": ["b"], "b": ["c"], "c": ["a"]})
        self.assertEqual(graph.strongly_connected_components(h), [{"a", "b", "c"}])


if __name__ == "__main__":
    unittest.main()

"""Comparative fuzzing of LogicAL's graph layer against networkx, with every certificate checked.

Each case draws an operation and a graph — G(n, p) or G(n, m), directed or not, weighted or not, or an adversarial
shape (no vertex, one vertex, self-loops, parallel edges, several components, complete graphs, paths, stars, cycles,
bipartite graphs) — writes it to the driver (fuzz/graph_driver.cpp, whose header documents the format) and checks the
answer: against networkx where networkx computes the same thing (component and strongly connected partitions,
breadth- and depth-first orders, shortest distances, negative cycles, spanning-forest weight, maximum flow value,
matching sizes, clique number, the greedy colouring, bipartiteness, cut vertices and bridges, Euler walks' existence,
transitive closure), and against its certificate everywhere (a path's arcs exist and add up, a flow is feasible and
its cut has its value, a matching is a matching, a colouring is proper, a clique is a clique, an odd cycle is odd, a
walk uses every edge once).

A disagreement prints the seed, the case number and the instance shrunk to fewest edges and vertices, and the
campaign exits with status 1:

    python3 fuzz/graph.py --seed S --iterations N --driver build/fuzz/graph_driver

Without networkx the campaign says so and exits 0 without checking anything.
"""
import argparse
import random
import subprocess
import sys
from oracles import missing

try:
    import networkx as nx
except ImportError:  # pragma: no cover - the oracle is optional
    missing("fuzz/graph.py: networkx is not installed; skipping the graph campaign")

UNDIRECTED_ONLY = {"bipartite", "mst", "matching", "clique", "color", "cuts"}
DIRECTED_ONLY = {"scc", "topo", "closure"}
EITHER = {"bfs", "dfs", "dfsall", "cc", "unweighted", "dijkstra", "bellman", "floyd", "maxflow", "euler"}
OPERATIONS = sorted(UNDIRECTED_ONLY | DIRECTED_ONLY | EITHER | {"hk"})
WITH_SOURCE = {"bfs", "dfs", "unweighted", "dijkstra", "bellman", "maxflow"}


class Instance:
    """One problem: an operation, a graph and its two parameters."""

    def __init__(self, op, directed, n, edges, a=0, b=0):
        self.op, self.directed, self.n, self.edges, self.a, self.b = op, directed, n, list(edges), a, b

    def encode(self):
        lines = [f"{self.op} {int(self.directed)} {self.n} {len(self.edges)} {self.a} {self.b}"]
        lines += [f"{u} {v} {w}" for u, v, w in self.edges]
        return "\n".join(lines) + "\n"

    def __repr__(self):
        return (f"Instance(op={self.op!r}, directed={self.directed}, n={self.n}, a={self.a}, b={self.b}, "
                f"edges={self.edges})")


# --- generators ------------------------------------------------------------------------------------------------------

INT64_MAX = 2 ** 63 - 1
INT64_MIN = -2 ** 63
EXTREME = (INT64_MIN, INT64_MIN + 1, INT64_MIN // 2, -1, 0, 1, 2, INT64_MAX // 2, INT64_MAX - 1, INT64_MAX)
EXTREME_OPS = {"dijkstra", "bellman", "floyd", "mst", "maxflow"}


def fits(value):
    return INT64_MIN <= value <= INT64_MAX


def weights_for(op, rng):
    """A weight drawer suited to `op`: non-negative where negative weights are refused, any sign elsewhere; now and
    then weights at the ends of int64 (and small ones beside them), whose sums only Python's integers keep exact."""
    if op in EXTREME_OPS and rng.random() < 0.3:
        palette = [w for w in EXTREME if w >= 0] if op in ("dijkstra", "maxflow") else list(EXTREME)
        return lambda: rng.choice(palette)
    if op in ("maxflow",):
        return lambda: rng.choice((0, 1, 1, 2, 3, 5, 8, 13))
    if op in ("bellman", "floyd", "mst"):
        return lambda: rng.randint(-4, 12)
    if op == "dijkstra":
        return (lambda: rng.randint(-1, 9)) if rng.random() < 0.05 else (lambda: rng.randint(0, 9))
    return lambda: rng.randint(0, 5)


def shape(rng, n, directed, weight):
    """An edge list: random or adversarial."""
    kind = rng.choice(("gnp", "gnp", "gnm", "gnm", "path", "star", "cycle", "complete", "loops", "multi", "split",
                       "bipartite", "empty"))
    edges = []
    if n == 0:
        return edges
    if kind == "gnp":
        p = rng.choice((0.05, 0.15, 0.3, 0.5, 0.8))
        for u in range(n):
            for v in range(n if directed else u + 1):
                if (directed and u != v or not directed) and rng.random() < p:
                    edges.append((u, v, weight()))
    elif kind == "gnm":
        for _ in range(rng.randint(0, 3 * n)):
            edges.append((rng.randrange(n), rng.randrange(n), weight()))
    elif kind == "path":
        edges = [(v, v + 1, weight()) for v in range(n - 1)]
    elif kind == "star":
        edges = [(0, v, weight()) for v in range(1, n)]
    elif kind == "cycle":
        edges = [(v, (v + 1) % n, weight()) for v in range(n)]
    elif kind == "complete":
        edges = [(u, v, weight()) for u in range(n) for v in range(n) if u != v and (directed or u < v)]
    elif kind == "loops":
        edges = [(v, v, weight()) for v in range(n) if rng.random() < 0.5]
        edges += [(rng.randrange(n), rng.randrange(n), weight()) for _ in range(n)]
    elif kind == "multi":
        for _ in range(rng.randint(1, 2 * n)):
            u, v = rng.randrange(n), rng.randrange(n)
            edges += [(u, v, weight()) for _ in range(rng.randint(1, 3))]
    elif kind == "split":
        half = max(1, n // 2)
        for _ in range(2 * n):
            side = rng.random() < 0.5
            lo, hi = (0, half) if side else (half, n)
            if hi > lo:
                edges.append((rng.randrange(lo, hi), rng.randrange(lo, hi), weight()))
    elif kind == "bipartite":
        half = max(1, n // 2)
        for u in range(half):
            for v in range(half, n):
                if rng.random() < 0.4:
                    edges.append((u, v, weight()) if rng.random() < 0.5 else (v, u, weight()))
    rng.shuffle(edges)
    return edges


def draw(rng):
    """A random instance."""
    op = rng.choice(OPERATIONS)
    if op in UNDIRECTED_ONLY:
        directed = False
    elif op in DIRECTED_ONLY:
        directed = True
    else:
        directed = rng.random() < 0.5
    big = rng.random() < 0.15
    n = rng.choice((0, 1, 2, 3)) if rng.random() < 0.1 else rng.randint(1, 40 if big else 12)
    if op in ("floyd",) and n > 25:
        n = 25
    weight = weights_for(op, rng)
    if op == "hk":
        right = rng.randint(0, 12)
        edges = [(rng.randrange(n), rng.randrange(right), 1) for _ in range(rng.randint(0, 3 * n))] if right else []
        return Instance(op, False, n, edges, right, 0)
    edges = shape(rng, n, directed, weight)
    a = rng.randrange(n) if n else 0
    b = rng.randrange(n) if n else 0
    if op == "maxflow" and n > 1 and rng.random() < 0.9:
        while b == a:
            b = rng.randrange(n)
    if op == "clique":
        a = rng.choice((0, 0, 0, 1, 5, 20))
    if rng.random() < 0.02 and op in WITH_SOURCE:
        a = n  # not a vertex
    return Instance(op, directed, n, edges, a, b)


# --- the oracle and the certificates ---------------------------------------------------------------------------------

class Disagreement(Exception):
    pass


def expect(condition, message):
    if not condition:
        raise Disagreement(message)


def multigraph(inst, weighted=True):
    g = nx.MultiDiGraph() if inst.directed else nx.MultiGraph()
    g.add_nodes_from(range(inst.n))
    for u, v, w in inst.edges:
        g.add_edge(u, v, weight=w)
    return g


def simple(inst):
    """The simple graph with the same adjacency, in the same neighbour order as the driver's arcs."""
    g = nx.DiGraph() if inst.directed else nx.Graph()
    g.add_nodes_from(range(inst.n))
    for u, v, _ in inst.edges:
        g.add_edge(u, v)
    return g


def arcs(inst):
    """Per vertex, its arcs (target, weight, edge index) in the driver's order."""
    out = [[] for _ in range(inst.n)]
    for i, (u, v, w) in enumerate(inst.edges):
        out[u].append((v, w, i))
        if not inst.directed:
            out[v].append((u, w, i))
    return out


def ints(tokens):
    return [int(t) for t in tokens]


def distances(tokens):
    """Distances, "inf" read as None."""
    return [None if t == "inf" else int(t) for t in tokens]


def partition(labels):
    groups = {}
    for v, label in enumerate(labels):
        groups.setdefault(label, set()).add(v)
    return {frozenset(g) for g in groups.values()}


def check_paths(inst, dist, parent, source, expected):
    """Distances equal to `expected` (a dict, absent = unreachable) and a predecessor tree that realises them."""
    out = arcs(inst)
    for v in range(inst.n):
        want = expected.get(v)
        expect(dist[v] == want, f"distance to {v}: {dist[v]} instead of {want}")
        if v == source or want is None:
            expect(parent[v] == -1, f"vertex {v} has a parent")
            continue
        p = parent[v]
        expect(0 <= p < inst.n and any(t == v and dist[p] + w == dist[v] for t, w, _ in out[p]),
               f"parent {p} of {v} is not on a shortest path")


def has_self_loop(inst):
    return any(u == v for u, v, _ in inst.edges)


def representable(inst):
    """Whether every number `inst`'s answer holds fits int64, by Python's exact integers (a negative cycle, which
    may drive a walk below INT64_MIN before it shows, counts as not)."""
    mg = multigraph(inst)
    op = inst.op
    if op == "dijkstra":
        return all(fits(d) for d in nx.single_source_dijkstra_path_length(mg, inst.a).values())
    if op == "bellman":
        try:
            return all(fits(d) for d in nx.single_source_bellman_ford_path_length(mg, inst.a).values())
        except nx.NetworkXUnbounded:
            return False
    if op == "floyd":
        if inst.edges and nx.negative_edge_cycle(mg):
            return False
        return all(d == float("inf") or fits(d) for row in nx.floyd_warshall(mg).values() for d in row.values())
    if op == "mst":
        return fits(sum(d["weight"] for _, _, d in nx.minimum_spanning_edges(mg, keys=False, data=True)))
    return fits(max_flow_value(inst))


def max_flow_value(inst):
    cap = nx.DiGraph()
    cap.add_nodes_from(range(inst.n))
    for u, v, w in inst.edges:
        for x, y in ((u, v),) if inst.directed else ((u, v), (v, u)):
            if x != y:
                old = cap.get_edge_data(x, y, {"capacity": 0})["capacity"]
                cap.add_edge(x, y, capacity=old + w)
    return nx.maximum_flow_value(cap, inst.a, inst.b)


def check(inst, line):
    tokens = line.split()
    op, n = inst.op, inst.n
    if op in WITH_SOURCE and inst.a >= n:
        expect(tokens == ["error", "out_of_range"], f"a source outside the graph answered {line!r}")
        return
    if op == "maxflow" and inst.b >= n:
        expect(tokens == ["error", "out_of_range"], f"a sink outside the graph answered {line!r}")
        return
    if op == "maxflow" and inst.a == inst.b:
        expect(tokens == ["error", "invalid_argument"], f"source == sink answered {line!r}")
        return
    if op == "dijkstra" and any(w < 0 for _, _, w in inst.edges):
        expect(tokens == ["error", "invalid_argument"], f"a negative weight answered {line!r}")
        return
    if op == "color" and has_self_loop(inst):
        expect(tokens == ["error", "invalid_argument"], f"a self-loop answered {line!r}")
        return
    if op in EXTREME_OPS and tokens == ["error", "out_of_range"]:
        expect(not representable(inst), "out_of_range where every answer fits int64")
        return
    expect(not tokens or tokens[0] != "error", f"unexpected {line!r}")
    g = simple(inst)
    if op == "bfs":
        k = int(tokens[0])
        order, dist, parent = ints(tokens[1:1 + k]), distances(tokens[1 + k:1 + k + n]), ints(tokens[1 + k + n:])
        want = [inst.a] + [v for _, v in nx.bfs_edges(g, inst.a)]
        expect(order == want, f"breadth-first order {order} instead of {want}")
        unit = Instance(op, inst.directed, n, [(u, v, 1) for u, v, _ in inst.edges])
        check_paths(unit, dist, parent, inst.a, nx.single_source_shortest_path_length(g, inst.a))
    elif op == "dfs":
        values = ints(tokens)
        want = list(nx.dfs_preorder_nodes(g, inst.a))
        expect(values[1:] == want and values[0] == len(want), f"depth-first order {values[1:]} instead of {want}")
    elif op == "dfsall":
        values = ints(tokens)
        want = list(nx.dfs_preorder_nodes(g))
        expect(values[1:] == want, f"depth-first order {values[1:]} instead of {want}")
    elif op in ("cc", "scc"):
        values = ints(tokens)
        count, labels = values[0], values[1:]
        if op == "scc":
            want = {frozenset(c) for c in nx.strongly_connected_components(g)}
            for u, v, _ in inst.edges:
                expect(labels[u] >= labels[v], f"arc {u}->{v} climbs from component {labels[u]} to {labels[v]}")
        else:
            comps = nx.weakly_connected_components(g) if inst.directed else nx.connected_components(g)
            want = {frozenset(c) for c in comps}
            firsts = [labels.index(c) if c in labels else -1 for c in range(count)]
            expect(firsts == sorted(firsts), "components are not numbered by their smallest vertex")
        expect(count == len(want) and partition(labels) == want, f"partition {labels} differs from {want}")
    elif op == "topo":
        acyclic = nx.is_directed_acyclic_graph(g)
        if tokens == ["cycle"]:
            expect(not acyclic, "an acyclic digraph reported cyclic")
        else:
            order = ints(tokens)
            expect(acyclic, "a cyclic digraph given an order")
            at = {v: k for k, v in enumerate(order)}
            expect(sorted(order) == list(range(n)), "the order is not a permutation")
            expect(all(at[u] < at[v] for u, v, _ in inst.edges), "an arc goes backwards")
    elif op == "bipartite":
        want = nx.is_bipartite(g) and not has_self_loop(inst)
        if tokens[0] == "yes":
            expect(want, "a non-bipartite graph two-coloured")
            side = ints(tokens[1:])
            expect(all(side[u] != side[v] for u, v, _ in inst.edges), "the two-colouring is not proper")
        else:
            expect(not want, "a bipartite graph given an odd cycle")
            cycle = ints(tokens[2:])
            k = len(cycle)
            expect(k % 2 == 1 and len(set(cycle)) == k, f"the witness {cycle} is not a simple odd cycle")
            pairs = {(u, v) for u, v, _ in inst.edges} | {(v, u) for u, v, _ in inst.edges}
            expect(all((cycle[i], cycle[(i + 1) % k]) in pairs for i in range(k)) or (k == 1 and
                   (cycle[0], cycle[0]) in pairs), f"the witness {cycle} is not a cycle of the graph")
    elif op == "unweighted":
        unit = Instance(op, inst.directed, n, [(u, v, 1) for u, v, _ in inst.edges])
        check_paths(unit, distances(tokens[:n]), ints(tokens[n:]), inst.a,
                    nx.single_source_shortest_path_length(g, inst.a))
    elif op == "dijkstra":
        want = nx.single_source_dijkstra_path_length(multigraph(inst), inst.a)
        check_paths(inst, distances(tokens[:n]), ints(tokens[n:]), inst.a, want)
    elif op == "bellman":
        mg = multigraph(inst)
        try:
            want = nx.single_source_bellman_ford_path_length(mg, inst.a)
        except nx.NetworkXUnbounded:
            want = None
        if tokens[0] == "cycle":
            expect(want is None, "a negative cycle reported where networkx finds none")
            cycle = ints(tokens[2:])
            out = arcs(inst)
            total = 0
            for i, u in enumerate(cycle):
                v = cycle[(i + 1) % len(cycle)]
                options = [w for t, w, _ in out[u] if t == v]
                expect(options, f"the cycle {cycle} uses a missing arc {u}->{v}")
                total += min(options)
            expect(total < 0, f"the cycle {cycle} is not negative")
        else:
            expect(want is not None, "a reachable negative cycle missed")
            check_paths(inst, distances(tokens[1:1 + n]), ints(tokens[1 + n:]), inst.a, want)
    elif op == "floyd":
        mg = multigraph(inst)
        negative = nx.negative_edge_cycle(mg) if inst.edges else False
        if tokens == ["cycle"]:
            expect(negative, "a negative cycle reported where networkx finds none")
        else:
            expect(not negative, "a negative cycle missed")
            values = distances(tokens)
            want = nx.floyd_warshall(mg)
            for i in range(n):
                for j in range(n):
                    w = want[i][j]
                    w = None if w == float("inf") else int(w)
                    expect(values[i * n + j] == w, f"distance {i}->{j}: {values[i * n + j]} instead of {w}")
    elif op == "mst":
        values = ints(tokens)
        kruskal, prim, k = values[0], values[1], values[2]
        chosen, prim_k = values[3:3 + k], values[3 + k]
        want = sum(d["weight"] for _, _, d in nx.minimum_spanning_edges(multigraph(inst), keys=False, data=True))
        expect(kruskal == want and prim == want, f"forest weights {kruskal}, {prim} instead of {want}")
        expect(k == prim_k == n - nx.number_connected_components(g), "a forest has the wrong edge count")
        forest = nx.Graph()
        forest.add_nodes_from(range(n))
        for i in chosen:
            u, v, _ = inst.edges[i]
            expect(u != v and not (forest.has_node(u) and nx.has_path(forest, u, v)), "the forest has a cycle")
            forest.add_edge(u, v)
        expect(sum(inst.edges[i][2] for i in chosen) == kruskal, "the forest's edges do not add up")
    elif op == "maxflow":
        values = ints(tokens)
        m = len(inst.edges)
        value, flow = values[0], values[1:1 + m]
        k = values[1 + m]
        side = set(values[2 + m:2 + m + k])
        cut = values[3 + m + k:]
        want = max_flow_value(inst)
        expect(value == want, f"flow value {value} instead of {want}")
        net = [0] * n
        for (u, v, w), f in zip(inst.edges, flow):
            expect(f <= w and f >= (0 if inst.directed else -w), f"flow {f} on an edge of capacity {w}")
            net[u] -= f
            net[v] += f
        expect(all(net[v] == 0 for v in range(n) if v not in (inst.a, inst.b)), "the flow is not conserved")
        expect(net[inst.b] == value, "the flow into the sink is not the value")
        expect(inst.a in side and inst.b not in side, "the cut does not separate source and sink")
        crossing = [i for i, (u, v, _) in enumerate(inst.edges)
                    if (u in side) != (v in side) and (u in side or not inst.directed)]
        expect(cut == crossing, f"the cut {cut} is not the crossing edges {crossing}")
        expect(sum(inst.edges[i][2] for i in cut) == value, "the cut's capacity is not the flow's value")
    elif op == "hk":
        values = ints(tokens)
        size, mates = values[0], values[1:]
        bg = nx.Graph()
        bg.add_nodes_from(("L", u) for u in range(n))
        bg.add_nodes_from(("R", v) for v in range(inst.a))
        bg.add_edges_from((("L", u), ("R", v)) for u, v, _ in inst.edges)
        want = len(nx.bipartite.hopcroft_karp_matching(bg, top_nodes=[("L", u) for u in range(n)])) // 2
        expect(size == want, f"bipartite matching of size {size} instead of {want}")
        allowed = {(u, v) for u, v, _ in inst.edges}
        used = [v for v in mates if v != -1]
        expect(len(used) == size and len(set(used)) == size, "the right mates repeat")
        expect(all(v == -1 or (u, v) in allowed for u, v in enumerate(mates)), "a pair is not an edge")
    elif op == "matching":
        values = ints(tokens)
        size, mate = values[0], values[1:]
        sg = nx.Graph(g)
        sg.remove_edges_from(nx.selfloop_edges(sg))
        want = len(nx.max_weight_matching(sg, maxcardinality=True))
        expect(size == want, f"matching of size {size} instead of {want}")
        expect(sum(1 for v in mate if v != -1) == 2 * size, "the mates do not count twice the size")
        expect(all(m == -1 or (mate[m] == v and m != v and sg.has_edge(v, m)) for v, m in enumerate(mate)),
               "the mates are not a matching")
    elif op == "clique":
        values = ints(tokens)
        optimal, k, clique = values[0], values[1], values[2:]
        sg = nx.Graph(g)
        sg.remove_edges_from(nx.selfloop_edges(sg))
        expect(len(clique) == k and len(set(clique)) == k, "the clique repeats a vertex")
        expect(all(sg.has_edge(u, v) for u in clique for v in clique if u != v), f"{clique} is not a clique")
        if inst.a == 0:
            expect(optimal == 1, "an unlimited search is not optimal")
        if optimal:
            want = max((len(c) for c in nx.find_cliques(sg)), default=0)
            expect(k == want, f"clique of size {k} instead of {want}")
    elif op == "color":
        values = ints(tokens)
        greedy_count, greedy = values[0], values[1:1 + n]
        dsatur_count, dsatur = values[1 + n], values[2 + n:]
        want = nx.greedy_color(g, strategy=lambda graph, colors: range(n))
        expect(greedy == [want[v] for v in range(n)], f"greedy colouring {greedy} instead of {want}")
        for count, colors in ((greedy_count, greedy), (dsatur_count, dsatur)):
            expect(all(colors[u] != colors[v] for u, v, _ in inst.edges), "a colouring is not proper")
            expect(count == (max(colors) + 1 if colors else 0), "the colour count is wrong")
        omega = max((len(c) for c in nx.find_cliques(g)), default=0)
        expect(dsatur_count >= omega, "DSATUR used fewer colours than the clique number")
        expect(dsatur_count <= max((d for _, d in g.degree()), default=-1) + 1, "DSATUR exceeded degree + 1")
        if nx.is_bipartite(g):
            expect(dsatur_count <= 2, "DSATUR used more than two colours on a bipartite graph")
    elif op == "cuts":
        values = ints(tokens)
        k = values[0]
        points, bridges = values[1:1 + k], values[2 + k:]
        sg = nx.Graph(g)
        sg.remove_edges_from(nx.selfloop_edges(sg))
        expect(points == sorted(nx.articulation_points(sg)), f"cut vertices {points}")
        count = {}
        for u, v, _ in inst.edges:
            count[frozenset((u, v))] = count.get(frozenset((u, v)), 0) + 1
        simple_bridges = {frozenset(e) for e in nx.bridges(sg)}
        want = [i for i, (u, v, _) in enumerate(inst.edges)
                if u != v and frozenset((u, v)) in simple_bridges and count[frozenset((u, v))] == 1]
        expect(bridges == want, f"bridges {bridges} instead of {want}")
    elif op == "euler":
        walks, rest = [], tokens
        for _ in range(2):
            if rest[0] == "none":
                walks.append(None)
                rest = rest[1:]
            else:
                k = int(rest[1])
                nv = k + 1 if k else 0  # a walk without edges visits no vertex
                walks.append((ints(rest[2:2 + nv]), ints(rest[2 + nv:2 + nv + k])))
                rest = rest[2 + nv + k:]
        mg = multigraph(inst)
        mg.remove_nodes_from([v for v in range(n) if mg.degree(v) == 0])
        m = len(inst.edges)
        if m == 0:
            expect(walks == [([], []), ([], [])], "a graph without edges has no empty walk")
            return
        circuit_exists = nx.is_eulerian(mg)
        path_exists = nx.has_eulerian_path(mg)
        expect((walks[0] is not None) == circuit_exists, f"circuit existence {walks[0] is not None}")
        expect((walks[1] is not None) == path_exists, f"path existence {walks[1] is not None}")
        for closed, walk in ((True, walks[0]), (False, walks[1])):
            if walk is None:
                continue
            vertices, used = walk
            expect(sorted(used) == list(range(m)), "the walk does not use every edge once")
            for i, e in enumerate(used):
                u, v, _ = inst.edges[e]
                a, b = vertices[i], vertices[i + 1]
                expect((u, v) == (a, b) or (not inst.directed and (u, v) == (b, a)), "the walk leaves its edges")
            if closed:
                expect(vertices[0] == vertices[-1], "the circuit is not closed")
    elif op == "closure":
        values = ints(tokens)
        tc = nx.transitive_closure(g, reflexive=False)
        at = 0
        for v in range(n):
            k = values[at]
            reached = values[at + 1:at + 1 + k]
            at += 1 + k
            want = sorted(tc.successors(v))
            expect(reached == want, f"vertex {v} reaches {reached} instead of {want}")


# --- running ---------------------------------------------------------------------------------------------------------

def run(driver, instances):
    text = "".join(inst.encode() for inst in instances)
    result = subprocess.run([driver], input=text, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"the driver failed ({result.returncode}): {result.stderr.strip()}")
    lines = result.stdout.split("\n")[:-1]
    if len(lines) != len(instances):
        raise RuntimeError(f"the driver answered {len(lines)} lines for {len(instances)} problems")
    return lines


def failure(driver, inst):
    """The disagreement `inst` provokes, or None."""
    try:
        check(inst, run(driver, [inst])[0])
    except (Disagreement, RuntimeError, IndexError, ValueError, KeyError) as error:
        return f"{type(error).__name__}: {error}"
    return None


def shrink(driver, inst):
    """Removes edges, then trailing vertices, while the disagreement persists."""
    progress = True
    while progress:
        progress = False
        for i in range(len(inst.edges)):
            smaller = Instance(inst.op, inst.directed, inst.n, inst.edges[:i] + inst.edges[i + 1:], inst.a, inst.b)
            if failure(driver, smaller):
                inst, progress = smaller, True
                break
        used = max([max(u, v) for u, v, _ in inst.edges] + [inst.a if inst.op in WITH_SOURCE else -1,
                                                              inst.b if inst.op == "maxflow" else -1, -1])
        if not progress and inst.op != "hk" and inst.n - 1 > used:
            smaller = Instance(inst.op, inst.directed, inst.n - 1, inst.edges, inst.a, inst.b)
            if failure(driver, smaller):
                inst, progress = smaller, True
    return inst


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=2000)
    parser.add_argument("--driver", default="build/fuzz/graph_driver")
    parser.add_argument("--batch", type=int, default=400)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    counts = {}
    done = 0
    while done < args.iterations:
        instances = [draw(rng) for _ in range(min(args.batch, args.iterations - done))]
        lines = run(args.driver, instances)
        for k, (inst, line) in enumerate(zip(instances, lines)):
            try:
                check(inst, line)
            except (Disagreement, IndexError, ValueError, KeyError) as error:
                small = shrink(args.driver, inst)
                print(f"DISAGREEMENT seed={args.seed} case={done + k}: {type(error).__name__}: {error}")
                print(f"  shrunk: {small!r}")
                print(f"  answer: {run(args.driver, [small])[0]}")
                print(f"  reason: {failure(args.driver, small)}")
                return 1
            counts[inst.op] = counts.get(inst.op, 0) + 1
        done += len(instances)
    summary = ", ".join(f"{op} {counts[op]}" for op in sorted(counts))
    print(f"fuzz/graph.py: seed {args.seed}, {done} instances agree with networkx ({summary})")
    return 0


if __name__ == "__main__":
    sys.exit(main())

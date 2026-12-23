"""Comparative fuzzing of logical.graph through its Python API against networkx.

Each case draws a random graph (directed or not; sparse or dense; with parallel edges and self-loops now and then;
weights positive, or of either sign for Bellman-Ford; vertices 0 … n-1, or string labels through a networkx graph)
and checks every algorithm against networkx or, where the answer is not unique, against its certificate: components,
strongly connected components, topological order, bipartiteness with its sides or odd cycle, shortest-path lengths
(BFS, Dijkstra, Bellman-Ford with negative cycles, Floyd-Warshall), spanning-forest weight, maximum flow value and the
capacity of the cut, bipartite and general matching sizes (each a matching), greedy colouring (networkx's own
colouring for largest_first, a proper one otherwise), maximum clique size (a clique), bridges and articulation points,
Euler circuits (each edge once, consecutive) and transitive closure. A disagreement prints the seed, the case and the
graph, and the campaign exits non-zero; without networkx it skips, saying so.

    python3 fuzz/py_graph.py --seed 1 --iterations 3000
"""
import argparse
import random
import sys
from oracles import missing as oracle_missing

try:
    import networkx as nx
except ImportError as missing:  # pragma: no cover - the oracle is optional
    oracle_missing(f"fuzz/py_graph.py: skipped, oracle unavailable ({missing})")

from logical import graph

COUNTS = {"undirected": 0, "directed": 0, "labelled": 0, "negative_cycles": 0, "eulerian": 0, "dags": 0}


def draw(rng):
    directed = rng.random() < 0.5
    n = rng.randint(1, 25)
    m = rng.randint(0, rng.choice([n, 2 * n, n * (n - 1) // 2 + 1]))
    negative = directed and rng.random() < 0.3
    multi = rng.random() < 0.3
    edges = []
    for _ in range(m):
        u, v = rng.randrange(n), rng.randrange(n)
        if u == v and not (multi and rng.random() < 0.2):
            continue
        edges.append((u, v, rng.randint(-4 if negative else 1, 20)))
    if not multi:
        seen, simple = set(), []
        for u, v, w in edges:
            key = (u, v) if directed else (min(u, v), max(u, v))
            if key not in seen:
                seen.add(key)
                simple.append((u, v, w))
        edges = simple
    return directed, n, edges, multi, negative


def reference(n, edges, directed, multi):
    g = (nx.MultiDiGraph() if directed else nx.MultiGraph()) if multi else (nx.DiGraph() if directed else nx.Graph())
    g.add_nodes_from(range(n))
    g.add_weighted_edges_from(edges)
    return g


def simple(g, directed):
    """A networkx simple graph of `g`, parallel edges merged (the lighter weight kept), self-loops dropped."""
    out = nx.DiGraph() if directed else nx.Graph()
    out.add_nodes_from(g.nodes)
    for u, v, w in g.edges(data="weight"):
        if u != v and (not out.has_edge(u, v) or out[u][v]["weight"] > w):
            out.add_edge(u, v, weight=w)
    return out


def run_case(rng, seed, case):
    directed, n, edges, multi, negative = draw(rng)
    theirs = reference(n, edges, directed, multi)
    labelled = rng.random() < 0.2
    if labelled:
        COUNTS["labelled"] += 1
        theirs = nx.relabel_nodes(theirs, {v: f"v{v}" for v in range(n)})
        ours = (graph.DiGraph if directed else graph.Graph)(theirs)
    else:
        ours = (graph.DiGraph if directed else graph.Graph)(n, edges)
    nodes = list(theirs.nodes)
    flat = simple(theirs, directed)

    def fail(message):
        print(f"fuzz/py_graph.py: DISAGREEMENT seed {seed} case {case} ({'directed' if directed else 'undirected'}, "
              f"{n} vertices{', labelled' if labelled else ''}): {message}\n  edges: {edges}")
        sys.exit(1)

    def same(name, got, expected):
        if got != expected:
            fail(f"{name}: {got!r} != {expected!r}")

    source = rng.choice(nodes)
    if not negative:
        same("dijkstra", graph.shortest_path_lengths(ours, source), dict(nx.single_source_dijkstra_path_length(flat, source)))
        target = rng.choice(nodes)
        lengths = dict(nx.single_source_dijkstra_path_length(flat, source))
        if target in lengths:
            path = graph.shortest_path(ours, source, target)
            if path[0] != source or path[-1] != target or sum(flat[a][b]["weight"] for a, b in zip(path, path[1:])) != lengths[target]:
                fail(f"the path {path} is not a shortest one")
        same("all pairs", graph.all_pairs_shortest_path_lengths(ours),
             {u: dict(d) for u, d in nx.all_pairs_dijkstra_path_length(flat)})
    same("bfs lengths", graph.shortest_path_lengths(ours, source, "unweighted"),
         dict(nx.single_source_shortest_path_length(flat, source)))
    try:
        expected = dict(nx.single_source_bellman_ford_path_length(flat if directed else theirs, source))
    except nx.NetworkXUnbounded:
        expected = None
    try:
        got = graph.shortest_path_lengths(ours, source, "bellman_ford")
    except graph.NegativeCycle as cycle:  # checked as a certificate: networkx's simple copy drops negative self-loops
        COUNTS["negative_cycles"] += 1
        ring = cycle.cycle
        weights = {}
        for u, v, w in ours.edges(weights=True):
            weights[(u, v)] = min(w, weights.get((u, v), w))
            if not directed:
                weights[(v, u)] = min(w, weights.get((v, u), w))
        total = sum(weights[(ring[i], ring[(i + 1) % len(ring)])] for i in range(len(ring)))
        if total >= 0:
            fail(f"the negative cycle {ring} has length {total}")
    else:
        if expected is None:
            fail("networkx found a negative cycle, logical.graph none")
        same("bellman-ford", got, expected)

    if directed:
        COUNTS["directed"] += 1
        same("scc", sorted(map(sorted, map(lambda c: [nodes.index(x) for x in c], graph.strongly_connected_components(ours)))),
             sorted(map(sorted, map(lambda c: [nodes.index(x) for x in c], nx.strongly_connected_components(theirs)))))
        dag = nx.is_directed_acyclic_graph(theirs)
        same("is dag", graph.is_directed_acyclic_graph(ours), dag)
        if dag:
            COUNTS["dags"] += 1
            position = {v: i for i, v in enumerate(graph.topological_sort(ours))}
            if any(position[u] >= position[v] for u, v in ours.edges()):
                fail("the topological order breaks an arc")
        reach = nx.transitive_closure(flat, reflexive=False)
        closure = {v: set(reach.successors(v)) for v in nodes}
        for u, v, _ in edges:
            if u == v:
                closure[nodes[u]].add(nodes[u])
        same("transitive closure", graph.transitive_closure(ours), closure)
    else:
        COUNTS["undirected"] += 1
        key = lambda c: sorted(nodes.index(x) for x in c)  # noqa: E731
        same("components", sorted(map(key, graph.connected_components(ours))),
             sorted(map(key, nx.connected_components(theirs))))
        bipartite = nx.is_bipartite(theirs) and not any(u == v for u, v, _ in edges)
        same("bipartite", graph.is_bipartite(ours), bipartite)
        if bipartite:
            left, right = graph.bipartite_sets(ours)
            if any((u in left) == (v in left) for u, v in ours.edges()):
                fail("an edge inside a side")
        else:
            ring = graph.find_odd_cycle(ours)
            adjacent = {(u, v) for u, v in ours.edges()} | {(v, u) for u, v in ours.edges()}
            if len(ring) % 2 == 0 or any((ring[i], ring[(i + 1) % len(ring)]) not in adjacent for i in range(len(ring))):
                fail(f"{ring} is not an odd cycle")
        same("articulation points", set(graph.articulation_points(ours)), set(nx.articulation_points(flat)))
        expected_bridges = set() if multi else {frozenset(e) for e in nx.bridges(flat)}
        if not multi:
            same("bridges", {frozenset(e) for e in graph.bridges(ours)}, expected_bridges)
        tree = graph.minimum_spanning_tree(ours, rng.choice(["kruskal", "prim"]))
        same("spanning weight", sum(w for *_, w in tree), nx.minimum_spanning_tree(flat).size(weight="weight"))
        matching = graph.maximum_matching(ours)
        if len({v for e in matching for v in e}) != 2 * len(matching):
            fail("the matching shares a vertex")
        same("matching size", len(matching), len(nx.max_weight_matching(flat, maxcardinality=True)))
        if not any(u == v for u, v, _ in edges):
            if not multi:
                same("largest_first colouring", graph.greedy_color(ours), nx.greedy_color(theirs))
            colors = graph.greedy_color(ours, rng.choice(["DSATUR", "sequential", "connected_sequential_bfs"]))
            if any(colors[u] == colors[v] for u, v in ours.edges()):
                fail("the colouring is not proper")
        clique = graph.max_clique(ours)
        if any(not flat.has_edge(a, b) for i, a in enumerate(clique) for b in clique[i + 1:]):
            fail(f"{clique} is not a clique")
        same("clique size", len(clique), max((len(c) for c in nx.find_cliques(flat)), default=0))
    if n > 1 and not negative:
        s, t = rng.sample(nodes, 2)
        value, (side, _) = graph.minimum_cut(ours, s, t)
        capacity = nx.DiGraph()
        capacity.add_nodes_from(nodes)
        for u, v, w in ours.edges(weights=True):
            for a, b in ([(u, v)] if directed else [(u, v), (v, u)]):
                if a != b:
                    capacity.add_edge(a, b, capacity=capacity[a][b]["capacity"] + w if capacity.has_edge(a, b) else w)
        same("max flow", value, nx.maximum_flow_value(capacity, s, t))
        crossing = sum(d["capacity"] for a, b, d in capacity.edges(data=True) if a in side and b not in side)
        same("cut capacity", crossing, value)
    walk = None
    try:
        walk = graph.eulerian_circuit(ours)
    except ValueError:
        pass
    if walk is not None:
        COUNTS["eulerian"] += 1
        if len(walk) != len(edges) or any(walk[i][1] != walk[i + 1][0] for i in range(len(walk) - 1)):
            fail("the Euler circuit does not use every edge once, consecutively")
        if walk and walk[0][0] != walk[-1][1]:
            fail("the Euler circuit is not closed")
        expected = sorted((u, v) if directed else tuple(sorted((u, v), key=str)) for u, v in ours.edges())
        got = sorted((u, v) if directed else tuple(sorted((u, v), key=str)) for u, v in walk)
        same("Euler edges", got, expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=3000)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    for case in range(args.iterations):
        run_case(rng, args.seed, case)
    print(f"fuzz/py_graph.py: {args.iterations} cases agree (seed {args.seed}): "
          + ", ".join(f"{k} {v}" for k, v in COUNTS.items()))


if __name__ == "__main__":
    main()

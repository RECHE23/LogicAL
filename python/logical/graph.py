r"""Graphs: traversals, components, shortest paths, spanning trees, flows, matchings, colourings, cliques, cut
vertices and bridges, Euler walks and transitive closure, on LogicAL's compressed-sparse-row graphs.

A :class:`Graph` (undirected) or :class:`DiGraph` is built once and never changes. It takes vertices ``0 … n-1`` and
an edge list, or networkx's inputs (a networkx graph, an adjacency dict, an edge list of any hashable labels), whose
labels the functions then speak::

    from logical import graph

    g = graph.Graph(4, [(0, 1), (1, 2, 5), (2, 3)])       # (u, v) or (u, v, weight)
    graph.shortest_path_lengths(g, 0)                     # {0: 0, 1: 1, 2: 6, 3: 7}
    h = graph.DiGraph({"a": ["b"], "b": ["c"], "c": ["a"]})
    graph.strongly_connected_components(h)                # [{'a', 'b', 'c'}]

Every function also takes a networkx graph directly (converted on each call). The names follow networkx where it has
the algorithm; the results are plain lists, dicts, sets and tuples. Weights, lengths and capacities are integers
(exact, 64-bit; an integral float such as networkx's ``1.0`` is accepted). Parallel edges and self-loops are kept as
given. Large computations run without the GIL.
"""
import operator as _operator

from logical import _logical
from logical._errors import IndexError as _IndexError, TypeError as _TypeError, ValueError as _ValueError

__all__ = ["Graph", "DiGraph", "NegativeCycle", "bfs", "bfs_edges", "dfs_preorder_nodes", "connected_components",
           "number_connected_components", "is_connected", "weakly_connected_components",
           "strongly_connected_components", "topological_sort", "is_directed_acyclic_graph", "is_bipartite",
           "bipartite_sets", "find_odd_cycle", "shortest_path_lengths", "shortest_path", "all_pairs_shortest_path_lengths",
           "minimum_spanning_tree", "maximum_flow", "maximum_flow_value", "minimum_cut", "max_bipartite_matching",
           "maximum_matching", "greedy_color", "max_clique", "max_clique_search", "bridges", "articulation_points",
           "eulerian_circuit", "eulerian_path", "is_eulerian", "transitive_closure"]


class NegativeCycle(_logical.error, ValueError):
    """A cycle of negative length makes shortest paths meaningless. ``cycle`` holds its vertices in order (the last
    joined to the first) when the algorithm names one, else None."""

    def __init__(self, message, cycle=None):
        super().__init__(message)
        self.cycle = cycle


def _weight(value):
    """An edge weight as an int: an int (or an object with ``__index__``), or an integral float."""
    if isinstance(value, bool):
        raise _TypeError("a weight must be an int, got bool")
    try:
        return _operator.index(value)
    except TypeError:
        if isinstance(value, float) and value.is_integer():
            return int(value)
        raise _TypeError(f"a weight must be an integer (LogicAL computes exactly), got {value!r}") from None


def _is_networkx(data):
    return all(hasattr(data, name) for name in ("is_directed", "nodes", "edges", "adj"))


def _is_index(value):
    return isinstance(value, int) and not isinstance(value, bool)


class _Base:
    """What Graph and DiGraph share: the native graph and the vertex labels."""

    __slots__ = ("_g", "_nodes", "_index")
    _native_type = None
    directed = False

    def __init__(self, n=0, edges=(), weights=None, *, weight="weight"):
        if isinstance(n, _Base):
            if edges != () or weights is not None:
                raise _TypeError("a graph given as data takes no edges or weights")
            self._adopt(n)
            return
        if _is_index(n) or hasattr(n, "__index__") and not hasattr(n, "__iter__"):
            if isinstance(n, bool):
                raise _TypeError("n must be an int, got bool")
            self._g = self._native_type(_operator.index(n), edges, weights)
            self._nodes = None
            self._index = None
            return
        if edges != () or weights is not None:
            raise _TypeError("a graph given as data (a networkx graph, an adjacency dict, an edge list) takes no "
                            "separate edges or weights")
        self._from_data(n, weight)

    # -- construction from networkx's inputs ------------------------------------------------------------------------

    def _adopt(self, other):
        if other.directed == self.directed:
            self._g, self._nodes, self._index = other._g, other._nodes, other._index
        elif other.directed:  # a DiGraph read as undirected: the same edges
            self._g, self._nodes, self._index = other._g.underlying(), other._nodes, other._index
        else:  # a Graph read as directed: each edge both ways
            edges = other._g.edges()
            arcs = edges + [(v, u, w) for u, v, w in edges if u != v]
            self._g = self._native_type(other._g.vertex_count(), arcs)
            self._nodes, self._index = other._nodes, other._index

    def _from_data(self, data, weight):
        nodes, index, edges = [], {}, []

        def vertex(label):
            try:
                found = index.get(label)
            except TypeError:
                raise _TypeError(f"a vertex label must be hashable, got {type(label).__name__}") from None
            if found is None:
                found = index[label] = len(nodes)
                nodes.append(label)
            return found

        if _is_networkx(data):
            for label in data.nodes:
                vertex(label)
            for u, v, w in data.edges(data=weight, default=1):
                edges.append((index[u], index[v], _weight(w)))
            if self.directed and not data.is_directed():  # an undirected edge becomes both arcs
                edges += [(v, u, w) for u, v, w in edges if u != v]
        elif isinstance(data, dict):
            seen = set()
            for label in data:
                vertex(label)
            for label, neighbours in data.items():
                u = index[label]
                if isinstance(neighbours, dict):
                    pairs = neighbours.items()
                else:
                    try:
                        pairs = [(v, 1) for v in neighbours]
                    except TypeError:
                        raise _TypeError(f"the neighbours of {label!r} must be an iterable or a dict") from None
                for other, attributes in pairs:
                    v = vertex(other)
                    if isinstance(attributes, dict):
                        w = _weight(attributes.get(weight, 1))
                    else:
                        w = _weight(attributes)
                    if not self.directed:
                        key = (u, v) if u <= v else (v, u)
                        if key in seen:  # an undirected edge listed from both ends counts once
                            continue
                        seen.add(key)
                    edges.append((u, v, w))
        else:
            try:
                items = iter(data)
            except TypeError:
                raise _TypeError("a graph is built from n and an edge list, a networkx graph, an adjacency dict or an "
                                f"edge list, got {type(data).__name__}") from None
            for item in items:
                try:
                    parts = tuple(item)
                except TypeError:
                    raise _TypeError(f"an edge must be a (u, v) or (u, v, weight) tuple, got {item!r}") from None
                if len(parts) == 2:
                    u, v, w = parts[0], parts[1], 1
                elif len(parts) == 3:
                    u, v, w = parts
                    w = _weight(w.get(weight, 1)) if isinstance(w, dict) else _weight(w)
                else:
                    raise _ValueError(f"an edge must be (u, v) or (u, v, weight), got {item!r}")
                edges.append((vertex(u), vertex(v), w))
        self._g = self._native_type(len(nodes), edges)
        if all(_is_index(label) and label == i for i, label in enumerate(nodes)):
            self._nodes = self._index = None
        else:
            self._nodes, self._index = nodes, index

    # -- labels ------------------------------------------------------------------------------------------------------

    def _vertex(self, label, what="vertex"):
        """The index of the vertex labelled `label`."""
        if self._index is None:
            if isinstance(label, bool) or not hasattr(label, "__index__"):
                raise _TypeError(f"{what} must be an int, got {type(label).__name__}")
            v = _operator.index(label)
            if not 0 <= v < self._g.vertex_count():
                raise _IndexError(f"{what} {v} is not in the graph (vertices 0 to {self._g.vertex_count() - 1})")
            return v
        try:
            return self._index[label]
        except (KeyError, TypeError):
            raise _IndexError(f"{what} {label!r} is not in the graph") from None

    def _label(self, v):
        return v if self._nodes is None else self._nodes[v]

    def _labels(self, vertices):
        if self._nodes is None:
            return vertices
        nodes = self._nodes
        return [nodes[v] for v in vertices]

    # -- inspection --------------------------------------------------------------------------------------------------

    @property
    def nodes(self):
        """The vertices (their labels), in order."""
        return list(range(self._g.vertex_count())) if self._nodes is None else list(self._nodes)

    def number_of_nodes(self):
        """The number of vertices."""
        return self._g.vertex_count()

    def number_of_edges(self):
        """The number of edges, as given (a parallel edge or a self-loop counts once)."""
        return self._g.edge_count()

    def edges(self, weights=False):
        """The edges ``(u, v)``, or ``(u, v, weight)`` with `weights`, in the order given."""
        edges = self._g.edges()
        if self._nodes is not None:
            nodes = self._nodes
            edges = [(nodes[u], nodes[v], w) for u, v, w in edges]
        return edges if weights else [(u, v) for u, v, _ in edges]

    def neighbors(self, v):
        """The vertices the arcs leaving `v` reach, in edge order (once per parallel arc)."""
        return self._labels(self._g.neighbors(self._vertex(v)))

    def degree(self, v=None):
        """The degree of `v` (out-degree for a DiGraph; a self-loop counts twice when undirected), or with no
        argument a dict of every vertex's."""
        if v is None:
            degrees = self._g.degrees()
            return dict(zip(self.nodes, degrees))
        return self._g.degree(self._vertex(v))

    def has_node(self, v):
        """Whether `v` is a vertex."""
        try:
            self._vertex(v)
        except (IndexError, TypeError):
            return False
        return True

    __contains__ = has_node

    def is_directed(self):
        """Whether an edge is an arc."""
        return self.directed

    def __len__(self):
        return self._g.vertex_count()

    def __iter__(self):
        return iter(self.nodes)

    def __eq__(self, other):
        if not isinstance(other, _Base):
            return NotImplemented
        return (self.directed == other.directed and self.nodes == other.nodes
                and self.edges(weights=True) == other.edges(weights=True))

    __hash__ = None

    def __repr__(self):
        return (f"{type(self).__name__}({self._g.vertex_count()} vertices, {self._g.edge_count()} edges"
                f"{'' if self._nodes is None else ', labelled'})")

    def to_networkx(self):
        """The same graph as a networkx ``MultiGraph`` or ``MultiDiGraph`` (parallel edges kept), weights under
        ``"weight"``."""
        import networkx as nx  # pylint: disable=import-outside-toplevel

        g = nx.MultiDiGraph() if self.directed else nx.MultiGraph()
        g.add_nodes_from(self.nodes)
        g.add_weighted_edges_from(self.edges(weights=True))
        return g


class Graph(_Base):
    """An immutable undirected graph.

    ``Graph(n, edges=(), weights=None)`` has the vertices ``0 … n-1`` and the edges ``(u, v)`` or ``(u, v, weight)``
    (weight 1 by default), or the weights from `weights`, parallel to the edges. ``Graph(data)`` reads a networkx
    graph, an adjacency dict (``{u: [v, …]}`` or ``{u: {v: {"weight": w}}}``; an edge listed from both ends counts
    once) or an edge list of any hashable labels, and keeps the labels. A DiGraph given reads as its edges undirected.
    """

    __slots__ = ()
    _native_type = _logical.Graph
    directed = False


class DiGraph(_Base):
    """An immutable directed graph; built as :class:`Graph` is, each edge ``(u, v)`` an arc from u to v (a Graph
    given becomes both arcs of each edge)."""

    __slots__ = ()
    _native_type = _logical.DiGraph
    directed = True

    def successors(self, v):
        """The heads of the arcs leaving `v` (as :meth:`neighbors`)."""
        return self.neighbors(v)

    def reverse(self):
        """The DiGraph with every arc reversed."""
        out = DiGraph.__new__(DiGraph)
        out._g, out._nodes, out._index = self._g.transpose(), self._nodes, self._index
        return out

    def to_undirected(self):
        """The Graph of the same edges, undirected."""
        return Graph(self)


def _graph(G):
    """`G` as a Graph or DiGraph: itself, or a networkx graph converted (directed as it is)."""
    if isinstance(G, _Base):
        return G
    if _is_networkx(G):
        return DiGraph(G) if G.is_directed() else Graph(G)
    raise _TypeError(f"expected a logical.graph Graph or DiGraph or a networkx graph, got {type(G).__name__}")


def _undirected(G, what):
    g = _graph(G)
    if g.directed:
        raise _TypeError(f"{what} is not defined for a directed graph: pass Graph(G) or G.to_undirected()")
    return g


def _directed(G, what):
    g = _graph(G)
    if not g.directed:
        raise _TypeError(f"{what} is defined for a directed graph: pass DiGraph(G)")
    return g


def _components(g, count, labels):
    groups = [set() for _ in range(count)]
    nodes = g._nodes
    for v, c in enumerate(labels):
        groups[c].add(v if nodes is None else nodes[v])
    return groups


# -- traversals ----------------------------------------------------------------------------------------------------

def bfs(G, source):
    """The vertices reachable from `source`, in breadth-first order (arcs followed in edge order)."""
    g = _graph(G)
    order, _ = _logical.graph_bfs(g._g, g._vertex(source, "source"))
    return g._labels(order)


def bfs_edges(G, source):
    """The edges of the breadth-first tree from `source`, ``(parent, child)``, in discovery order (as networkx's)."""
    g = _graph(G)
    order, parent = _logical.graph_bfs(g._g, g._vertex(source, "source"))
    return [(g._label(parent[v]), g._label(v)) for v in order[1:]]


def dfs_preorder_nodes(G, source=None):
    """The vertices in depth-first preorder from `source`, or from every vertex in turn (the smallest not yet
    reached) when it is None; arcs followed in edge order, as a recursive walk would."""
    g = _graph(G)
    start = None if source is None else g._vertex(source, "source")
    return g._labels(_logical.graph_dfs(g._g, start))


def connected_components(G):
    """The connected components (weakly connected for a directed graph), as sets, ordered by their first vertex."""
    g = _graph(G)
    return _components(g, *_logical.graph_connected_components(g._g))


def number_connected_components(G):
    """The number of connected components."""
    return _logical.graph_connected_components(_graph(G)._g)[0]


def is_connected(G):
    """Whether the graph has exactly one connected component (weakly, when directed)."""
    return number_connected_components(G) == 1


def weakly_connected_components(G):
    """The weakly connected components of a directed graph, as sets."""
    g = _directed(G, "weakly_connected_components")
    return _components(g, *_logical.graph_connected_components(g._g))


def strongly_connected_components(G):
    """The strongly connected components of a directed graph, as sets, in reverse topological order of the
    condensation (every arc between two components goes from a later one to an earlier one)."""
    g = _directed(G, "strongly_connected_components")
    return _components(g, *_logical.graph_strongly_connected_components(g._g))


def topological_sort(G):
    """A topological order of a directed acyclic graph (Kahn's, sources taken first-in first-out).

    Raises:
        ValueError: The graph has a cycle (a self-loop included).
    """
    g = _directed(G, "topological_sort")
    order = _logical.graph_topological_order(g._g)
    if order is None:
        raise _ValueError("the graph has a cycle: no topological order")
    return g._labels(order)


def is_directed_acyclic_graph(G):
    """Whether `G` is directed and has no cycle."""
    g = _graph(G)
    return g.directed and _logical.graph_topological_order(g._g) is not None


def _bipartition(G):
    g = _graph(G)
    native = g._g.underlying() if g.directed else g._g
    return g, _logical.graph_bipartition(native)


def is_bipartite(G):
    """Whether the vertices split into two sides with no edge inside a side (directions ignored)."""
    return _bipartition(G)[1][0]


def bipartite_sets(G):
    """The two sides of a bipartite graph, each component's first vertex on the first side.

    Raises:
        ValueError: The graph is not bipartite (:func:`find_odd_cycle` names a cycle that proves it).
    """
    g, (bipartite, sides) = _bipartition(G)
    if not bipartite:
        raise _ValueError("the graph is not bipartite")
    left, right = set(), set()
    for v, side in enumerate(sides):
        (right if side else left).add(g._label(v))
    return left, right


def find_odd_cycle(G):
    """A cycle of odd length, in order (a self-loop is one vertex), or None if the graph is bipartite."""
    g, (bipartite, cycle) = _bipartition(G)
    return None if bipartite else g._labels(cycle)


# -- paths ---------------------------------------------------------------------------------------------------------

_METHODS = {"unweighted": 0, "bfs": 0, "dijkstra": 1, "bellman_ford": 2, "bellman-ford": 2}


def _shortest(G, source, method):
    try:
        code = _METHODS[method]
    except (KeyError, TypeError):
        raise _ValueError(f"method must be 'dijkstra', 'bellman_ford' or 'unweighted', got {method!r}") from None
    g = _graph(G)
    distances, parents, cycle = _logical.graph_shortest_paths(g._g, g._vertex(source, "source"), code)
    if cycle is not None:
        raise NegativeCycle("a negative cycle is reachable from the source", g._labels(cycle))
    return g, distances, parents


def shortest_path_lengths(G, source, method="dijkstra"):
    """The length of a shortest path from `source` to each vertex it reaches.

    Args:
        method: ``"dijkstra"`` (weights non-negative), ``"bellman_ford"`` (weights of any sign) or ``"unweighted"``
            (arc count, weights ignored).

    Returns:
        dict: Vertex to length, for the reachable vertices.

    Raises:
        ValueError: A negative weight under Dijkstra.
        NegativeCycle: Bellman-Ford found a negative cycle reachable from the source (an undirected edge of negative
            weight is one).
        OverflowError: A length past 64 bits.
    """
    g, distances, _ = _shortest(G, source, method)
    return {g._label(v): d for v, d in enumerate(distances) if d is not None}


def shortest_path(G, source, target=None, method="dijkstra"):
    """A shortest path from `source` to `target` as its vertices, or with no target a dict of one path to each
    reachable vertex (`method` as :func:`shortest_path_lengths`).

    Raises:
        ValueError: `target` is not reachable.
    """
    g, distances, parents = _shortest(G, source, method)

    def walk(v):
        path = [v]
        while parents[v] != -1:
            v = parents[v]
            path.append(v)
        path.reverse()
        return g._labels(path)

    if target is None:
        return {g._label(v): walk(v) for v, d in enumerate(distances) if d is not None}
    t = g._vertex(target, "target")
    if distances[t] is None:
        raise _ValueError(f"no path from {source!r} to {target!r}")
    return walk(t)


def all_pairs_shortest_path_lengths(G):
    """Every pair's shortest-path length (Floyd-Warshall, O(n³)): a dict of dicts, the reachable pairs only.

    Raises:
        NegativeCycle: The graph has a cycle of negative length.
    """
    g = _graph(G)
    negative, rows = _logical.graph_floyd_warshall(g._g)
    if negative:
        raise NegativeCycle("the graph has a negative cycle")
    label = g._label
    return {label(u): {label(v): d for v, d in enumerate(row) if d is not None} for u, row in enumerate(rows)}


# -- trees, flows, matchings ---------------------------------------------------------------------------------------

def minimum_spanning_tree(G, algorithm="kruskal"):
    """A minimum spanning forest (a tree per component) of an undirected graph, as its edges ``(u, v, weight)`` in
    the order chosen; self-loops never enter it.

    Args:
        algorithm: ``"kruskal"`` (ties by edge order) or ``"prim"``; both give the same total weight.
    """
    if algorithm not in ("kruskal", "prim"):
        raise _ValueError(f"algorithm must be 'kruskal' or 'prim', got {algorithm!r}")
    g = _undirected(G, "minimum_spanning_tree")
    chosen, _ = _logical.graph_minimum_spanning_forest(g._g, algorithm == "prim")
    edges = g.edges(weights=True)
    return [edges[i] for i in chosen]


def _flow(G, source, sink):
    g = _graph(G)
    s, t = g._vertex(source, "source"), g._vertex(sink, "sink")
    if s == t:
        raise _ValueError("source and sink must differ")
    return g, _logical.graph_max_flow(g._g, s, t)


def maximum_flow(G, source, sink):
    """A maximum flow from `source` to `sink` (FIFO push-relabel), the weights being the capacities (non-negative).

    An arc carries flow from its tail to its head; an undirected edge either way, up to its capacity. Parallel edges
    add up; self-loops carry nothing.

    Returns:
        tuple: The flow's value, and ``flow[u][v]``, the flow along the edges from u to v, for every vertex u.
    """
    g, (value, flows, _, _) = _flow(G, source, sink)
    out = {label: {} for label in g.nodes}
    for (u, v, _), f in zip(g._g.edges(), flows):
        if f < 0:
            u, v, f = v, u, -f
        row = out[g._label(u)]
        key = g._label(v)
        row[key] = row.get(key, 0) + f
    return value, out


def maximum_flow_value(G, source, sink):
    """The value of a maximum flow from `source` to `sink`."""
    return _flow(G, source, sink)[1][0]


def minimum_cut(G, source, sink):
    """A minimum cut between `source` and `sink`: its capacity (the maximum flow's value) and the two sides, the
    source's first."""
    g, (value, _, side, _) = _flow(G, source, sink)
    reached = set(g._labels(side))
    return value, (reached, {label for label in g.nodes if label not in reached})


def max_bipartite_matching(adjacency, top_nodes=None):
    """A maximum matching of a bipartite graph (Hopcroft-Karp).

    Two shapes, as convenient:

    * ``max_bipartite_matching(adjacency)``: `adjacency` gives each left vertex the right vertices it may take, as a
      list (left vertex i, right vertices ints ``0 … m-1``) or a dict (any hashable labels on both sides). Returns
      the dict left vertex → right vertex of the matched pairs.
    * ``max_bipartite_matching(G, top_nodes)``: an undirected graph (or networkx graph) and the vertices of one side,
      as networkx's ``hopcroft_karp_matching``. Returns the dict holding both directions, ``u → v`` and ``v → u``.
    """
    if top_nodes is not None or isinstance(adjacency, _Base) or _is_networkx(adjacency):
        if top_nodes is None:
            raise _TypeError("a graph needs top_nodes, the vertices of one side")
        g = _undirected(adjacency, "max_bipartite_matching")
        top = {g._vertex(label) for label in top_nodes}
        n = len(g)
        left = sorted(top)
        right = [v for v in range(n) if v not in top]
        right_index = {v: i for i, v in enumerate(right)}
        rows = []
        for u in left:
            row = []
            for v in g._g.neighbors(u):
                if v in top:
                    raise _ValueError("an edge joins two top nodes: the sides given do not split the graph")
                row.append(right_index[v])
            rows.append(row)
        mates = _logical.graph_hopcroft_karp(len(left), len(right), rows)
        out = {}
        for i, j in enumerate(mates):
            if j >= 0:
                u, v = g._label(left[i]), g._label(right[j])
                out[u] = v
                out[v] = u
        return out
    if isinstance(adjacency, dict):
        lefts = list(adjacency)
        right_labels, right_index, rows = [], {}, []
        for label in lefts:
            row = []
            for v in adjacency[label]:
                j = right_index.get(v)
                if j is None:
                    j = right_index[v] = len(right_labels)
                    right_labels.append(v)
                row.append(j)
            rows.append(row)
        mates = _logical.graph_hopcroft_karp(len(lefts), len(right_labels), rows)
        return {lefts[i]: right_labels[j] for i, j in enumerate(mates) if j >= 0}
    rows = [list(row) for row in adjacency]
    right = 0
    for row in rows:
        for v in row:
            if isinstance(v, bool) or not hasattr(v, "__index__"):
                raise _TypeError(f"a right vertex must be an int, got {type(v).__name__}")
            if _operator.index(v) < 0:
                raise _IndexError(f"right vertex {v} is negative")
            right = max(right, _operator.index(v) + 1)
    mates = _logical.graph_hopcroft_karp(len(rows), right, rows)
    return {i: j for i, j in enumerate(mates) if j >= 0}


def maximum_matching(G):
    """A maximum-cardinality matching of an undirected graph (Edmonds' blossom algorithm, O(V³)), as a set of edges
    ``(u, v)``; weights and self-loops are ignored."""
    g = _undirected(G, "maximum_matching")
    mates = _logical.graph_maximum_matching(g._g)
    return {(g._label(u), g._label(v)) for u, v in enumerate(mates) if u < v}


# -- colourings, cliques, cuts, walks ------------------------------------------------------------------------------

_STRATEGIES = ("largest_first", "sequential", "saturation_largest_first", "DSATUR", "connected_sequential_bfs")


def greedy_color(G, strategy="largest_first"):
    """A proper colouring, each vertex given the smallest colour (0, 1, …) none of its coloured neighbours has.

    Args:
        strategy: The order the vertices are coloured in: ``"largest_first"`` (by decreasing degree, as networkx's),
            ``"sequential"`` (vertex order), ``"connected_sequential_bfs"`` (breadth-first, component by component),
            ``"saturation_largest_first"`` or ``"DSATUR"`` (Brélaz's: the vertex seeing the most colours first), or
            a sequence of every vertex.

    Returns:
        dict: Vertex to colour.

    Raises:
        ValueError: A self-loop (no proper colouring), or an order that is not a permutation of the vertices.
    """
    g = _undirected(G, "greedy_color")
    order, dsatur = None, False
    if isinstance(strategy, str):
        if strategy not in _STRATEGIES:
            raise _ValueError(f"strategy must be one of {_STRATEGIES} or a sequence of the vertices, got {strategy!r}")
        if strategy == "largest_first":
            degrees = g._g.degrees()
            order = sorted(range(len(degrees)), key=lambda v: -degrees[v])
        elif strategy == "connected_sequential_bfs":
            order, started = [], set()
            for v, component in enumerate(_logical.graph_connected_components(g._g)[1]):
                if component not in started:
                    started.add(component)
                    order += _logical.graph_bfs(g._g, v)[0]
        elif strategy in ("saturation_largest_first", "DSATUR"):
            dsatur = True
    else:
        order = [g._vertex(v) for v in strategy]
    _, colors = _logical.graph_coloring(g._g, order, dsatur)
    return {g._label(v): c for v, c in enumerate(colors)}


def max_clique_search(G, node_limit=None):
    """A maximum clique by branch and bound, within `node_limit` search nodes (None: no limit).

    Returns:
        tuple[list, bool]: The largest clique found (its vertices in order) and whether it is proved maximum (False
        when the budget ran out first).
    """
    g = _undirected(G, "max_clique")
    clique, optimal, _ = _logical.graph_max_clique(g._g, node_limit)
    return g._labels(clique), optimal


def max_clique(G, node_limit=None):
    """A maximum clique, as its vertices (the best found within `node_limit` search nodes, when given; see
    :func:`max_clique_search` for whether it is proved maximum). Self-loops and parallel edges are ignored."""
    return max_clique_search(G, node_limit)[0]


def bridges(G):
    """The bridges of an undirected graph, edges ``(u, v)`` whose removal disconnects their component, in edge
    order; one of two parallel edges is never a bridge."""
    g = _undirected(G, "bridges")
    _, indices = _logical.graph_cut_structure(g._g)
    edges = g._g.edges()
    return [(g._label(edges[i][0]), g._label(edges[i][1])) for i in indices]


def articulation_points(G):
    """The cut vertices of an undirected graph, whose removal disconnects their component, in vertex order."""
    g = _undirected(G, "articulation_points")
    return g._labels(_logical.graph_cut_structure(g._g)[0])


def _euler(G, circuit):
    g = _graph(G)
    walk = _logical.graph_euler(g._g, circuit)
    if walk is None:
        return None
    vertices = g._labels(walk[0])
    return list(zip(vertices, vertices[1:]))


def eulerian_circuit(G):
    """A closed walk using every edge exactly once, from the first vertex with an edge, as its edges ``(u, v)`` in
    order (empty when there is no edge).

    Raises:
        ValueError: There is none: a vertex of odd degree (unequal in- and out-degree when directed), or edges in two
            components. Isolated vertices do not matter.
    """
    walk = _euler(G, True)
    if walk is None:
        raise _ValueError("the graph has no Euler circuit")
    return walk


def eulerian_path(G):
    """A walk using every edge exactly once (a circuit when there is one), as its edges ``(u, v)`` in order.

    Raises:
        ValueError: There is none.
    """
    walk = _euler(G, False)
    if walk is None:
        raise _ValueError("the graph has no Euler path")
    return walk


def is_eulerian(G):
    """Whether the graph has an Euler circuit (isolated vertices ignored; networkx's also asks them away)."""
    return _euler(G, True) is not None


def transitive_closure(G):
    """The transitive closure of a directed graph: each vertex's set of the vertices a non-empty path reaches (the
    vertex itself only when it lies on a cycle)."""
    g = _directed(G, "transitive_closure")
    reach = _logical.graph_transitive_closure(g._g)
    return {g._label(v): set(g._labels(row)) for v, row in enumerate(reach)}

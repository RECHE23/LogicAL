"""Informational timings of LogicAL's Python binding against PySAT (CaDiCaL 1.5.3, MiniSat 2.2), networkx and OR-Tools
CP-SAT, in process, on the same instances; every answer is checked against the others. Prints markdown tables.

SAT: uniform random 3-SAT at the threshold ratio 4.26 (several seeds per size, satisfiable and not), pigeonhole
formulas, and a sequence of incremental solves under assumptions; the time counts loading the clauses and solving.
Graphs: a random G(n, m) with m = 4n and weights in [1, 100]; logical.graph is timed on its own graph type and
networkx on its own (both built beforehand, the conversion timed apart). Matching and cliques run on smaller graphs,
networkx's blossom being cubic. Constraints: N-queens (a first solution, and every solution), SEND+MORE=MONEY, a hard
sudoku and Golomb rulers (optimisation), each modelled the same way in logical.csp and CP-SAT, CP-SAT on one worker;
the time counts building the model and solving. Logic: naive reverse of a 30-element list (496 inferences), in
logical inferences per second, and Datalog's transitive closure of random graphs against a semi-naive evaluation in
Python sets. Benchmarks inform; nothing here gates.

    python3 benchmarks/py_bench_compare.py [--quick] [--only sat|graph|csp|logic]
"""
import argparse
import itertools
import random
import sys
import time

from logical import csp, graph, logic, sat

try:
    from pysat.solvers import Cadical153, Minisat22
except ImportError:  # pragma: no cover
    Cadical153 = Minisat22 = None
try:
    import networkx as nx
except ImportError:  # pragma: no cover
    nx = None
try:
    from ortools.sat.python import cp_model
except ImportError:  # pragma: no cover
    cp_model = None


def best_of(repeat, call):
    """The best wall time of `repeat` runs, and the last answer."""
    best, answer = float("inf"), None
    for _ in range(repeat):
        start = time.perf_counter()
        answer = call()
        best = min(best, time.perf_counter() - start)
    return best, answer


def fmt(seconds):
    return f"{seconds * 1e3:.1f} ms" if seconds < 1 else f"{seconds:.2f} s"


def satisfies(model, clauses):
    true = set(model)
    return all(any(lit in true for lit in c) for c in clauses)


def sat_rows(quick):
    rows = []
    if Minisat22 is None:
        print("PySAT is not importable: the SAT rows are skipped", file=sys.stderr)
        return rows

    def ours(clauses):
        with sat.Solver(bootstrap_with=clauses) as s:
            answer = s.solve()
            if answer:
                assert satisfies(s.model(), clauses)
            return answer

    def theirs(kind, clauses):
        with kind(bootstrap_with=clauses) as s:
            return s.solve()

    sizes = [100, 150] if quick else [150, 200, 250]
    for n in sizes:
        seeds = range(5 if quick else 10)
        formulas = [sat.random_k_cnf(n, round(4.26 * n), 3, seed)[1] for seed in seeds]
        t_ours, a_ours = best_of(1, lambda: [ours(f) for f in formulas])
        t_cad, a_cad = best_of(1, lambda: [theirs(Cadical153, f) for f in formulas])
        t_mini, a_mini = best_of(1, lambda: [theirs(Minisat22, f) for f in formulas])
        assert a_ours == a_cad == a_mini, (a_ours, a_cad, a_mini)
        rows.append((f"random 3-SAT n={n}, {len(formulas)} formulas ({sum(a_ours)} SAT)", t_ours, t_cad, t_mini))
    for p in ([8, 9] if quick else [9, 10]):
        clauses = sat.pigeonhole(p, p - 1)[1]
        t_ours, a = best_of(1, lambda: ours(clauses))
        t_cad, b = best_of(1, lambda: theirs(Cadical153, clauses))
        t_mini, c = best_of(1, lambda: theirs(Minisat22, clauses))
        assert a is b is c is False
        rows.append((f"pigeonhole PHP({p}, {p - 1}) (UNSAT)", t_ours, t_cad, t_mini))
    n = 200
    clauses = sat.random_k_cnf(n, round(3.9 * n), 3, 7)[1]
    rng = random.Random(3)
    queries = [[v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), 6)] for _ in range(200)]

    def incremental(make):
        with make(bootstrap_with=clauses) as s:
            return [s.solve(assumptions=q) for q in queries]

    t_ours, a = best_of(1, lambda: incremental(sat.Solver))
    t_cad, b = best_of(1, lambda: incremental(Cadical153))
    t_mini, c = best_of(1, lambda: incremental(Minisat22))
    assert a == b == c
    rows.append((f"200 solves under assumptions, n={n} ({sum(a)} SAT)", t_ours, t_cad, t_mini))
    return rows


def random_graph(rng, n, m):
    edges = []
    for _ in range(m):
        u = rng.randrange(n)
        v = (u + 1 + rng.randrange(n - 1)) % n
        edges.append((u, v, rng.randint(1, 100)))
    return edges


def graph_rows(quick):
    rows = []
    if nx is None:
        print("networkx is not importable: the graph rows are skipped", file=sys.stderr)
        return rows
    rng = random.Random(1)
    n = 20000 if quick else 100000
    edges = random_graph(rng, n, 4 * n)
    t_build, (g, d) = best_of(1, lambda: (graph.Graph(n, edges), graph.DiGraph(n, edges)))
    G = nx.Graph()
    G.add_nodes_from(range(n))
    G.add_weighted_edges_from(edges)
    D = nx.DiGraph()
    D.add_nodes_from(range(n))
    D.add_weighted_edges_from(edges)
    simple = graph.Graph(G)  # networkx's simple graph merges parallel edges: compare on the same edge set
    sdi = graph.DiGraph(D)
    rows.append((f"build Graph + DiGraph, n={n}, m={4 * n}", t_build, None))
    t_conv, _ = best_of(1, lambda: graph.Graph(G))
    rows.append((f"convert a networkx Graph, n={n}", t_conv, None))
    rep = 3
    checks = [
        ("BFS (vertices reached)", lambda: sorted(graph.bfs(simple, 0)), lambda: sorted([0] + [v for _, v in nx.bfs_edges(G, 0)])),
        ("connected components", lambda: len(graph.connected_components(simple)),
         lambda: nx.number_connected_components(G)),
        ("strongly connected components", lambda: len(graph.strongly_connected_components(sdi)),
         lambda: nx.number_strongly_connected_components(D)),
        ("Dijkstra, one source", lambda: graph.shortest_path_lengths(sdi, 0),
         lambda: dict(nx.single_source_dijkstra_path_length(D, 0))),
        ("Bellman-Ford, one source", lambda: graph.shortest_path_lengths(sdi, 0, "bellman_ford"),
         lambda: dict(nx.single_source_bellman_ford_path_length(D, 0))),
        ("minimum spanning tree (weight)", lambda: sum(w for *_, w in graph.minimum_spanning_tree(simple)),
         lambda: nx.minimum_spanning_tree(G).size(weight="weight")),
        ("maximum flow value", lambda: graph.maximum_flow_value(sdi, 0, n - 1),
         lambda: nx.maximum_flow_value(D, 0, n - 1, capacity="weight")),
        ("bridges", lambda: {frozenset(e) for e in graph.bridges(simple)}, lambda: {frozenset(e) for e in nx.bridges(G)}),
        ("articulation points", lambda: set(graph.articulation_points(simple)), lambda: set(nx.articulation_points(G))),
        ("greedy colouring (largest first)", lambda: graph.greedy_color(simple), lambda: nx.greedy_color(G)),
    ]
    for name, mine, theirs in checks:
        t_mine, a = best_of(rep, mine)
        t_nx, b = best_of(1, theirs)
        assert a == b, name
        rows.append((f"{name}, n={n}, m={4 * n}", t_mine, t_nx))
    small = 2000
    sedges = random_graph(random.Random(2), small, 3 * small)
    sD = nx.DiGraph()
    sD.add_nodes_from(range(small))
    sD.add_edges_from((u, v) for u, v, _ in sedges)
    sd = graph.DiGraph(sD)
    t_mine, a = best_of(rep, lambda: graph.transitive_closure(sd))
    t_nx, b = best_of(1, lambda: nx.transitive_closure(sD, reflexive=False))
    assert a == {v: set(b.successors(v)) for v in range(small)}
    rows.append((f"transitive closure, n={small}, m={3 * small}", t_mine, t_nx))
    m_n = 1000 if quick else 3000
    mG = nx.Graph(nx.gnm_random_graph(m_n, 3 * m_n, seed=5))
    mg = graph.Graph(mG)
    t_mine, a = best_of(rep, lambda: len(graph.maximum_matching(mg)))
    t_nx, b = best_of(1, lambda: len(nx.max_weight_matching(mG, maxcardinality=True)))
    assert a == b
    rows.append((f"maximum matching (blossom), n={m_n}, m={3 * m_n}", t_mine, t_nx))
    left = 5000 if quick else 20000
    brng = random.Random(6)
    adjacency = [brng.sample(range(left), 4) for _ in range(left)]
    B = nx.Graph()
    B.add_nodes_from(("L", i) for i in range(left))
    B.add_nodes_from(("R", j) for j in range(left))
    B.add_edges_from((("L", i), ("R", j)) for i, row in enumerate(adjacency) for j in row)
    t_mine, a = best_of(rep, lambda: len(graph.max_bipartite_matching(adjacency)))
    t_nx, b = best_of(1, lambda: len(nx.bipartite.hopcroft_karp_matching(B, [("L", i) for i in range(left)])) // 2)
    assert a == b
    rows.append((f"bipartite matching (Hopcroft-Karp), {left} + {left}, m={4 * left}", t_mine, t_nx))
    cG = nx.gnp_random_graph(200, 0.3, seed=9)
    cg = graph.Graph(cG)
    t_mine, a = best_of(rep, lambda: len(graph.max_clique(cg)))
    t_nx, b = best_of(1, lambda: max(len(c) for c in nx.find_cliques(cG)))
    assert a == b
    rows.append(("maximum clique, G(200, 0.3)", t_mine, t_nx))
    return rows


# -- constraints ---------------------------------------------------------------------------------------------------

def queens_ours(n):
    m = csp.Model()
    q = m.int_vars(n, 0, n - 1, "q")
    m.all_different(q)
    m.all_different(q, offsets=range(n))
    m.all_different(q, offsets=[-i for i in range(n)])
    return m, q


def queens_theirs(n):
    m = cp_model.CpModel()
    q = [m.NewIntVar(0, n - 1, f"q{i}") for i in range(n)]
    m.AddAllDifferent(q)
    m.AddAllDifferent([q[i] + i for i in range(n)])
    m.AddAllDifferent([q[i] - i for i in range(n)])
    return m, q


def cp_solver(enumerate_all=False):
    solver = cp_model.CpSolver()
    solver.parameters.num_workers = 1
    if enumerate_all:
        solver.parameters.enumerate_all_solutions = True
    return solver


def check_queens(cols):
    n = len(cols)
    assert len(set(cols)) == n and len({c + i for i, c in enumerate(cols)}) == n
    assert len({c - i for i, c in enumerate(cols)}) == n


def send_more(build):
    letters = "SENDMORY"
    weights = [1000, 100, 10, 1, 1000, 100, 10, 1, -10000, -1000, -100, -10, -1]
    word = "SENDMOREMONEY"
    if build == "ours":
        m = csp.Model()
        v = {c: m.int_var(0, 9, c) for c in letters}
        m.all_different(list(v.values()))
        m.add(sum(w * v[c] for w, c in zip(weights, word)) == 0)
        m.add(v["S"] >= 1)
        m.add(v["M"] >= 1)
        r = csp.solve(m)
        return {c: r[x] for c, x in v.items()}
    m = cp_model.CpModel()
    v = {c: m.NewIntVar(0, 9, c) for c in letters}
    m.AddAllDifferent(list(v.values()))
    m.Add(sum(w * v[c] for w, c in zip(weights, word)) == 0)
    m.Add(v["S"] >= 1)
    m.Add(v["M"] >= 1)
    solver = cp_solver()
    solver.Solve(m)
    return {c: solver.Value(x) for c, x in v.items()}


# "AI Escargot", a sudoku built to be hard for human solving.
SUDOKU = ("1....7.9..3..2...8..96..5....53..9...1..8...26....4...3......1..4......7..7...3..")


def sudoku(build):
    givens = [(i // 9, i % 9, int(c)) for i, c in enumerate(SUDOKU) if c != "."]
    if build == "ours":
        m = csp.Model()
        cell = [[m.int_var(1, 9) for _ in range(9)] for _ in range(9)]
        add_all_different = m.all_different
    else:
        m = cp_model.CpModel()
        cell = [[m.NewIntVar(1, 9, f"c{r}{c}") for c in range(9)] for r in range(9)]
        add_all_different = m.AddAllDifferent
    for r, c, v in givens:
        (m.add if build == "ours" else m.Add)(cell[r][c] == v)
    for i in range(9):
        add_all_different(cell[i])
        add_all_different([cell[r][i] for r in range(9)])
        add_all_different([cell[3 * (i // 3) + r][3 * (i % 3) + c] for r in range(3) for c in range(3)])
    if build == "ours":
        r = csp.solve(m)
        grid = [[r[x] for x in row] for row in cell]
    else:
        solver = cp_solver()
        solver.Solve(m)
        grid = [[solver.Value(x) for x in row] for row in cell]
    for i in range(9):
        assert sorted(grid[i]) == list(range(1, 10)) and sorted(grid[r][i] for r in range(9)) == list(range(1, 10))
    return grid


def golomb(n, build):
    top = n * n
    if build == "ours":
        m = csp.Model()
        marks = m.int_vars(n, 0, top, "m")
        m.add(marks[0] == 0)
        m.add(marks[i] < marks[i + 1] for i in range(n - 1))
        diffs = []
        for i, j in itertools.combinations(range(n), 2):
            d = m.int_var(1, top)
            m.add(d == marks[j] - marks[i])
            diffs.append(d)
        m.all_different(diffs)
        m.add(diffs[0] < diffs[-1])  # symmetry: first gap below the last
        m.minimize(marks[-1])
        r = csp.solve(m)
        assert r.status == "optimal"
        return r.objective
    m = cp_model.CpModel()
    marks = [m.NewIntVar(0, top, f"m{i}") for i in range(n)]
    m.Add(marks[0] == 0)
    for i in range(n - 1):
        m.Add(marks[i] < marks[i + 1])
    diffs = []
    for i, j in itertools.combinations(range(n), 2):
        d = m.NewIntVar(1, top, f"d{i}{j}")
        m.Add(d == marks[j] - marks[i])
        diffs.append(d)
    m.AddAllDifferent(diffs)
    m.Add(diffs[0] < diffs[-1])
    m.Minimize(marks[-1])
    solver = cp_solver()
    assert solver.Solve(m) == cp_model.OPTIMAL
    return round(solver.ObjectiveValue())


def csp_rows(quick):
    rows = []
    if cp_model is None:
        print("OR-Tools is not importable: the constraint rows are skipped", file=sys.stderr)
        return rows
    for n in ([20, 50] if quick else [20, 50, 100]):
        def ours(n=n):
            m, q = queens_ours(n)
            r = csp.solve(m)
            cols = [r[x] for x in q]
            check_queens(cols)
            return True

        def theirs(n=n):
            m, q = queens_theirs(n)
            solver = cp_solver()
            solver.Solve(m)
            check_queens([solver.Value(x) for x in q])
            return True

        t_ours, _ = best_of(3, ours)
        t_theirs, _ = best_of(3, theirs)
        rows.append((f"{n}-queens, a first solution", t_ours, t_theirs))
    for n, count in ([(8, 92), (10, 724)] if quick else [(8, 92), (10, 724), (11, 2680)]):
        def ours_all(n=n):
            m, _ = queens_ours(n)
            return sum(1 for _ in csp.solve_all(m))

        class Counter(cp_model.CpSolverSolutionCallback):
            def __init__(self):
                super().__init__()
                self.count = 0

            def on_solution_callback(self):
                self.count += 1

        def theirs_all(n=n):
            m, _ = queens_theirs(n)
            counter = Counter()
            cp_solver(True).Solve(m, counter)
            return counter.count

        t_ours, a = best_of(3, ours_all)
        t_theirs, b = best_of(1, theirs_all)
        assert a == b == count
        rows.append((f"{n}-queens, all {count} solutions", t_ours, t_theirs))
    t_ours, a = best_of(3, lambda: send_more("ours"))
    t_theirs, b = best_of(3, lambda: send_more("theirs"))
    assert a == b
    rows.append(("SEND+MORE=MONEY", t_ours, t_theirs))
    t_ours, a = best_of(3, lambda: sudoku("ours"))
    t_theirs, b = best_of(3, lambda: sudoku("theirs"))
    assert a == b
    rows.append(("sudoku (AI Escargot)", t_ours, t_theirs))
    for n, length in ([(7, 25), (8, 34)] if quick else [(7, 25), (8, 34), (9, 44)]):
        t_ours, a = best_of(1, lambda n=n: golomb(n, "ours"))
        t_theirs, b = best_of(1, lambda n=n: golomb(n, "theirs"))
        assert a == b == length, (a, b)
        rows.append((f"Golomb ruler, {n} marks (optimal length {length})", t_ours, t_theirs))
    return rows


# -- logic -----------------------------------------------------------------------------------------------------------

NREV = """
app([], L, L).
app([H|T], L, [H|R]) :- app(T, L, R).
nrev([], []).
nrev([H|T], R) :- nrev(T, RT), app(RT, [H], R).
bench(0) :- !.
bench(N) :- nrev([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30], _),
            M is N - 1, bench(M).
"""


def python_closure(edges):
    """Semi-naive transitive closure in Python sets: the reference a Python program would write."""
    successors = {}
    for a, b in edges:
        successors.setdefault(a, set()).add(b)
    reach = set(edges)
    delta = set(edges)
    while delta:
        new = {(a, c) for a, b in delta for c in successors.get(b, ())} - reach
        reach |= new
        delta = new
    return reach


def logic_rows(quick):
    rows = []
    p = logic.Program(NREV)
    for n in ([2000] if quick else [2000, 20000]):
        t, r = best_of(3, lambda n=n: p.solve_all(f"bench({n})", max_inferences=None))
        assert r.status == "exhausted" and len(r) == 1
        lips = r.inferences / t
        rows.append((f"nrev30 x {n} ({r.inferences} inferences): {lips / 1e6:.1f} M LIPS", t, None))
    rng = random.Random(4)
    for n, m in ([(200, 600)] if quick else [(200, 600), (1000, 3000)]):
        edges = {(rng.randrange(n), rng.randrange(n)) for _ in range(m)}
        source = "".join(f"edge({a}, {b}).\n" for a, b in edges)
        source += "path(X, Y) :- edge(X, Y).\npath(X, Y) :- path(X, Z), edge(Z, Y).\n"

        def ours(source=source):
            return set(logic.Datalog(source).facts("path", 2))

        t_ours, a = best_of(3, ours)
        t_theirs, b = best_of(3, lambda edges=edges: python_closure(edges))
        assert a == b
        rows.append((f"Datalog transitive closure, n={n}, m={len(edges)} ({len(a)} facts)", t_ours, t_theirs))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--quick", action="store_true", help="smaller instances")
    parser.add_argument("--only", choices=["sat", "graph", "csp", "logic"], help="one family of workloads")
    args = parser.parse_args()
    if args.only in (None, "logic"):
        print("| Logic workload | LogicAL | Python sets | speed-up |")
        print("| --- | ---: | ---: | ---: |")
        for name, ours, theirs in logic_rows(args.quick):
            if theirs is None:
                print(f"| {name} | {fmt(ours)} | | |", flush=True)
            else:
                print(f"| {name} | {fmt(ours)} | {fmt(theirs)} | {theirs / ours:.2f}x |", flush=True)
        print()
        if args.only == "logic":
            return
    if args.only in (None, "csp"):
        print("| Constraint workload | LogicAL | CP-SAT (1 worker) | speed-up |")
        print("| --- | ---: | ---: | ---: |")
        for name, ours, theirs in csp_rows(args.quick):
            print(f"| {name} | {fmt(ours)} | {fmt(theirs)} | {theirs / ours:.2f}x |", flush=True)
        print()
        if args.only == "csp":
            return
    print("| SAT workload | LogicAL | PySAT CaDiCaL 1.5.3 | PySAT MiniSat 2.2 |")
    print("| --- | ---: | ---: | ---: |")
    for name, ours, cad, mini in sat_rows(args.quick):
        print(f"| {name} | {fmt(ours)} | {fmt(cad)} | {fmt(mini)} |")
    print()
    print("| Graph workload | LogicAL | networkx | speed-up |")
    print("| --- | ---: | ---: | ---: |")
    for name, ours, theirs in graph_rows(args.quick):
        if theirs is None:
            print(f"| {name} | {fmt(ours)} | | |")
        else:
            print(f"| {name} | {fmt(ours)} | {fmt(theirs)} | {theirs / ours:.0f}x |")


if __name__ == "__main__":
    main()

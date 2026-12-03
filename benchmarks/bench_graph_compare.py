"""Informational timings of LogicAL's graph algorithms against networkx on the same instances.

Each instance is a random graph G(n, m) with m = 4n edges, m from 10^4 to --max-edges (10^5 by default; 10^6 takes
networkx minutes), weights in [1, 100]. LogicAL is timed through fuzz/graph_driver.cpp run with `--time`, which
reports the solve alone (graph construction included, parsing excluded); networkx is timed on the call alone, its graph
built beforehand. The answers (reached vertices, component count, distance sum, spanning weight, flow value, matching
size, bridge count) must agree. Benchmarks inform; nothing here gates.

    python3 benchmarks/bench_graph_compare.py --driver build/fuzz/graph_driver [--seed S] [--max-edges M]
"""
import argparse
import random
import subprocess
import sys
import time

try:
    import networkx as nx
except ImportError as missing:
    print(f"benchmarks/bench_graph_compare.py: {missing.name} is not importable; skipping")
    sys.exit(0)


def instance(rng, n, m):
    edges = []
    for _ in range(m):
        u = rng.randrange(n)
        v = (u + 1 + rng.randrange(n - 1)) % n
        edges.append((u, v, rng.randint(1, 100)))
    return edges


def driver(path, op, directed, n, edges, a=0, b=0):
    text = f"{op} {int(directed)} {n} {len(edges)} {a} {b}\n" + "".join(f"{u} {v} {w}\n" for u, v, w in edges)
    done = subprocess.run([path, "--time"], input=text, capture_output=True, text=True, check=True)
    return float(done.stderr.split()[1]), done.stdout.split()


def timed(call):
    start = time.perf_counter()
    result = call()
    return time.perf_counter() - start, result


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--driver", default="build/fuzz/graph_driver")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--max-edges", type=int, default=100000)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    print(f"{'case':38s} {'LogicAL':>12s} {'networkx':>12s} {'ratio':>8s}")
    m = 10000
    while m <= args.max_edges:
        n = m // 4
        edges = instance(rng, n, m)
        d = nx.DiGraph()
        d.add_nodes_from(range(n))
        g = nx.Graph()
        g.add_nodes_from(range(n))
        for u, v, w in edges:
            d.add_edge(u, v, weight=w, capacity=w)
            g.add_edge(u, v, weight=w)
        # Parallel edges collapse in networkx's simple graphs; the instances keep only the last weight, so they
        # are rewritten from the simple graphs for both sides to see the same problem.
        directed_edges = [(u, v, x["weight"]) for u, v, x in d.edges(data=True)]
        undirected_edges = [(u, v, x["weight"]) for u, v, x in g.edges(data=True)]
        sink = n - 1
        cases = [
            ("bfs", True, directed_edges, 0, 0, lambda: len(list(nx.bfs_edges(d, 0))) + 1,
             lambda out: int(out[0])),
            ("scc", True, directed_edges, 0, 0, lambda: nx.number_strongly_connected_components(d),
             lambda out: int(out[0])),
            ("dijkstra", True, directed_edges, 0, 0,
             lambda: sum(nx.single_source_dijkstra_path_length(d, 0).values()),
             lambda out: sum(int(t) for t in out[:n] if t != "inf")),
            ("mst", False, undirected_edges, 0, 0,
             lambda: int(sum(x["weight"] for _, _, x in nx.minimum_spanning_edges(g, data=True))),
             lambda out: int(out[0])),
            ("cuts", False, undirected_edges, 0, 0, lambda: sum(1 for _ in nx.bridges(g)),
             lambda out: int(out[1 + int(out[0])])),
            ("maxflow", True, directed_edges, 0, sink, lambda: nx.maximum_flow_value(d, 0, sink),
             lambda out: int(out[0])),
        ]
        for op, directed, inst, a, b, oracle, read in cases:
            ours, out = driver(args.driver, op, directed, n, inst, a, b)
            theirs, want = timed(oracle)
            got = read(out)
            agree = "" if got == want else f"  DISAGREE {got} != {want}"
            print(f"{op + '_' + str(m):38s} {ours * 1e3:10.3f}ms {theirs * 1e3:10.3f}ms {theirs / ours:7.1f}x{agree}")
        left = [[] for _ in range(n)]
        bg = nx.Graph()
        bg.add_nodes_from(("L", u) for u in range(n))
        bg.add_nodes_from(("R", v) for v in range(n))
        for u, v, _ in edges:
            left[u].append(v)
            bg.add_edge(("L", u), ("R", v))
        hk_edges = [(u, v, 1) for u in range(n) for v in left[u]]
        text = f"hk 0 {n} {len(hk_edges)} {n} 0\n" + "".join(f"{u} {v} 1\n" for u, v, _ in hk_edges)
        done = subprocess.run([args.driver, "--time"], input=text, capture_output=True, text=True, check=True)
        ours, got = float(done.stderr.split()[1]), int(done.stdout.split()[0])
        theirs, matching = timed(lambda: nx.bipartite.hopcroft_karp_matching(bg, [("L", u) for u in range(n)]))
        want = len(matching) // 2
        agree = "" if got == want else f"  DISAGREE {got} != {want}"
        print(f"{'hopcroft_karp_' + str(m):38s} {ours * 1e3:10.3f}ms {theirs * 1e3:10.3f}ms {theirs / ours:7.1f}x{agree}")
        m *= 10
    return 0


if __name__ == "__main__":
    sys.exit(main())

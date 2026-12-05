#!/usr/bin/env python3
"""Competitor graph benchmark runner for networkx, igraph, and networkit.

Uses the exact same SNAP edge-list canonicalisation, deterministic edge weights, and hub source/sink selection as
benchmarks/compete/graph_runner.cpp so every answer is directly comparable across all graph libraries.

Prints one JSON line:
  {"tool":..., "instance":..., "answer":..., "seconds":..., "peak_rss_kb":..., ...}

Exits with code 3 (and answer "UNSUPPORTED") when a library does not implement the requested algorithm.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import resource
import sys
import time
from typing import Dict, List, Optional, Tuple


UNDIRECTED_ALGOS = {"cc", "mst", "bridges", "matching"}
WEIGHTED_ALGOS = {"dijkstra", "mst", "maxflow"}


def peak_rss_kb() -> int:
    if sys.platform.startswith("linux"):
        try:
            with open("/proc/self/status", "r", encoding="utf-8") as fh:
                for line in fh:
                    if line.startswith("VmHWM:"):
                        return int(line.split()[1])
        except OSError:
            pass
    rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    if sys.platform == "darwin":
        return int(rss // 1024)
    return int(rss)


def edge_weight(u: int, v: int) -> int:
    return ((u * 31 + v * 17) % 100) + 1


def load_snap(path: str, undirected: bool) -> Tuple[int, List[Tuple[int, int, int]], int, int]:
    """Loads and canonicalises a SNAP edge list identically to graph_runner.cpp."""
    raw: List[Tuple[int, int]] = []
    node_set = set()
    with open(path, "r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            u, v = int(parts[0]), int(parts[1])
            node_set.add(u)
            node_set.add(v)
            raw.append((u, v))

    nodes = sorted(node_set)
    n = len(nodes)
    if n == 0:
        raise ValueError("empty graph")
    remap = {old: idx for idx, old in enumerate(nodes)}

    dir_set = set()
    for u_raw, v_raw in raw:
        u = remap[u_raw]
        v = remap[v_raw]
        if u != v:
            dir_set.add((u, v))
    dir_pairs = sorted(dir_set)

    out_deg = [0] * n
    in_deg = [0] * n
    for u, v in dir_pairs:
        out_deg[u] += 1
        in_deg[v] += 1

    best1 = max(range(n), key=lambda v: (out_deg[v] * in_deg[v], out_deg[v], -v))
    if n > 1:
        others = [v for v in range(n) if v != best1]
        if any(out_deg[v] * in_deg[v] > 0 for v in others):
            best2 = max(others, key=lambda v: (out_deg[v] * in_deg[v], out_deg[v], -v))
        else:
            best2 = max(others, key=lambda v: (in_deg[v], -v))
    else:
        best2 = 0

    if undirected:
        undir_pairs = sorted({(u, v) if u < v else (v, u) for u, v in dir_pairs})
        edges = [(u, v, edge_weight(u, v)) for u, v in undir_pairs]
    else:
        edges = [(u, v, edge_weight(u, v)) for u, v in dir_pairs]

    return n, edges, best1, best2


def run_networkx(
    algo: str,
    n: int,
    edges: List[Tuple[int, int, int]],
    source: int,
    sink: int,
) -> Tuple[str, float, float]:
    import networkx as nx

    t0 = time.perf_counter()
    undirected = algo in UNDIRECTED_ALGOS
    if algo == "bipartite_matching":
        bg = nx.Graph()
        bg.add_nodes_from(range(2 * n))
        bg.add_edges_from((u, n + v) for u, v, _ in edges)
        top_nodes = set(range(n))
        t1 = time.perf_counter()
        matching = nx.bipartite.hopcroft_karp_matching(bg, top_nodes=top_nodes)
        t2 = time.perf_counter()
        return f"size={len(matching) // 2}", t1 - t0, t2 - t1

    g = nx.Graph() if undirected else nx.DiGraph()
    g.add_nodes_from(range(n))
    if algo in WEIGHTED_ALGOS:
        g.add_weighted_edges_from(edges, weight="weight")
    else:
        g.add_edges_from((u, v) for u, v, _ in edges)

    t1 = time.perf_counter()
    if algo == "bfs":
        dists = nx.single_source_shortest_path_length(g, source)
        answer = f"reached={len(dists)},dist_sum={sum(dists.values())}"
    elif algo == "scc":
        comps = list(nx.strongly_connected_components(g))
        answer = f"count={len(comps)},max_size={max(len(c) for c in comps)}"
    elif algo == "wcc":
        comps = list(nx.weakly_connected_components(g))
        answer = f"count={len(comps)},max_size={max(len(c) for c in comps)}"
    elif algo == "cc":
        comps = list(nx.connected_components(g))
        answer = f"count={len(comps)},max_size={max(len(c) for c in comps)}"
    elif algo == "dijkstra":
        dists = nx.single_source_dijkstra_path_length(g, source, weight="weight")
        answer = f"reached={len(dists)},dist_sum={sum(dists.values())}"
    elif algo == "mst":
        mst_edges = list(nx.minimum_spanning_edges(g, algorithm="kruskal", weight="weight", data=True))
        answer = f"edges={len(mst_edges)},weight={sum(int(d['weight']) for _, _, d in mst_edges)}"
    elif algo == "bridges":
        b_cnt = sum(1 for _ in nx.bridges(g))
        ap_cnt = sum(1 for _ in nx.articulation_points(g))
        answer = f"bridges={b_cnt},articulation_points={ap_cnt}"
    elif algo == "maxflow":
        val = nx.maximum_flow_value(g, source, sink, capacity="weight")
        answer = f"flow={int(val)}"
    elif algo == "matching":
        m = nx.max_weight_matching(g, maxcardinality=True)
        answer = f"size={len(m)}"
    else:
        raise ValueError(f"unknown algo: {algo}")
    t2 = time.perf_counter()
    return answer, t1 - t0, t2 - t1


def run_igraph(
    algo: str,
    n: int,
    edges: List[Tuple[int, int, int]],
    source: int,
    sink: int,
) -> Tuple[Optional[str], float, float]:
    import igraph as ig

    if algo == "matching":
        # python-igraph implements bipartite matching, not general Edmonds blossom matching.
        return None, 0.0, 0.0

    t0 = time.perf_counter()
    undirected = algo in UNDIRECTED_ALGOS
    if algo == "bipartite_matching":
        bg = ig.Graph.Bipartite([False] * n + [True] * n, [(u, n + v) for u, v, _ in edges])
        t1 = time.perf_counter()
        m = bg.maximum_bipartite_matching()
        size = sum(1 for v in m.matching[:n] if v != -1)
        t2 = time.perf_counter()
        return f"size={size}", t1 - t0, t2 - t1

    g = ig.Graph(n=n, edges=[(u, v) for u, v, _ in edges], directed=not undirected)
    if algo in WEIGHTED_ALGOS:
        g.es["weight"] = [w for _, _, w in edges]

    t1 = time.perf_counter()
    if algo == "bfs":
        dists = g.distances(source=[source], mode="out")[0]
        finite = [int(round(d)) for d in dists if math.isfinite(d)]
        answer = f"reached={len(finite)},dist_sum={sum(finite)}"
    elif algo == "scc":
        comps = g.connected_components(mode="strong")
        answer = f"count={len(comps)},max_size={max(comps.sizes())}"
    elif algo in ("wcc", "cc"):
        comps = g.connected_components(mode="weak")
        answer = f"count={len(comps)},max_size={max(comps.sizes())}"
    elif algo == "dijkstra":
        dists = g.distances(source=[source], weights="weight", mode="out")[0]
        finite = [int(round(d)) for d in dists if math.isfinite(d)]
        answer = f"reached={len(finite)},dist_sum={sum(finite)}"
    elif algo == "mst":
        tree = g.spanning_tree(weights="weight")
        w_sum = int(round(sum(tree.es["weight"])))
        answer = f"edges={tree.ecount()},weight={w_sum}"
    elif algo == "bridges":
        b_cnt = len(g.bridges())
        ap_cnt = len(g.articulation_points())
        answer = f"bridges={b_cnt},articulation_points={ap_cnt}"
    elif algo == "maxflow":
        val = g.maxflow_value(source, sink, capacity="weight")
        answer = f"flow={int(round(val))}"
    else:
        raise ValueError(f"unknown algo: {algo}")
    t2 = time.perf_counter()
    return answer, t1 - t0, t2 - t1


def run_networkit(
    algo: str,
    n: int,
    edges: List[Tuple[int, int, int]],
    source: int,
    sink: int,
) -> Tuple[Optional[str], float, float]:
    import networkit as nk

    # No maxflow: nk.flow.EdmondsKarp mishandles antiparallel arcs on digraphs (networkit/networkit#1702); on
    # roadNet-CA it returned 265 where LogicAL, Boost, LEMON, networkx and igraph all returned 338.
    if algo not in {"bfs", "scc", "wcc", "cc", "dijkstra"}:
        return None, 0.0, 0.0

    nk.setNumberOfThreads(1)
    t0 = time.perf_counter()
    undirected = algo in UNDIRECTED_ALGOS
    weighted = algo in WEIGHTED_ALGOS
    g = nk.Graph(n, weighted=weighted, directed=not undirected)
    if weighted:
        for u, v, w in edges:
            g.addEdge(u, v, float(w))
    else:
        for u, v, _ in edges:
            g.addEdge(u, v)
    if algo == "maxflow":
        g.indexEdges()

    t1 = time.perf_counter()
    if algo == "bfs":
        bfs = nk.distance.BFS(g, source, storePaths=False)
        bfs.run()
        dists = bfs.getDistances()
        finite = [int(round(d)) for d in dists if d < n]
        answer = f"reached={len(finite)},dist_sum={sum(finite)}"
    elif algo == "scc":
        comp = nk.components.StronglyConnectedComponents(g)
        comp.run()
        sizes = comp.getComponentSizes()
        answer = f"count={len(sizes)},max_size={max(sizes.values())}"
    elif algo == "wcc":
        comp = nk.components.WeaklyConnectedComponents(g)
        comp.run()
        sizes = comp.getComponentSizes()
        answer = f"count={len(sizes)},max_size={max(sizes.values())}"
    elif algo == "cc":
        comp = nk.components.ConnectedComponents(g)
        comp.run()
        sizes = comp.getComponentSizes()
        answer = f"count={len(sizes)},max_size={max(sizes.values())}"
    elif algo == "dijkstra":
        dij = nk.distance.Dijkstra(g, source, storePaths=False)
        dij.run()
        dists = dij.getDistances()
        finite = [int(round(d)) for d in dists if d < 1e18]
        answer = f"reached={len(finite)},dist_sum={sum(finite)}"
    else:
        return None, 0.0, 0.0
    t2 = time.perf_counter()
    return answer, t1 - t0, t2 - t1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("tool", choices=["networkx", "igraph", "networkit"])
    ap.add_argument("graph_file")
    ap.add_argument("algo")
    ap.add_argument("--source", type=int, default=None)
    ap.add_argument("--sink", type=int, default=None)
    ap.add_argument("--instance", default=None)
    args = ap.parse_args()

    instance = args.instance or f"{os.path.basename(args.graph_file)}:{args.algo}"
    try:
        t_parse0 = time.perf_counter()
        n, edges, def_src, def_sink = load_snap(args.graph_file, args.algo in UNDIRECTED_ALGOS)
        parse_s = time.perf_counter() - t_parse0
        source = def_src if args.source is None else args.source
        sink = def_sink if args.sink is None else args.sink

        if args.tool == "networkx":
            answer, build_s, algo_s = run_networkx(args.algo, n, edges, source, sink)
        elif args.tool == "igraph":
            answer, build_s, algo_s = run_igraph(args.algo, n, edges, source, sink)
        else:
            answer, build_s, algo_s = run_networkit(args.algo, n, edges, source, sink)

        if answer is None:
            print(
                json.dumps(
                    {
                        "tool": args.tool,
                        "instance": instance,
                        "answer": "UNSUPPORTED",
                        "seconds": 0.0,
                        "peak_rss_kb": peak_rss_kb(),
                        "algo": args.algo,
                    }
                )
            )
            return 3

        rec: Dict[str, object] = {
            "tool": args.tool,
            "instance": instance,
            "answer": answer,
            "seconds": round(algo_s, 9),
            "peak_rss_kb": peak_rss_kb(),
            "algo": args.algo,
            "load_seconds": round(parse_s + build_s, 9),
            "vertices": n,
            "edges": len(edges),
            "source": source,
            "sink": sink,
        }
        print(json.dumps(rec))
        return 0
    except Exception as err:
        print(
            json.dumps(
                {
                    "tool": args.tool,
                    "instance": instance,
                    "answer": f"ERROR: {err}",
                    "seconds": 0.0,
                    "peak_rss_kb": peak_rss_kb(),
                }
            )
        )
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

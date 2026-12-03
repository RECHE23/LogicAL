"""Informational timings of LogicAL's transitive closure against NumPy and networkx on the same relations.

Each instance is a random relation on n elements with 2n random pairs (n = 256 … 2048). LogicAL is timed through
fuzz/sets_driver.cpp's `closure_count` command, a whole process run (start-up and parsing included, so small instances
favour the references); NumPy computes the closure by repeated boolean squaring (float32 matrix products, R ← R ∪ R·R
until it stops growing); networkx by `transitive_closure` (skipped above --max-networkx elements, where it takes
minutes). The three closure sizes must agree. Benchmarks inform; nothing here gates.

    python3 benchmarks/bench_sets_compare.py --driver build/sets_driver [--seed S] [--repeats R]
"""
import argparse
import random
import subprocess
import sys
import time

try:
    import networkx as nx
    import numpy as np
except ImportError as missing:
    print(f"benchmarks/bench_sets_compare.py: {missing.name} is not importable; skipping")
    sys.exit(0)


def instance(rng, n):
    return [(rng.randrange(n), rng.randrange(n)) for _ in range(2 * n)]


def driver_closure(driver, n, pairs):
    line = " ".join(["closure_count", str(n), str(n), str(len(pairs))] + [f"{a} {b}" for a, b in pairs]) + "\n"
    start = time.perf_counter()
    done = subprocess.run([driver], input=line, capture_output=True, text=True, check=True)
    return time.perf_counter() - start, int(done.stdout.split()[0])


def numpy_closure(n, pairs):
    start = time.perf_counter()
    r = np.zeros((n, n), dtype=np.float32)
    for a, b in pairs:
        r[a, b] = 1.0
    count = int(np.count_nonzero(r))
    while True:
        r = np.minimum(r + r @ r, 1.0)
        grown = int(np.count_nonzero(r))
        if grown == count:
            break
        count = grown
    return time.perf_counter() - start, count


def networkx_closure(n, pairs):
    start = time.perf_counter()
    g = nx.DiGraph()
    g.add_nodes_from(range(n))
    g.add_edges_from(pairs)
    count = nx.transitive_closure(g, reflexive=False).number_of_edges()
    return time.perf_counter() - start, count


def best(timer, repeats):
    runs = [timer() for _ in range(repeats)]
    return min(t for t, _ in runs), runs[0][1]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--driver", required=True, help="the compiled fuzz/sets_driver.cpp")
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--max-networkx", type=int, default=1024)
    args = parser.parse_args()

    rng = random.Random(args.seed)
    print(f"{'n':>6} {'closure':>9} {'logical (process)':>18} {'numpy':>10} {'networkx':>10}")
    status = 0
    for n in (256, 512, 1024, 2048):
        pairs = instance(rng, n)
        t_driver, c_driver = best(lambda: driver_closure(args.driver, n, pairs), args.repeats)
        t_numpy, c_numpy = best(lambda: numpy_closure(n, pairs), args.repeats)
        if n <= args.max_networkx:
            t_nx, c_nx = best(lambda: networkx_closure(n, pairs), 1)
            nx_field = f"{t_nx:9.4f}s"
        else:
            c_nx, nx_field = c_driver, f"{'skipped':>10}"
        if not c_driver == c_numpy == c_nx:
            print(f"closure sizes disagree at n = {n}: logical {c_driver}, numpy {c_numpy}, networkx {c_nx}")
            status = 1
        print(f"{n:>6} {c_driver:>9} {t_driver:17.4f}s {t_numpy:9.4f}s {nx_field}")
    return status


if __name__ == "__main__":
    sys.exit(main())

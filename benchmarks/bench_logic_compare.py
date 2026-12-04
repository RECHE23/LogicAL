"""Informational timings of LogicAL's logic layer against SWI-Prolog and networkx on the same instances.

- Naive reverse of lists of 30 to 400 elements by SLD resolution: fuzz/logic_driver.cpp's `sld` command against
  `swipl` running the same program and query (when `swipl` is on the path). Both are timed as whole processes (start-up
  and reading included), and SWI-Prolog also reports the CPU time of the query alone; the answers must agree.
- The closure of a random graph of 1000 vertices and 3000 edges, read, computed and listed sorted (timed inside the
  driver, as the binding's `Datalog(text).facts`), against a semi-naive closure written with Python sets.
- The transitive closure of chains and random graphs: the driver's `datalog` command against networkx's
  `transitive_closure` (the pair count must be the reachable pairs') and, when present, SWI-Prolog with the closure
  predicate tabled.

Benchmarks inform; nothing here gates.

    python3 benchmarks/bench_logic_compare.py --driver build/fuzz/logic_driver [--seed S] [--repeats R]
"""
import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time

try:
    import networkx as nx
except ImportError as missing:
    print(f"benchmarks/bench_logic_compare.py: {missing.name} is not importable; skipping")
    sys.exit(0)

LISTS = ("app([], L, L). app([H|T], L, [H|R]) :- app(T, L, R). "
         "nrev([], []). nrev([H|T], R) :- nrev(T, RT), app(RT, [H], R).")
CLOSURE = "p(X, Y) :- e(X, Y). p(X, Y) :- e(X, Z), p(Z, Y)."


def timed(run, repeats):
    best, out = None, None
    for _ in range(repeats):
        start = time.perf_counter()
        out = run()
        spent = time.perf_counter() - start
        best = spent if best is None or spent < best else best
    return best, out


def driver(path, line):
    return subprocess.run([path], input=line + "\n", capture_output=True, text=True, check=True).stdout.strip()


def swipl(program, query, workdir, tabled=False):
    """SWI-Prolog's answer count and the CPU seconds of the query alone."""
    source = os.path.join(workdir, "bench.pl")
    with open(source, "w") as fh:
        if tabled:
            fh.write(":- table p/2.\n")
        fh.write(program.replace(". ", ".\n") + "\n")
        fh.write(f"run :- statistics(cputime, T0), findall(x, ({query}), L), statistics(cputime, T1), "
                 f"length(L, N), T is T1 - T0, format('~w ~6f~n', [N, T]).\n")
    out = subprocess.run(["swipl", "-q", "-g", "run", "-t", "halt", source], capture_output=True, text=True,
                         check=True).stdout.split()
    return int(out[0]), float(out[1])


def reachable_pairs(edges):
    """The pairs of the transitive closure, by a search from each source."""
    succ = {}
    for a, b in edges:
        succ.setdefault(a, set()).add(b)
    total = 0
    for source in succ:
        seen, stack = set(), list(succ[source])
        while stack:
            x = stack.pop()
            if x not in seen:
                seen.add(x)
                stack.extend(succ.get(x, ()))
        total += len(seen)
    return total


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


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--driver", required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--repeats", type=int, default=3)
    args = ap.parse_args()
    rng = random.Random(args.seed)
    have_swipl = shutil.which("swipl") is not None
    if not have_swipl:
        print("swipl is not on the path: the SLD comparison is skipped")
    with tempfile.TemporaryDirectory() as work:
        print(f"{'workload':28s} {'logical (s)':>12s} {'reference (s)':>14s}  reference")
        for n in (30, 100, 400):
            items = "[" + ",".join(str(k) for k in range(1, n + 1)) + "]"
            query = f"nrev({items}, R)"
            mine, out = timed(lambda: driver(args.driver, f"sld 100000000 10 1 {LISTS} @@ {query}"), args.repeats)
            assert out.startswith("exhausted\tR = [" + str(n)), out[:80]
            if have_swipl:
                theirs, (count, cpu) = timed(lambda: swipl(LISTS, query, work), args.repeats)
                assert count == 1
                print(f"{'nrev ' + str(n):28s} {mine:12.4f} {theirs:14.4f}  swipl (query alone {cpu:.4f} s)")
            else:
                print(f"{'nrev ' + str(n):28s} {mine:12.4f} {'-':>14s}")
        graphs = [("chain", [(k, k + 1) for k in range(n)], n) for n in (100, 300)]
        graphs += [("random", [(rng.randrange(n), rng.randrange(n)) for _ in range(2 * n)], n) for n in (200, 500)]
        for kind, edges, n in graphs:
            program = " ".join(f"e({a}, {b})." for a, b in edges) + " " + CLOSURE
            mine, out = timed(lambda: driver(args.driver, f"datalog {program} @@ p(X, Y)"), args.repeats)
            pairs = out.count("\t")
            g = nx.DiGraph(edges)
            theirs, _ = timed(lambda: nx.transitive_closure(g, reflexive=False), args.repeats)
            assert reachable_pairs(edges) == pairs, (reachable_pairs(edges), pairs)
            line = f"{'closure ' + kind + ' ' + str(n):28s} {mine:12.4f} {theirs:14.4f}  networkx"
            if have_swipl:
                swi, (count, cpu) = timed(lambda: swipl(program, "p(X, Y)", work, tabled=True), args.repeats)
                assert count == pairs, (count, pairs)
                line += f"; swipl tabled {swi:.4f} s (query alone {cpu:.4f} s)"
            print(line)
        # The closure of a random graph of 1000 vertices and 3000 edges, read, computed and listed sorted (timed
        # inside the driver), against a semi-naive closure written with Python sets.
        rng4 = random.Random(4)
        edges = {(rng4.randrange(1000), rng4.randrange(1000)) for _ in range(3000)}
        program = " ".join(f"e({a}, {b})." for a, b in edges) + " " + CLOSURE
        best = None
        for _ in range(args.repeats):
            count, seconds = driver(args.driver, f"datalog_timed {program} @@ p 2").split()
            best = float(seconds) if best is None or float(seconds) < best else best
        theirs, reach = timed(lambda: python_closure(edges), args.repeats)
        assert int(count) == len(reach), (count, len(reach))
        print(f"{'closure random 1000 (sets)':28s} {best:12.4f} {theirs:14.4f}  Python sets ({theirs / best:.1f}x), "
              f"{len(reach)} facts")


if __name__ == "__main__":
    main()

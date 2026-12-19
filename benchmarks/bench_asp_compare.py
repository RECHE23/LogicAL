"""Informational timings of LogicAL's answer set solver against clingo on the same programs.

Classic ASP problems, generated from a seed:

- N queens (n = 20 … 80), first answer set: grounding-heavy, 2n³ diagonal constraints.
- Graph colouring of random graphs with three or four colours, first answer set (or none).
- Hamiltonian cycles in random graphs around a hidden cycle, with a reachability rule, first answer set: positive
  recursion, loop nogoods.
- Transitive closure of random graphs, the single answer set: pure grounding (Datalog).
- Pigeonhole (n + 1 pigeons, n holes), unsatisfiable: search with cardinality constraints.
- Knapsack and weighted set cover: `#maximize`/`#minimize`, proven optimum.

Both are timed as whole processes (start-up, parsing, grounding and solving), LogicAL through fuzz/asp_driver.cpp
(`--first` or `--optimise`), clingo through its executable or `python -m clingo`. The outcomes must agree:
satisfiability, the atom count of the closure's answer set, the optimum's costs. Benchmarks inform; nothing here gates.

    python3 benchmarks/bench_asp_compare.py --driver build/fuzz/asp_driver [--clingo CMD] [--seed S] [--repeats R]
"""
import argparse
import random
import shlex
import shutil
import subprocess
import sys
import time


def queens(n):
    return (f"#const n = {n}. r(1..n). 1 {{ q(X,Y) : r(Y) }} 1 :- r(X). :- r(Y), #count{{X : q(X,Y)}} > 1.\n"
            ":- q(X,Y), q(X2,Y2), X < X2, X2 - X = |Y2 - Y|.\n")


def edges(rng, n, m):
    pairs = set()
    while len(pairs) < m:
        a, b = rng.randrange(n), rng.randrange(n)
        if a != b:
            pairs.add((min(a, b), max(a, b)))
    return sorted(pairs)


def colouring(rng, n, m, k):
    facts = " ".join(f"e({a},{b})." for a, b in edges(rng, n, m))
    return (f"v(0..{n - 1}). c(1..{k}). {facts}\n"
            "1 { col(V,C) : c(C) } 1 :- v(V). :- e(V,W), col(V,C), col(W,C).\n")


def hamiltonian(rng, n, m):
    facts = " ".join(f"e({a},{b}). e({b},{a})." for a, b in edges(rng, n, m))
    order = list(range(1, n))
    rng.shuffle(order)
    order = [0] + order
    # A hidden cycle through a random order: there is always one to find among the random edges.
    ring = " ".join(f"e({order[k]},{order[(k + 1) % n]}). e({order[(k + 1) % n]},{order[k]})." for k in range(n))
    return (f"v(0..{n - 1}). {facts} {ring}\n"
            "{ in(X,Y) } :- e(X,Y). :- v(X), #count{Y : in(X,Y)} != 1. :- v(Y), #count{X : in(X,Y)} != 1.\n"
            "reach(0). reach(Y) :- reach(X), in(X,Y). :- v(X), not reach(X).\n")


def closure(rng, n, m):
    facts = " ".join(f"e({rng.randrange(n)},{rng.randrange(n)})." for _ in range(m))
    return f"{facts}\np(X,Y) :- e(X,Y). p(X,Z) :- e(X,Y), p(Y,Z).\n"


def pigeons(n):
    return (f"p(1..{n + 1}). h(1..{n}). 1 {{ in(P,H) : h(H) }} 1 :- p(P).\n"
            ":- h(H), #count{P : in(P,H)} > 1.\n")


def knapsack(rng, n):
    items = " ".join(f"item({i},{rng.randint(5, 40)},{rng.randint(3, 30)})." for i in range(n))
    capacity = 8 * n
    return (f"{items}\n{{ take(I) : item(I,_,_) }}.\n:- #sum{{ W,I : take(I), item(I,W,_) }} > {capacity}.\n"
            "#maximize{ V,I : take(I), item(I,_,V) }.\n")


def cover(rng, elements, sets):
    lines = []
    for s in range(sets):
        lines.append(f"cost({s},{rng.randint(1, 9)}).")
        lines.extend(f"has({s},{e})." for e in rng.sample(range(elements), rng.randint(2, 6)))
    lines.extend(f"has({e % sets},{e})." for e in range(elements))  # a cover exists
    return (" ".join(lines) + f"\nel(0..{elements - 1}). {{ pick(S) : cost(S,_) }}.\n"
            ":- el(E), not covered(E). covered(E) :- has(S,E), pick(S).\n#minimize{ C,S : pick(S), cost(S,C) }.\n")


def outcome(text, optimise, count):
    """The comparable outcome of either solver's output."""
    lines = text.splitlines()
    if any(line.startswith("UNSATISFIABLE") for line in lines):
        return "unsatisfiable"
    if optimise:
        costs = [line.split(":", 1)[1].split() for line in lines if line.startswith("Optimization:")]
        return "optimum " + " ".join(costs[-1]) if costs else "no optimum"
    for k, line in enumerate(lines):
        if line.startswith("Answer:"):
            rest = line.split(":", 1)[1].split()
            # clingo prints "Answer: 1 (Time: …)" and the atoms on the next line; the driver the atoms on this one.
            atoms = lines[k + 1].split() if rest and rest[0].isdigit() and k + 1 < len(lines) else rest
            return f"satisfiable, {len(atoms)} atoms" if count else "satisfiable"
    return "no answer"


def run(command, program, timeout):
    start = time.perf_counter()
    try:
        done = subprocess.run(command, input=program, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None, "timeout"
    return time.perf_counter() - start, done.stdout


def best(command, program, repeats, timeout):
    spent, out = None, ""
    for _ in range(repeats):
        t, out = run(command, program, timeout)
        if t is None:
            return None, out
        spent = t if spent is None or t < spent else spent
    return spent, out


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--driver", required=True, help="the compiled fuzz/asp_driver.cpp")
    parser.add_argument("--clingo", default=None, help="the clingo command (default: clingo, else python -m clingo)")
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=300)
    args = parser.parse_args()

    clingo = shlex.split(args.clingo) if args.clingo else (
        ["clingo"] if shutil.which("clingo") else [sys.executable, "-m", "clingo"])
    if subprocess.run(clingo + ["--version"], capture_output=True).returncode != 0:
        print("benchmarks/bench_asp_compare.py: clingo is not available; skipping")
        return 0

    rng = random.Random(args.seed)
    cases = [(f"queens {n}", queens(n), False, False) for n in (20, 40, 80)]
    cases += [(f"colouring {n}/{m}/{k}", colouring(rng, n, m, k), False, False)
              for n, m, k in ((200, 400, 3), (300, 900, 4), (120, 600, 4))]
    cases += [(f"hamiltonian {n}/{m}", hamiltonian(rng, n, m), False, False) for n, m in ((60, 160), (300, 900), (600, 1800))]
    cases += [(f"closure {n}/{m}", closure(rng, n, m), False, True) for n, m in ((200, 400), (400, 800))]
    cases += [(f"pigeonhole {n}", pigeons(n), False, False) for n in (8, 9, 10)]
    cases += [(f"knapsack {n}", knapsack(rng, n), True, False) for n in (20, 25, 30)]
    cases += [(f"set cover {e}/{s}", cover(rng, e, s), True, False) for e, s in ((30, 20), (50, 35), (80, 50))]

    print(f"{'instance':<22} {'outcome':<26} {'logical':>10} {'clingo':>10} {'ratio':>7}")
    status = 0
    for name, program, optimise, count in cases:
        ours = [args.driver, "--optimise" if optimise else "--first"]
        theirs = clingo + (["--opt-mode=opt", "0"] if optimise else ["1"])
        t_ours, o_ours = best(ours, program, args.repeats, args.timeout)
        t_theirs, o_theirs = best(theirs, program, args.repeats, args.timeout)
        r_ours = outcome(o_ours, optimise, count) if t_ours is not None else "timeout"
        r_theirs = outcome(o_theirs, optimise, count) if t_theirs is not None else "timeout"
        if "timeout" not in (r_ours, r_theirs) and r_ours != r_theirs:
            print(f"{name}: outcomes disagree: logical {r_ours}, clingo {r_theirs}")
            status = 1
        field = lambda t: f"{t:9.3f}s" if t is not None else f"{'timeout':>10}"
        ratio = f"{t_ours / t_theirs:6.2f}x" if t_ours is not None and t_theirs is not None else f"{'':>7}"
        shown = r_ours if r_ours != "timeout" else r_theirs
        print(f"{name:<22} {shown:<26} {field(t_ours)} {field(t_theirs)} {ratio}")
    return status


if __name__ == "__main__":
    sys.exit(main())

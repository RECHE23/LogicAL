"""Comparative fuzzing of logical.sets through its Python API against Python's own sets, itertools, math and brute
force.

Each case draws a relation on up to 9 elements (random, an equivalence, a partial order, or a heterogeneous one) and
checks its properties, closures, composition, image and preimage against Python sets; an equivalence's classes; a
partial order's Hasse diagram, extremal elements, bounds, suprema, chains and antichains, linear extension, height
and Dilworth width against brute force; then counts (binomial, Stirling, Bell, factorial, past 64 bits too) against
math and the explicit formulas, and enumerations against itertools and against their counts. Malformed arguments must
raise TypeError, ValueError or IndexError. A disagreement prints the seed, the case and the relation, and the campaign
exits non-zero.

    python3 fuzz/py_sets.py --seed 1 --iterations 3000
"""
import argparse
import itertools
import math
import random
import sys

from logical import sets

COUNTS = {"relations": 0, "equivalences": 0, "orders": 0, "heterogeneous": 0, "counts": 0, "enumerations": 0,
          "refusals": 0}


def closure(pairs):
    out = set(pairs)
    while True:
        extra = {(a, d) for a, b in out for c, d in out if b == c} - out
        if not extra:
            return out
        out |= extra


def draw(rng):
    n = rng.randint(0, 9)
    kind = rng.choice(["random", "equivalence", "order", "order", "heterogeneous"])
    if kind == "random":
        density = rng.random()
        return kind, n, n, {(a, b) for a in range(n) for b in range(n) if rng.random() < density}
    if kind == "equivalence":
        labels = [rng.randrange(max(1, n)) for _ in range(n)]
        return kind, n, n, {(a, b) for a in range(n) for b in range(n) if labels[a] == labels[b]}
    if kind == "order":
        perm = list(range(n))
        rng.shuffle(perm)
        density = rng.random()
        dag = {(perm[i], perm[j]) for i in range(n) for j in range(i + 1, n) if rng.random() < density}
        return kind, n, n, closure(dag) | {(a, a) for a in range(n)}
    m = rng.randint(0, 9)
    density = rng.random()
    return kind, n, m, {(a, b) for a in range(n) for b in range(m) if rng.random() < density}


def run_case(rng, seed, case):
    kind, n, m, pairs = draw(rng)

    def fail(message):
        print(f"fuzz/py_sets.py: DISAGREEMENT seed {seed} case {case} ({kind}, n {n}, m {m}): {message}\n"
              f"  pairs: {sorted(pairs)}")
        sys.exit(1)

    def same(name, got, expected):
        if got != expected:
            fail(f"{name}: {got!r} != {expected!r}")

    r = sets.Relation(n, pairs, m)
    COUNTS["relations"] += 1
    same("pairs", r.pairs(), sorted(pairs))
    subset = {a for a in range(n) if rng.random() < 0.5}
    same("image", r.image(subset), {b for a, b in pairs if a in subset})
    tsubset = {b for b in range(m) if rng.random() < 0.5}
    same("preimage", r.preimage(tsubset), {a for a, b in pairs if b in tsubset})
    same("inverse", set(r.inverse()), {(b, a) for a, b in pairs})
    images = [{b for a2, b in pairs if a2 == a} for a in range(n)]
    preimages = [{a for a, b2 in pairs if b2 == b} for b in range(m)]
    same("function", r.is_function(), all(len(i) == 1 for i in images))
    same("injective", r.is_injective(), all(len(p) <= 1 for p in preimages))
    same("surjective", r.is_surjective(), all(len(p) >= 1 for p in preimages))
    other = {(b, c) for b in range(m) for c in range(n) if rng.random() < 0.3}
    same("compose", set(r.compose(sets.Relation(m, other, n))), {(a, c) for a, b in pairs for b2, c in other if b == b2})
    if kind == "heterogeneous":
        COUNTS["heterogeneous"] += 1
        if n != m:
            try:
                r.is_transitive()
            except ValueError:
                COUNTS["refusals"] += 1
            else:
                fail("a heterogeneous relation answered is_transitive")
        return

    u = range(n)
    le = lambda a, b: (a, b) in pairs  # noqa: E731
    reflexive = all(le(a, a) for a in u)
    symmetric = all(le(b, a) for a, b in pairs)
    antisymmetric = all(a == b or not le(b, a) for a, b in pairs)
    transitive = closure(pairs) == pairs
    same("reflexive", r.is_reflexive(), reflexive)
    same("symmetric", r.is_symmetric(), symmetric)
    same("antisymmetric", r.is_antisymmetric(), antisymmetric)
    same("transitive", r.is_transitive(), transitive)
    same("connex", r.is_connex(), all(le(a, b) or le(b, a) for a in u for b in u))
    same("transitive closure", set(r.transitive_closure()), closure(pairs))
    same("symmetric closure", set(r.symmetric_closure()), pairs | {(b, a) for a, b in pairs})
    same("rt closure", set(r.reflexive_transitive_closure()), closure(pairs) | {(a, a) for a in u})
    if reflexive and symmetric and transitive:
        COUNTS["equivalences"] += 1
        classes = []
        for a in u:
            block = {b for b in u if le(a, b)}
            if block not in classes:
                classes.append(block)
        same("classes", sets.equivalence_classes(r), classes)
        same("from partition", sets.Relation.from_partition(n, classes), r)
    if reflexive and antisymmetric and transitive:
        COUNTS["orders"] += 1
        same("hasse", set(sets.hasse_diagram(r)), {(a, b) for a, b in pairs if a != b and not any(
            c not in (a, b) and le(a, c) and le(c, b) for c in u)})
        same("minimal", sets.minimal_elements(r, subset), {a for a in subset if not any(b != a and le(b, a) for b in subset)})
        same("maximal", sets.maximal_elements(r, subset), {a for a in subset if not any(b != a and le(a, b) for b in subset)})
        upper = {x for x in u if all(le(a, x) for a in subset)}
        lower = {x for x in u if all(le(x, a) for a in subset)}
        same("upper", sets.upper_bounds(r, subset), upper)
        same("lower", sets.lower_bounds(r, subset), lower)
        sup = [x for x in upper if all(le(x, y) for y in upper)]
        inf = [x for x in lower if all(le(y, x) for y in lower)]
        same("supremum", sets.supremum(r, subset), sup[0] if sup else None)
        same("infimum", sets.infimum(r, subset), inf[0] if inf else None)
        least = [x for x in subset if all(le(x, y) for y in subset)]
        same("least", sets.least_element(r, subset), least[0] if least else None)
        same("chain", sets.is_chain(r, subset), all(le(a, b) or le(b, a) for a in subset for b in subset))
        same("antichain", sets.is_antichain(r, subset), all(a == b or not le(a, b) for a in subset for b in subset))
        order = sets.linear_extension(r)
        position = {v: i for i, v in enumerate(order)}
        if sorted(order) != list(u) or any(position[a] > position[b] for a, b in pairs):
            fail(f"{order} is not a linear extension")
        chains = [c for k in range(n + 1) for c in itertools.combinations(u, k)
                  if all(le(a, b) or le(b, a) for a in c for b in c)]
        antichains = [c for k in range(n + 1) for c in itertools.combinations(u, k)
                      if all(a == b or not le(a, b) for a in c for b in c)]
        longest = sets.longest_chain(r)
        same("height", len(longest), max(len(c) for c in chains))
        if any(not le(longest[i], longest[i + 1]) for i in range(len(longest) - 1)):
            fail(f"{longest} is not an ascending chain")
        width = max(len(c) for c in antichains)
        antichain = sets.maximum_antichain(r)
        same("width", len(antichain), width)
        partition = sets.minimum_chain_partition(r)
        same("dilworth", len(partition), width)
        if sorted(v for c in partition for v in c) != list(u):
            fail("the chains do not partition the universe")
        lattice = all(sets.supremum(r, [a, b]) is not None and sets.infimum(r, [a, b]) is not None for a in u for b in u)
        same("lattice", sets.is_lattice(r), lattice)

    # Counts and enumerations.
    COUNTS["counts"] += 1
    big = rng.randint(0, 120)
    k = rng.randint(0, big + 2)
    same("binomial", sets.binomial(big, k), math.comb(big, k))
    same("factorial", sets.factorial(big), math.factorial(big))
    if big <= 60:
        stirling = sum((-1) ** i * math.comb(k, i) * (k - i) ** big for i in range(k + 1)) // math.factorial(k) if k <= big else 0
        same("stirling2", sets.stirling2(big, k), stirling)
        same("bell", sets.bell(big), sum(sets.stirling2(big, j) for j in range(big + 1)))
    COUNTS["enumerations"] += 1
    e = rng.randint(0, 7)
    items = [f"x{i}" for i in range(e)]
    r_ = rng.randint(0, e + 1)
    same("combinations", list(sets.combinations(items, r_)), list(itertools.combinations(items, r_)))
    same("permutations", list(sets.permutations(e)), list(itertools.permutations(range(e))))
    same("product", list(sets.product(e, items[:3])), list(itertools.product(range(e), items[:3])))
    subsets = list(sets.power_set(items, rng.choice(["binary", "gray"])))
    same("power set", sorted(subsets), sorted(c for j in range(e + 1) for c in itertools.combinations(items, j)))
    partitions = list(sets.set_partitions(e))
    same("partitions", len(partitions), sets.bell(e))
    same("distinct partitions", len({tuple(map(tuple, p)) for p in partitions}), len(partitions))

    # Refusals.
    for call, error in ((lambda: sets.Relation(n, [(n, 0)]), IndexError), (lambda: sets.Relation(-1), ValueError),
                        (lambda: sets.binomial(-1, 0), ValueError), (lambda: sets.combinations(3, "2"), TypeError),
                        (lambda: r.image([n]), IndexError), (lambda: sets.Relation(n, [("a", 0)]), TypeError)):
        try:
            call()
        except error:
            COUNTS["refusals"] += 1
        else:
            fail(f"no {error.__name__} raised")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=3000)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    for case in range(args.iterations):
        run_case(rng, args.seed, case)
    print(f"fuzz/py_sets.py: {args.iterations} cases agree (seed {args.seed}): "
          + ", ".join(f"{k} {v}" for k, v in COUNTS.items()))


if __name__ == "__main__":
    main()

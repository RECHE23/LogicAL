"""Comparative fuzzing of LogicAL's sets layer against Python's sets, itertools and brute force, with networkx for
transitive closures and reductions.

Each case is one line of fuzz/sets_driver.cpp's format (see the comment at the top of that file): set algebra over
universes up to 200 elements, the properties, views, compositions and closures of random and structured relations on
up to 12 elements (empty, full, identities, chains, partial orders, equivalences, near misses of both, functions,
heterogeneous ones), equivalence classes and partitions, the order algorithms (Hasse diagrams, extremal elements,
bounds, lattices, linear extensions), the enumerators' exact sequences for small universes, the counting functions'
exact values or overflows, and functions with their cycles and inverses. Answers that have certificates are checked
against them rather than compared: a longest chain is a chain as long as the brute-force height, a maximum antichain
is an antichain as large as the brute-force width, a chain partition has that many chains, disjoint and covering.

The campaign is a pure function of --seed. A disagreement prints the seed, the case number, and the case shrunk to a
minimal one (pairs, elements and universe removed while the disagreement persists), then exits with status 1:

    python3 fuzz/sets.py --driver build/sets_driver --seed S --iterations N
"""
import argparse
import heapq
import itertools
import math
import random
import subprocess
import sys
from oracles import missing

try:
    import networkx as nx
except ImportError:  # the oracle is absent: skip, never report a false green
    missing("fuzz/sets.py: networkx is not importable; skipping the sets campaign")

U64 = 1 << 64
SEP = " | "


# ---------------------------------------------------------------------------------------------------------------------
# Formatting, as the driver writes
# ---------------------------------------------------------------------------------------------------------------------

def fmt_set(xs):
    return " ".join(str(x) for x in sorted(xs))


def fmt_rel(pairs):
    return " ".join(f"{a},{b}" for a, b in sorted(pairs))


def fmt_opt(x):
    return "-" if x is None else str(x)


def bits(*flags):
    return " ".join("1" if f else "0" for f in flags)


def join(*fields):
    return SEP.join(fields)


def enc_set(xs):
    xs = list(xs)
    return " ".join([str(len(xs))] + [str(x) for x in xs])


def enc_rel(a, b, pairs):
    pairs = list(pairs)
    return " ".join([str(a), str(b), str(len(pairs))] + [f"{x} {y}" for x, y in pairs])


# ---------------------------------------------------------------------------------------------------------------------
# The oracle: brute force over Python sets
# ---------------------------------------------------------------------------------------------------------------------

class Error(Exception):
    """The library is expected to throw."""


def check_pairs(a, b, pairs):
    if any(x >= a or y >= b for x, y in pairs):
        raise Error


def check_set(u, xs):
    if any(x >= u for x in xs):
        raise Error


def props(n, r):
    refl = all((a, a) in r for a in range(n))
    irrefl = all((a, a) not in r for a in range(n))
    sym = all((b, a) in r for a, b in r)
    antisym = all(a == b or (b, a) not in r for a, b in r)
    asym = all((b, a) not in r for a, b in r)
    trans = all((a, d) in r for a, b in r for c, d in r if b == c)
    connex = all((a, b) in r or (b, a) in r for a in range(n) for b in range(n))
    partial = refl and antisym and trans
    return refl, irrefl, sym, antisym, asym, trans, connex, refl and sym and trans, refl and trans, partial, \
        partial and connex


def fun_props(a, b, r):
    out = [sum(1 for x, _ in r if x == s) for s in range(a)]
    inn = [sum(1 for _, y in r if y == t) for t in range(b)]
    functional = all(c <= 1 for c in out)
    left_total = all(c >= 1 for c in out)
    injective = all(c <= 1 for c in inn)
    surjective = all(c >= 1 for c in inn)
    function = functional and left_total
    return functional, left_total, function, injective, surjective, function and injective and surjective


def closure(n, r):
    """R+ through networkx, cross-checked against a naive fixpoint."""
    g = nx.DiGraph()
    g.add_nodes_from(range(n))
    g.add_edges_from(r)
    via_nx = set(nx.transitive_closure(g, reflexive=False).edges())
    naive = set(r)
    while True:
        extra = {(a, d) for a, b in naive for c, d in naive if b == c} - naive
        if not extra:
            break
        naive |= extra
    assert via_nx == naive, "networkx and the naive closure disagree"
    return naive


def is_partial_order(n, r):
    return props(n, r)[9]


def hasse(n, r):
    strict = {(a, b) for a, b in r if a != b}
    covers = {(a, b) for a, b in strict if not any((a, c) in strict and (c, b) in strict for c in range(n))}
    g = nx.DiGraph()
    g.add_nodes_from(range(n))
    g.add_edges_from(strict)
    assert set(nx.transitive_reduction(g).edges()) == covers, "networkx and the brute-force Hasse diagram disagree"
    return covers


def least_of(r, s):
    for x in sorted(s):
        if all((x, y) in r for y in s):
            return x
    return None


def greatest_of(r, s):
    return least_of({(b, a) for a, b in r}, s)


def minimal_of(r, s):
    return {x for x in s if not any(y != x and (y, x) in r for y in s)}


def maximal_of(r, s):
    return {x for x in s if not any(y != x and (x, y) in r for y in s)}


def upper_of(n, r, s):
    return {u for u in range(n) if all((x, u) in r for x in s)}


def lower_of(n, r, s):
    return {u for u in range(n) if all((u, x) in r for x in s)}


def is_lattice(n, r):
    for a in range(n):
        for b in range(a + 1, n):
            if least_of(r, upper_of(n, r, {a, b})) is None or greatest_of(r, lower_of(n, r, {a, b})) is None:
                return False
    return True


def linext(n, r):
    pending = [0] * n
    succ = [[] for _ in range(n)]
    for a, b in r:
        if a != b:
            pending[b] += 1
            succ[a].append(b)
    heap = [x for x in range(n) if pending[x] == 0]
    heapq.heapify(heap)
    out = []
    while heap:
        x = heapq.heappop(heap)
        out.append(x)
        for y in succ[x]:
            pending[y] -= 1
            if pending[y] == 0:
                heapq.heappush(heap, y)
    if len(out) != n:
        raise Error
    return out


def comparable(r, x, y):
    return (x, y) in r or (y, x) in r


def width(n, r):
    comp = [sum(1 << y for y in range(n) if y != x and comparable(r, x, y)) for x in range(n)]
    best = 0
    for mask in range(1 << n):
        size = bin(mask).count("1")
        if size > best and all(comp[x] & mask == 0 for x in range(n) if mask >> x & 1):
            best = size
    return best


def height(n, r):
    length = {}
    for x in linext(n, r):
        length[x] = 1 + max((length[y] for y in range(n) if y != x and (y, x) in r), default=0)
    return max(length.values(), default=0)


def counts(kind, args):
    if kind == "binomial":
        v = math.comb(args[0], args[1])
    elif kind == "factorial":
        v = math.factorial(args[0])
    elif kind == "bell":
        v = sum(stirling2(args[0], k) for k in range(args[0] + 1))
    else:
        v = stirling2(args[0], args[1])
    return "overflow" if v >= U64 else str(v)


def stirling2(n, k):
    if k > n:
        return 0
    if k == n:
        return 1
    if k == 0:
        return 0
    if k == n - 1:
        return math.comb(n, 2)
    if k == n - 2:
        return math.comb(n, 3) + 3 * math.comb(n, 4)
    return sum((-1) ** (k - j) * math.comb(k, j) * j ** n for j in range(k + 1)) // math.factorial(k)


def rgs(n):
    """The restricted growth strings of length n, in lexicographic order."""
    if n == 0:
        yield ()
        return

    def grow(prefix, top):
        if len(prefix) == n:
            yield tuple(prefix)
            return
        for v in range(top + 2):
            yield from grow(prefix + [v], max(top, v))

    yield from grow([0], 0)


def item(xs):
    return ",".join(str(x) for x in xs) if xs else "-"


def items(seq):
    seq = list(seq)
    return " ".join([str(len(seq))] + [item(x) for x in seq])


# ---------------------------------------------------------------------------------------------------------------------
# Cases: a line for the driver, the oracle's verdict on an answer, and smaller variants for shrinking
# ---------------------------------------------------------------------------------------------------------------------

class Case:
    def line(self):
        raise NotImplementedError

    def expected(self):
        """The exact answer, or a checker taking the answer and returning an error message or None."""
        raise NotImplementedError

    def shrink(self):
        return []

    def verdict(self, answer):
        try:
            exp = self.expected()
        except Error:
            exp = "error"
        if callable(exp):
            return exp(answer)
        return None if answer == exp else f"expected {exp!r}"


class RelCase(Case):
    """A command on a relation, possibly with sets over its source and target."""

    def __init__(self, cmd, a, b, pairs, sets=()):
        self.cmd, self.a, self.b, self.pairs, self.sets = cmd, a, b, list(pairs), [list(s) for s in sets]

    def line(self):
        return " ".join([self.cmd, enc_rel(self.a, self.b, self.pairs)] + [enc_set(s) for s in self.sets])

    def shrink(self):
        out = []
        for i in range(len(self.pairs)):
            out.append(RelCase(self.cmd, self.a, self.b, self.pairs[:i] + self.pairs[i + 1:], self.sets))
        for j, s in enumerate(self.sets):
            for i in range(len(s)):
                sets = [list(t) for t in self.sets]
                del sets[j][i]
                out.append(RelCase(self.cmd, self.a, self.b, self.pairs, sets))
        # Drop the last element of A (and of B when homogeneous) with everything that mentions it.
        if self.a > 0:
            homo = self.a == self.b
            a, b = self.a - 1, self.b - 1 if homo else self.b
            pairs = [(x, y) for x, y in self.pairs if x < a and y < b]
            sizes = [a, b] if self.cmd == "views" else [a]
            sets = [[x for x in s if x < sizes[j]] for j, s in enumerate(self.sets)]
            out.append(RelCase(self.cmd, a, b, pairs, sets))
        return out

    def expected(self):
        a, b, cmd = self.a, self.b, self.cmd
        check_pairs(a, b, self.pairs)
        r = set(self.pairs)
        n = a
        if cmd == "props":
            endo = bits(*props(n, r)) if a == b else "-"
            return join(endo, bits(*fun_props(a, b, r)))
        if cmd == "views":
            s, t = self.sets
            check_set(a, s)
            check_set(b, t)
            return join(fmt_set({x for x, _ in r}), fmt_set({y for _, y in r}), fmt_rel({(y, x) for x, y in r}),
                        fmt_set({y for x, y in r if x in s}), fmt_set({x for x, y in r if y in t}))
        if a != b:
            raise Error
        if cmd == "closures":
            plus = closure(n, r)
            ident = {(x, x) for x in range(n)}
            return join(fmt_rel(r | ident), fmt_rel(r | {(y, x) for x, y in r}), fmt_rel(plus), fmt_rel(plus | ident))
        if cmd == "closure_count":
            return str(len(closure(n, r)))
        if cmd == "classes":
            if not props(n, r)[7]:
                raise Error
            classes, labels = [], [None] * n
            for x in range(n):
                if labels[x] is None:
                    block = sorted(y for y in range(n) if (x, y) in r)
                    for y in block:
                        labels[y] = len(classes)
                    classes.append(block)
            return join(*[fmt_set(c) for c in classes], "labels " + " ".join(map(str, labels)))
        if cmd == "linext":
            return " ".join(map(str, linext(n, r)))
        if not is_partial_order(n, r):
            raise Error
        if cmd == "bounds":
            (s,) = self.sets
            check_set(n, s)
            s = set(s)
            up, low = upper_of(n, r, s), lower_of(n, r, s)
            chain = all(comparable(r, x, y) for x in s for y in s)
            antichain = all(x == y or not comparable(r, x, y) for x in s for y in s)
            return join(fmt_set(up), fmt_set(low), fmt_opt(least_of(r, up)), fmt_opt(greatest_of(r, low)),
                        fmt_set(minimal_of(r, s)), fmt_set(maximal_of(r, s)), fmt_opt(least_of(r, s)),
                        fmt_opt(greatest_of(r, s)), bits(chain, antichain))
        # order: exact fields, then the three certificates
        everything = set(range(n))
        exact = [fmt_rel(hasse(n, r)), fmt_set(minimal_of(r, everything)), fmt_set(maximal_of(r, everything)),
                 fmt_opt(least_of(r, everything)), fmt_opt(greatest_of(r, everything)),
                 "1" if is_lattice(n, r) else "0", " ".join(map(str, linext(n, r)))]
        w, h = width(n, r), height(n, r)

        def check(answer):
            fields = answer.split(SEP)
            if len(fields) != 10:
                return f"expected 10 fields, then {exact!r}"
            for k, (got, want) in enumerate(zip(fields, exact)):
                if got != want:
                    return f"field {k}: expected {want!r}"
            longest = [int(x) for x in fields[7].split()]
            if len(longest) != h or any((x, y) not in r or x == y for x, y in zip(longest, longest[1:])):
                return f"the longest chain {longest} is not an ascending chain of height {h}"
            anti = [int(x) for x in fields[8].split()]
            if len(anti) != w or any(comparable(r, x, y) for x, y in itertools.combinations(anti, 2)):
                return f"the antichain {anti} is not an antichain of width {w}"
            chains = [[int(x) for x in c.split(",")] for c in fields[9].split()]
            members = [x for c in chains for x in c]
            if len(chains) != w or sorted(members) != list(range(n)):
                return f"the chains {chains} are not {w} chains partitioning the universe"
            if any((x, y) not in r or x == y for c in chains for x, y in zip(c, c[1:])):
                return f"the chains {chains} are not ascending chains"
            return None

        return check


class SetsCase(Case):
    def __init__(self, u, a, b):
        self.u, self.a, self.b = u, list(a), list(b)

    def line(self):
        return f"sets {self.u} {enc_set(self.a)} {enc_set(self.b)}"

    def shrink(self):
        out = [SetsCase(self.u, self.a[:i] + self.a[i + 1:], self.b) for i in range(len(self.a))]
        out += [SetsCase(self.u, self.a, self.b[:i] + self.b[i + 1:]) for i in range(len(self.b))]
        if self.u > 0:
            u = self.u - 1
            out.append(SetsCase(u, [x for x in self.a if x < u], [x for x in self.b if x < u]))
        return out

    def expected(self):
        check_set(self.u, self.a)
        check_set(self.u, self.b)
        a, b = set(self.a), set(self.b)
        la, lb = sorted(a), sorted(b)
        cmp = -1 if la < lb else (1 if la > lb else 0)
        return join(fmt_set(a | b), fmt_set(a & b), fmt_set(a - b), fmt_set(a ^ b), fmt_set(set(range(self.u)) - a),
                    bits(a <= b, a < b, not (a & b)), str(cmp), str(len(a)))


class ComposeCase(Case):
    def __init__(self, r, s):
        self.r, self.s = r, s  # each (a, b, pairs)

    def line(self):
        return f"compose {enc_rel(*self.r)} {enc_rel(*self.s)}"

    def shrink(self):
        out = []
        for i in range(len(self.r[2])):
            out.append(ComposeCase((self.r[0], self.r[1], self.r[2][:i] + self.r[2][i + 1:]), self.s))
        for i in range(len(self.s[2])):
            out.append(ComposeCase(self.r, (self.s[0], self.s[1], self.s[2][:i] + self.s[2][i + 1:])))
        return out

    def expected(self):
        (a, b, rp), (c, d, sp) = self.r, self.s
        check_pairs(a, b, rp)
        check_pairs(c, d, sp)
        if b != c:
            raise Error
        return fmt_rel({(x, z) for x, y in rp for y2, z in sp if y == y2})


class PartitionCase(Case):
    def __init__(self, n, blocks):
        self.n, self.blocks = n, [list(b) for b in blocks]

    def line(self):
        return " ".join([f"partition {self.n} {len(self.blocks)}"] + [enc_set(b) for b in self.blocks])

    def shrink(self):
        out = [PartitionCase(self.n, self.blocks[:i] + self.blocks[i + 1:]) for i in range(len(self.blocks))]
        for j, blk in enumerate(self.blocks):
            for i in range(len(blk)):
                blocks = [list(t) for t in self.blocks]
                del blocks[j][i]
                out.append(PartitionCase(self.n, blocks))
        return out

    def expected(self):
        seen = set()
        for blk in self.blocks:
            check_set(self.n, blk)
            s = set(blk)
            if not s or s & seen:
                raise Error
            seen |= s
        if seen != set(range(self.n)):
            raise Error
        return fmt_rel({(x, y) for blk in self.blocks for x in blk for y in blk})


class LabelsCase(Case):
    def __init__(self, labels):
        self.labels = list(labels)

    def line(self):
        return " ".join(["labels", str(len(self.labels))] + [str(x) for x in self.labels])

    def shrink(self):
        return [LabelsCase(self.labels[:i] + self.labels[i + 1:]) for i in range(len(self.labels))]

    def expected(self):
        n = len(self.labels)
        return fmt_rel({(x, y) for x in range(n) for y in range(n) if self.labels[x] == self.labels[y]})


class EnumCase(Case):
    def __init__(self, kind, args):
        self.kind, self.args = kind, list(args)

    def line(self):
        return " ".join(["enum", self.kind] + [str(x) for x in self.args])

    def shrink(self):
        out = []
        for i, v in enumerate(self.args):
            if v > 0 and not (self.kind == "power" and i == 1):
                args = list(self.args)
                args[i] -= 1
                out.append(EnumCase(self.kind, args))
        if self.kind == "prod":
            out += [EnumCase("prod", self.args[:i] + self.args[i + 1:]) for i in range(len(self.args))]
        return out

    def expected(self):
        k, a = self.kind, self.args
        if k == "power":
            n, gray = a
            masks = [m ^ (m >> 1) if gray == 1 else m for m in range(1 << n)]
            return items([i for i in range(n) if m >> i & 1] for m in masks)
        if k == "comb":
            return items(itertools.combinations(range(a[0]), a[1]))
        if k == "perm":
            return items(itertools.permutations(range(a[0])))
        if k == "part":
            return items(rgs(a[0]))
        return items(itertools.product(*[range(e) for e in a]))


class CountCase(Case):
    def __init__(self, kind, args):
        self.kind, self.args = kind, list(args)

    def line(self):
        return " ".join(["count", self.kind] + [str(x) for x in self.args])

    def shrink(self):
        out = []
        for i, v in enumerate(self.args):
            for smaller in {v // 2, v - 1}:
                if 0 <= smaller < v:
                    args = list(self.args)
                    args[i] = smaller
                    out.append(CountCase(self.kind, args))
        return out

    def expected(self):
        return counts(self.kind, self.args)


class FunctionCase(Case):
    def __init__(self, m, values):
        self.m, self.values = m, list(values)

    def line(self):
        return " ".join(["function", str(self.m), str(len(self.values))] + [str(v) for v in self.values])

    def shrink(self):
        out = [FunctionCase(self.m, self.values[:i] + self.values[i + 1:]) for i in range(len(self.values))]
        if self.m > 0:
            out.append(FunctionCase(self.m - 1, [v for v in self.values if v < self.m - 1]))
        return out

    def expected(self):
        m, f = self.m, self.values
        n = len(f)
        check_set(m, f)
        fixed = fmt_set(x for x in range(n) if f[x] == x) if n == m else "error"
        inj = len(set(f)) == n
        surj = set(f) == set(range(m))
        perm = n == m and inj
        if perm:
            seen, cyc = set(), []
            for s in range(n):
                if s not in seen:
                    c, x = [], s
                    while x not in seen:
                        seen.add(x)
                        c.append(x)
                        x = f[x]
                    cyc.append(",".join(map(str, c)))
            cycles = " ".join(cyc)
        else:
            cycles = "error"
        if inj and surj:
            inv = [0] * m
            for x, y in enumerate(f):
                inv[y] = x
            inverse = " ".join(map(str, inv))
        else:
            inverse = "error"
        return join(fixed, bits(inj, surj, inj and surj, perm), cycles, inverse)


class FComposeCase(Case):
    def __init__(self, f, g):
        self.f, self.g = f, g  # each (codomain, values)

    def line(self):
        (m, fv), (p, gv) = self.f, self.g
        return " ".join(["fcompose", str(m), str(len(fv))] + [str(v) for v in fv] + [str(p), str(len(gv))]
                        + [str(v) for v in gv])

    def shrink(self):
        (m, fv), (p, gv) = self.f, self.g
        return [FComposeCase((m, fv[:i] + fv[i + 1:]), self.g) for i in range(len(fv))]

    def expected(self):
        (m, fv), (p, gv) = self.f, self.g
        check_set(m, fv)
        check_set(p, gv)
        if m != len(gv):
            raise Error
        return " ".join(str(gv[v]) for v in fv)


# ---------------------------------------------------------------------------------------------------------------------
# Generators: random, then structured and adversarial
# ---------------------------------------------------------------------------------------------------------------------

def random_pairs(rng, a, b, density):
    return [(x, y) for x in range(a) for y in range(b) if rng.random() < density]


def random_partial_order(rng, n):
    perm = list(range(n))
    rng.shuffle(perm)
    p = rng.choice([0.05, 0.15, 0.3, 0.6])
    base = {(perm[i], perm[j]) for i in range(n) for j in range(i + 1, n) if rng.random() < p}
    order = closure(n, base) | {(x, x) for x in range(n)}
    return sorted(order)


def random_labels(rng, n):
    k = rng.randint(1, max(1, n))
    return [rng.randrange(k) for _ in range(n)]


def random_equivalence(rng, n):
    labels = random_labels(rng, n)
    return sorted((x, y) for x in range(n) for y in range(n) if labels[x] == labels[y])


def structured_relation(rng, n):
    kind = rng.randrange(10)
    if kind == 0:
        return []
    if kind == 1:
        return [(x, y) for x in range(n) for y in range(n)]
    if kind == 2:
        return [(x, x) for x in range(n)]
    if kind == 3:
        return [(x, x + 1) for x in range(n - 1)]
    if kind == 4:
        return random_partial_order(rng, n)
    if kind == 5:
        return random_equivalence(rng, n)
    if kind == 6:  # a near miss: a partial order or an equivalence with one pair flipped
        pairs = set(random_partial_order(rng, n) if rng.random() < 0.5 else random_equivalence(rng, n))
        if n > 0:
            pair = (rng.randrange(n), rng.randrange(n))
            pairs ^= {pair}
        return sorted(pairs)
    if kind == 7:  # a permutation's graph
        perm = list(range(n))
        rng.shuffle(perm)
        return [(x, perm[x]) for x in range(n)]
    if kind == 8:  # divisibility on 1..n
        return [(a - 1, b - 1) for a in range(1, n + 1) for b in range(a, n + 1, a)]
    return random_pairs(rng, n, n, rng.choice([0.05, 0.2, 0.5, 0.9]))


def gen_relation(rng):
    n = rng.randint(0, 12)
    pairs = structured_relation(rng, n) if rng.random() < 0.7 else random_pairs(rng, n, n, rng.random())
    return n, pairs


def random_subset(rng, n):
    p = rng.random()
    return [x for x in range(n) if rng.random() < p]


def gen_case(rng):
    pick = rng.randrange(100)
    if pick < 8:
        u = rng.choice([0, 1, 5, 63, 64, 65, 127, 128, 129, rng.randint(0, 200)])
        a, b = random_subset(rng, u), random_subset(rng, u)
        if rng.random() < 0.2:
            b = a[:] if rng.random() < 0.5 else [x for x in a if rng.random() < 0.7]
        rng.shuffle(a)
        if rng.random() < 0.03:
            a.append(u)  # out of the universe
        return SetsCase(u, a, b)
    if pick < 18:
        if rng.random() < 0.3:
            a, b = rng.randint(0, 8), rng.randint(0, 8)
            if rng.random() < 0.5:  # a function, often
                pairs = [(x, rng.randrange(b)) for x in range(a)] if b > 0 else []
            else:
                pairs = random_pairs(rng, a, b, rng.random())
            return RelCase("props", a, b, pairs)
        n, pairs = gen_relation(rng)
        return RelCase("props", n, n, pairs)
    if pick < 24:
        a, b = rng.randint(0, 9), rng.randint(0, 9)
        pairs = random_pairs(rng, a, b, rng.random())
        if rng.random() < 0.03 and a > 0:
            pairs.append((0, b))  # out of the target
        return RelCase("views", a, b, pairs, [random_subset(rng, a), random_subset(rng, b)])
    if pick < 30:
        a, b, c = rng.randint(0, 8), rng.randint(0, 8), rng.randint(0, 8)
        b2 = b if rng.random() < 0.9 else rng.randint(0, 8)
        return ComposeCase((a, b, random_pairs(rng, a, b, rng.random())),
                           (b2, c, random_pairs(rng, b2, c, rng.random())))
    if pick < 40:
        if rng.random() < 0.05:
            a, b = rng.randint(0, 5), rng.randint(0, 5)
            return RelCase("closures", a, b, random_pairs(rng, a, b, 0.3))
        n, pairs = gen_relation(rng)
        return RelCase("closures", n, n, pairs)
    if pick < 47:
        n = rng.randint(0, 12)
        pairs = random_equivalence(rng, n) if rng.random() < 0.7 else structured_relation(rng, n)
        return RelCase("classes", n, n, pairs)
    if pick < 51:
        n = rng.randint(0, 10)
        labels = random_labels(rng, n)
        blocks = [[x for x in range(n) if labels[x] == k] for k in sorted(set(labels))]
        rng.shuffle(blocks)
        for blk in blocks:
            rng.shuffle(blk)
        twist = rng.randrange(8)
        if twist == 0:
            blocks.append([])
        elif twist == 1 and blocks:
            blocks.pop()
        elif twist == 2 and n > 0:
            blocks.append([rng.randrange(n)])
        elif twist == 3:
            blocks.append([n])
        return PartitionCase(n, blocks)
    if pick < 54:
        n = rng.randint(0, 12)
        return LabelsCase([rng.randrange(rng.choice([1, 3, 1000])) for _ in range(n)])
    if pick < 66:
        n = rng.randint(0, 12)
        pairs = random_partial_order(rng, n) if rng.random() < 0.85 else structured_relation(rng, n)
        return RelCase("order", n, n, pairs)
    if pick < 74:
        n = rng.randint(0, 12)
        pairs = random_partial_order(rng, n) if rng.random() < 0.85 else structured_relation(rng, n)
        s = random_subset(rng, n) if rng.random() < 0.8 else rng.sample(range(n), min(n, 2))
        return RelCase("bounds", n, n, pairs, [s])
    if pick < 78:
        n = rng.randint(0, 12)
        if rng.random() < 0.6:  # a DAG, with loops now and then
            perm = list(range(n))
            rng.shuffle(perm)
            pairs = [(perm[i], perm[j]) for i in range(n) for j in range(i + 1, n) if rng.random() < 0.3]
            pairs += [(x, x) for x in range(n) if rng.random() < 0.1]
        else:
            pairs = structured_relation(rng, n)
        if rng.random() < 0.03:
            return RelCase("linext", n, n + 1, pairs)
        return RelCase("linext", n, n, pairs)
    if pick < 86:
        kind = rng.choice(["power", "power", "comb", "perm", "part", "prod"])
        if kind == "power":
            return EnumCase("power", [rng.randint(0, 10), rng.randint(0, 1)])
        if kind == "comb":
            n = rng.randint(0, 10)
            return EnumCase("comb", [n, rng.randint(0, n + 2)])
        if kind == "perm":
            return EnumCase("perm", [rng.randint(0, 7)])
        if kind == "part":
            return EnumCase("part", [rng.randint(0, 8)])
        return EnumCase("prod", [rng.choice([0, 1, 1, 2, 3, 4]) for _ in range(rng.randint(0, 4))])
    if pick < 92:
        kind = rng.choice(["binomial", "stirling2", "bell", "factorial"])
        if kind == "binomial":
            if rng.random() < 0.2:
                n = rng.randint(0, 1 << 40)
                return CountCase(kind, [n, rng.randint(0, 4)])
            n = rng.randint(0, 80)
            return CountCase(kind, [n, rng.randint(0, n + 2)])
        if kind == "stirling2":
            if rng.random() < 0.2:
                n = rng.randint(2, 5000)
                return CountCase(kind, [n, n - rng.randint(1, 2)])
            n = rng.randint(0, 70)
            return CountCase(kind, [n, rng.randint(0, n + 1)])
        if kind == "bell":
            return CountCase(kind, [rng.randint(0, 30)])
        return CountCase(kind, [rng.randint(0, 25)])
    if pick < 97:
        n = rng.randint(0, 10)
        if rng.random() < 0.5:
            values = list(range(n))
            rng.shuffle(values)
            m = n
        else:
            m = rng.randint(0, 10)
            values = [rng.randrange(m) for _ in range(n)] if m > 0 else []
        if rng.random() < 0.03:
            values.append(m)  # outside the codomain
        return FunctionCase(m, values)
    m, n = rng.randint(1, 8), rng.randint(0, 8)
    q = m if rng.random() < 0.9 else rng.randint(0, 8)
    p = rng.randint(1, 8)
    return FComposeCase((m, [rng.randrange(m) for _ in range(n)]), (p, [rng.randrange(p) for _ in range(q)]))


# ---------------------------------------------------------------------------------------------------------------------
# Running
# ---------------------------------------------------------------------------------------------------------------------

def run_driver(driver, lines):
    text = "".join(line + "\n" for line in lines)
    done = subprocess.run([driver], input=text, capture_output=True, text=True, check=False)
    if done.returncode != 0:
        raise RuntimeError(f"the driver exited with {done.returncode}: {done.stderr.strip()}")
    answers = done.stdout.split("\n")[:-1]
    if len(answers) != len(lines):
        raise RuntimeError(f"the driver answered {len(answers)} lines for {len(lines)} problems")
    return answers


def fails(driver, case):
    return case.verdict(run_driver(driver, [case.line()])[0])


def shrink(driver, case):
    progress = True
    while progress:
        progress = False
        for smaller in case.shrink():
            if fails(driver, smaller):
                case, progress = smaller, True
                break
    return case


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--iterations", type=int, default=3000)
    parser.add_argument("--driver", required=True, help="the compiled fuzz/sets_driver.cpp")
    parser.add_argument("--batch", type=int, default=500, help="problems per driver run")
    args = parser.parse_args()

    rng = random.Random(args.seed)
    checked = 0
    while checked < args.iterations:
        cases = [gen_case(rng) for _ in range(min(args.batch, args.iterations - checked))]
        answers = run_driver(args.driver, [c.line() for c in cases])
        for index, (case, answer) in enumerate(zip(cases, answers)):
            problem = case.verdict(answer)
            if problem:
                small = shrink(args.driver, case)
                small_answer = run_driver(args.driver, [small.line()])[0]
                print(f"DISAGREEMENT: seed {args.seed}, case {checked + index}")
                print(f"  original: {case.line()}")
                print(f"  shrunk:   {small.line()}")
                print(f"  driver:   {small_answer!r}")
                print(f"  oracle:   {small.verdict(small_answer)}")
                return 1
        checked += len(cases)
    print(f"fuzz/sets.py: seed {args.seed}: {checked} cases agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())

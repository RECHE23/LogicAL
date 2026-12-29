r"""Finite sets and relations: binary relations over ``{0 … n-1}`` with their properties and closures, equivalence
classes, partial orders (Hasse diagram, bounds, chains and antichains), the counting functions of combinatorics, and
its enumerators as Python iterators.

Elements are the integers ``0 … n-1``; a subset is any iterable of them going in and a Python ``set`` coming out::

    from logical import sets

    divides = sets.Relation(7, [(a, b) for a in range(1, 7) for b in range(1, 7) if b % a == 0])
    divides.is_partial_order()                 # False: 0 is unrelated, so not reflexive
    order = divides.reflexive_closure()
    sets.hasse_diagram(order).pairs()          # the covering pairs (1, 2), (1, 3), (1, 5), (2, 4), (2, 6), (3, 6)
    sets.bell(10)                              # 115975
    list(sets.combinations("abcd", 2))         # as itertools.combinations

The counts are exact at any size (past 64 bits, in Python's integers). The enumerators produce their objects in C++
a batch at a time.
"""
import math as _math
import operator as _operator

from logical import _logical
from logical._errors import TypeError as _TypeError, ValueError as _ValueError

__all__ = ["Relation", "equivalence_classes", "hasse_diagram", "minimal_elements", "maximal_elements",
           "least_element", "greatest_element", "upper_bounds", "lower_bounds", "supremum", "infimum", "is_lattice",
           "is_chain", "is_antichain", "linear_extension", "longest_chain", "minimum_chain_partition",
           "maximum_antichain", "binomial", "factorial", "stirling2", "bell", "power_set", "combinations",
           "permutations", "set_partitions", "product"]


def _subset(s):
    """A subset argument for the native functions: an iterable, or None for the whole universe."""
    if s is None:
        return None
    if isinstance(s, (str, bytes)):
        raise _TypeError("a subset must be an iterable of ints, got a string")
    return s


class Relation:
    """A binary relation R ⊆ A × B, A = ``{0 … n-1}``, B = ``{0 … m-1}`` (B = A unless `m` is given), immutable
    and hashable.

    ``Relation(n, pairs)`` holds the pairs ``(a, b)``, repetitions ignored. ``(a, b) in r`` tests a pair,
    ``len(r)`` counts them, iterating yields them in lexicographic order; ``|`` and ``&`` are the union and the
    intersection of relations of one shape. The properties (``is_reflexive()`` …) and the closures need A = B and
    raise _ValueError otherwise.
    """

    __slots__ = ("_r",)

    def __init__(self, n, pairs=(), m=None):
        self._r = _logical.Relation(n, pairs, m)

    @classmethod
    def _wrap(cls, native):
        out = cls.__new__(cls)
        out._r = native
        return out

    @classmethod
    def identity(cls, n):
        """The equality relation on ``{0 … n-1}``."""
        return cls(n, ((a, a) for a in range(_operator.index(n))))

    @classmethod
    def universal(cls, n, m=None):
        """The relation A × B relating everything."""
        target = _operator.index(n if m is None else m)
        return cls(n, ((a, b) for a in range(_operator.index(n)) for b in range(target)), m)

    @classmethod
    def from_partition(cls, n, blocks):
        """The equivalence on ``{0 … n-1}`` whose classes are `blocks` (a partition of it; ValueError otherwise)."""
        return cls._wrap(_logical.sets_equivalence_from_partition(n, [_subset(block) for block in blocks]))

    @classmethod
    def from_labels(cls, labels):
        """The equivalence relating the positions of equal labels (non-negative ints): the kernel of
        ``i ↦ labels[i]``."""
        return cls._wrap(_logical.sets_equivalence_from_labels(labels))

    # -- shape and pairs -----------------------------------------------------------------------------------------

    @property
    def n(self):
        """The size of the source universe A."""
        return self._r.source_size()

    @property
    def m(self):
        """The size of the target universe B."""
        return self._r.target_size()

    def is_homogeneous(self):
        """Whether A = B."""
        return self._r.source_size() == self._r.target_size()

    def pairs(self):
        """The pairs, in lexicographic order."""
        return self._r.pairs()

    def __len__(self):
        return self._r.size()

    def __iter__(self):
        return iter(self._r.pairs())

    def __contains__(self, pair):
        try:
            a, b = pair
        except (TypeError, ValueError):
            return False
        if isinstance(a, bool) or isinstance(b, bool) or not hasattr(a, "__index__") or not hasattr(b, "__index__"):
            return False
        return self._r.contains(a, b)

    def successors(self, a):
        """``{b : a R b}``."""
        return set(self._r.row(a))

    def predecessors(self, b):
        """``{a : a R b}``."""
        return set(self._r.column(b))

    def domain(self):
        """The elements of A related to something."""
        return set(self._r.domain())

    def range(self):
        """The elements of B something relates to."""
        return set(self._r.range())

    def image(self, s):
        """``{b : a R b for some a in s}``."""
        return set(self._r.image(_subset(s)))

    def preimage(self, s):
        """``{a : a R b for some b in s}``."""
        return set(self._r.preimage(_subset(s)))

    # -- properties ----------------------------------------------------------------------------------------------

    def is_reflexive(self):
        """Whether a R a for every a."""
        return self._r.is_reflexive()

    def is_irreflexive(self):
        """Whether a R a for no a."""
        return self._r.is_irreflexive()

    def is_symmetric(self):
        """Whether a R b implies b R a."""
        return self._r.is_symmetric()

    def is_antisymmetric(self):
        """Whether a R b and b R a imply a = b."""
        return self._r.is_antisymmetric()

    def is_asymmetric(self):
        """Whether a R b implies not b R a."""
        return self._r.is_asymmetric()

    def is_transitive(self):
        """Whether a R b and b R c imply a R c."""
        return self._r.is_transitive()

    def is_connex(self):
        """Whether a R b or b R a for every a, b (a = b included)."""
        return self._r.is_connex()

    def is_equivalence(self):
        """Whether R is reflexive, symmetric and transitive."""
        return self._r.is_equivalence()

    def is_preorder(self):
        """Whether R is reflexive and transitive."""
        return self._r.is_preorder()

    def is_partial_order(self):
        """Whether R is reflexive, antisymmetric and transitive."""
        return self._r.is_partial_order()

    def is_total_order(self):
        """Whether R is a connex partial order."""
        return self._r.is_total_order()

    def is_functional(self):
        """Whether each a relates to at most one b."""
        return self._r.is_functional()

    def is_left_total(self):
        """Whether each a relates to at least one b."""
        return self._r.is_left_total()

    def is_function(self):
        """Whether R is a total function from A to B."""
        return self._r.is_function()

    def is_injective(self):
        """Whether each b is related from at most one a."""
        return self._r.is_injective()

    def is_surjective(self):
        """Whether each b is related from at least one a."""
        return self._r.is_surjective()

    def is_bijective(self):
        """Whether R is a bijection from A onto B."""
        return self._r.is_bijective()

    # -- derived relations -----------------------------------------------------------------------------------------

    def inverse(self):
        """The converse ``{(b, a) : a R b}`` ⊆ B × A."""
        return Relation._wrap(self._r.inverse())

    def compose(self, other):
        """``self`` then `other`: ``{(a, c) : a self b and b other c}``; ValueError unless self's B is other's A."""
        if not isinstance(other, Relation):
            raise _TypeError(f"compose needs a Relation, got {type(other).__name__}")
        return Relation._wrap(self._r.compose(other._r))

    def reflexive_closure(self):
        """R ∪ {(a, a)}."""
        return Relation._wrap(self._r.reflexive_closure())

    def symmetric_closure(self):
        """R ∪ R⁻¹."""
        return Relation._wrap(self._r.symmetric_closure())

    def transitive_closure(self):
        """R⁺, the smallest transitive relation holding R."""
        return Relation._wrap(self._r.transitive_closure())

    def reflexive_transitive_closure(self):
        """R*, the smallest reflexive and transitive relation holding R."""
        return Relation._wrap(self._r.reflexive_transitive_closure())

    def equivalence_classes(self):
        """The classes of an equivalence, ordered by their smallest elements (ValueError unless an equivalence)."""
        return [set(c) for c in self._r.equivalence_classes()]

    def hasse_diagram(self):
        """The covering pairs of a partial order (ValueError unless one)."""
        return Relation._wrap(self._r.hasse_diagram())

    def __or__(self, other):
        if not isinstance(other, Relation):
            return NotImplemented
        return Relation._wrap(self._r.union(other._r))

    def __and__(self, other):
        if not isinstance(other, Relation):
            return NotImplemented
        return Relation._wrap(self._r.intersection(other._r))

    def __eq__(self, other):
        if not isinstance(other, Relation):
            return NotImplemented
        return self._r == other._r

    def __hash__(self):
        return hash(self._r)

    def __repr__(self):
        shape = f"{self.n}" if self.is_homogeneous() else f"{self.n}, m={self.m}"
        return f"Relation({shape}, {self._r.pairs()!r})"


def _order(order):
    if not isinstance(order, Relation):
        raise _TypeError(f"expected a Relation, got {type(order).__name__}")
    return order._r


def equivalence_classes(r):
    """The classes of the equivalence `r`, as sets ordered by their smallest elements."""
    return [set(c) for c in _order(r).equivalence_classes()]


def hasse_diagram(order):
    """The Hasse diagram (transitive reduction) of a partial order: its covering pairs, as a Relation."""
    return Relation._wrap(_order(order).hasse_diagram())


def minimal_elements(order, subset=None):
    """The elements of `subset` (None: the universe) with no smaller one in it, under the partial order."""
    return set(_order(order).minimal_elements(_subset(subset)))


def maximal_elements(order, subset=None):
    """The elements of `subset` (None: the universe) with no larger one in it."""
    return set(_order(order).maximal_elements(_subset(subset)))


def least_element(order, subset=None):
    """The element of `subset` (None: the universe) below all of it, or None."""
    return _order(order).least_element(_subset(subset))


def greatest_element(order, subset=None):
    """The element of `subset` (None: the universe) above all of it, or None."""
    return _order(order).greatest_element(_subset(subset))


def upper_bounds(order, subset):
    """The elements above every element of `subset` (the whole universe for an empty one)."""
    return set(_order(order).upper_bounds(_subset(subset)))


def lower_bounds(order, subset):
    """The elements below every element of `subset` (the whole universe for an empty one)."""
    return set(_order(order).lower_bounds(_subset(subset)))


def supremum(order, subset):
    """The least upper bound (join) of `subset`, or None; that of the empty set is the least element."""
    return _order(order).supremum(_subset(subset))


def infimum(order, subset):
    """The greatest lower bound (meet) of `subset`, or None; that of the empty set is the greatest element."""
    return _order(order).infimum(_subset(subset))


def is_lattice(order):
    """Whether every two elements of the partial order have a supremum and an infimum."""
    return _order(order).is_lattice()


def is_chain(order, subset=None):
    """Whether every two elements of `subset` (None: the universe) are comparable."""
    return _order(order).is_chain(_subset(subset))


def is_antichain(order, subset=None):
    """Whether no two distinct elements of `subset` (None: the universe) are comparable."""
    return _order(order).is_antichain(_subset(subset))


def linear_extension(r):
    """A topological order of the elements, every pair ``a R b`` (a ≠ b) keeping a before b; ValueError when such
    pairs form a cycle."""
    return _order(r).linear_extension()


def longest_chain(order):
    """A longest chain of the partial order, ascending: its length is the order's height."""
    return _order(order).longest_chain()


def minimum_chain_partition(order):
    """A partition of the universe into the fewest chains (Dilworth), each ascending."""
    return _order(order).minimum_chain_partition()


def maximum_antichain(order):
    """A largest antichain: its size is the order's width, the number of chains of
    :func:`minimum_chain_partition`."""
    return set(_order(order).maximum_antichain())


# -- counting ------------------------------------------------------------------------------------------------------

def _natural(n, name):
    if isinstance(n, bool):
        raise _TypeError(f"{name} must be an int, got bool")
    try:
        n = _operator.index(n)
    except TypeError:
        raise _TypeError(f"{name} must be an int, got {type(n).__name__}") from None
    if n < 0:
        raise _ValueError(f"{name} must be non-negative, got {n}")
    return n


def binomial(n, k):
    """C(n, k), the number of k-element subsets of an n-element set; 0 when k > n."""
    n, k = _natural(n, "n"), _natural(k, "k")
    try:
        return _logical.sets_binomial(n, k)
    except OverflowError:
        return _math.comb(n, k)


def factorial(n):
    """n!, the number of permutations of an n-element set."""
    n = _natural(n, "n")
    try:
        return _logical.sets_factorial(n)
    except OverflowError:
        return _math.factorial(n)


def stirling2(n, k):
    """S(n, k), the number of partitions of an n-element set into exactly k non-empty blocks."""
    n, k = _natural(n, "n"), _natural(k, "k")
    try:
        return _logical.sets_stirling2(n, k)
    except OverflowError:
        if k > n:
            return 0
        row = [1] + [0] * k  # S(0, j)
        for m in range(1, n + 1):
            for j in range(min(m, k), 0, -1):
                row[j] = j * row[j] + row[j - 1]
            row[0] = 0
        return row[k]


def bell(n):
    """B(n), the number of partitions of an n-element set; B(0) = 1."""
    n = _natural(n, "n")
    try:
        return _logical.sets_bell(n)
    except OverflowError:
        row = [1]
        for _ in range(n):
            nxt = [row[-1]]
            for value in row:
                nxt.append(nxt[-1] + value)
            row = nxt
        return row[0]


# -- enumerators ---------------------------------------------------------------------------------------------------

_BATCH = 1024


def _pool(items, name="iterable"):
    """The universe of an enumeration: an int n (the elements 0 … n-1, no pool), or the items of an iterable."""
    if isinstance(items, bool):
        raise _TypeError(f"{name} must be an int or an iterable, got bool")
    if isinstance(items, int) or (hasattr(items, "__index__") and not hasattr(items, "__iter__")):
        n = _operator.index(items)
        if n < 0:
            raise _ValueError(f"{name} must be non-negative, got {n}")
        return n, None
    try:
        pool = tuple(items)
    except TypeError:
        raise _TypeError(f"{name} must be an int or an iterable, got {type(items).__name__}") from None
    return len(pool), pool


def _drain(enumerator, convert):
    """The objects of a native enumerator, a batch at a time, each through `convert` (None: as they are)."""
    take = enumerator.take
    while True:
        batch = take(_BATCH)
        if convert is None:
            yield from batch
        else:
            for item in batch:
                yield convert(item)
        if len(batch) < _BATCH:
            return


def _picker(pool):
    return None if pool is None else (lambda indices: tuple(pool[i] for i in indices))


def power_set(iterable, order="binary"):
    """Every subset of `iterable` (or of ``range(n)`` for an int n), as tuples, from the empty one.

    Args:
        order: ``"binary"`` (the k-th subset holds item i when bit i of k is set) or ``"gray"`` (the reflected Gray
            code: consecutive subsets differ by one item). At most 63 items.
    """
    if order not in ("binary", "gray"):
        raise _ValueError(f"order must be 'binary' or 'gray', got {order!r}")
    n, pool = _pool(iterable)
    return _drain(_logical.PowerSetEnumerator(n, order == "gray"), _picker(pool))


def combinations(iterable, r):
    """The r-item combinations of `iterable` (or of ``range(n)``), as tuples in lexicographic order of positions:
    ``itertools.combinations``'s."""
    n, pool = _pool(iterable)
    return _drain(_logical.CombinationEnumerator(n, _natural(r, "r")), _picker(pool))


def permutations(iterable):
    """The permutations of `iterable` (or of ``range(n)``), as tuples in lexicographic order of positions:
    ``itertools.permutations``'s with ``r`` left out."""
    n, pool = _pool(iterable)
    return _drain(_logical.PermutationEnumerator(n), _picker(pool))


def set_partitions(iterable, k=None):
    """The partitions of `iterable` (or of ``range(n)``) into non-empty blocks, as lists of lists, blocks ordered by
    their first items; with `k`, those of exactly k blocks. There are B(n) of them (S(n, k) with k); the order is
    that of restricted growth strings."""
    n, pool = _pool(iterable)
    if k is not None:
        k = _natural(k, "k")
    enumerator = _logical.PartitionEnumerator(n)
    if pool is None and k is None:
        return _drain(enumerator, None)

    def convert(blocks):
        return blocks if pool is None else [[pool[i] for i in block] for block in blocks]

    partitions = _drain(enumerator, convert)
    return partitions if k is None else (p for p in partitions if len(p) == k)


def product(*iterables, repeat=1):
    """The Cartesian product of the iterables (an int n standing for ``range(n)``), as tuples, the last coordinate
    varying fastest: ``itertools.product``'s."""
    repeat = _natural(repeat, "repeat")
    pools = [_pool(items, "each argument") for items in iterables] * repeat
    enumerator = _logical.ProductEnumerator([n for n, _ in pools])
    if all(pool is None for _, pool in pools):
        return _drain(enumerator, None)
    columns = [pool for _, pool in pools]

    def convert(indices):
        return tuple(i if pool is None else pool[i] for pool, i in zip(columns, indices))

    return _drain(enumerator, convert)

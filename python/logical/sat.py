r"""Satisfiability: LogicAL's CDCL solver, DIMACS input and output, and cardinality encodings.

Literals are DIMACS integers, as in PySAT and every SAT tool: variable ``v`` is ``v`` (``v >= 1``), its negation
``-v``; a clause is an iterable of them, a formula an iterable of clauses. :class:`Solver` follows PySAT's ``Solver``
closely (``add_clause``, ``append_formula``, ``solve``, ``get_model``, ``get_core``, ``solve_limited``…), so a program
written for one runs on the other::

    from logical.sat import Solver

    with Solver(bootstrap_with=[[1, 2], [-1, 2], [-2, 3]]) as s:
        s.solve()                    # True
        s.model()                    # [-1, 2, 3]
        s.solve(assumptions=[-3])    # False
        s.core()                     # [-3]

The solver is a conflict-driven clause-learning one in the line of CaDiCaL and Kissat: focused and stable modes
alternating (Glucose restarts, then reluctant doubling with target phases and local-search rephasing), three tiers of
learnt clauses, preprocessing (probing, equivalent-literal substitution, gate-aware variable elimination), vivification,
and native cardinality and pseudo-Boolean constraints; with assumptions, failed-assumption cores, incremental clause addition, a
conflict budget and DRAT proofs. A search runs without the GIL
and answers Ctrl-C (and :meth:`Solver.interrupt` from another thread) within a few thousand conflicts.
"""
import operator as _operator

from logical import _logical
from logical._errors import TypeError as _TypeError, ValueError as _ValueError

__all__ = ["Solver", "MaxSatSolver", "solve", "BudgetExhausted", "read_dimacs", "to_dimacs", "read_wcnf", "to_wcnf",
           "at_least_one", "at_most_one", "exactly_one", "at_most_k", "at_least_k", "exactly_k", "pigeonhole",
           "random_k_cnf", "check_proof", "MAX_VARIABLES"]

#: The largest variable a formula may use (a literal's magnitude at most this).
MAX_VARIABLES = 2**31 - 2

_ENCODINGS = {"auto": 0, "pairwise": 1, "sequential": 2}
_RESTARTS = {"glucose": False, "luby": True}


class BudgetExhausted(_logical.error):
    """A one-call function (:func:`solve`, :func:`logical.asp.answer_sets`, :func:`logical.asp.optimum`) ran out of
    its conflict budget before an answer."""


def _clauses_of(formula):
    """The clauses of `formula`: an iterable of clauses, or an object holding them in ``.clauses`` (PySAT's CNF)."""
    clauses = getattr(formula, "clauses", None)
    return formula if clauses is None or callable(clauses) else clauses


def _encoding(encoding):
    try:
        return _ENCODINGS[encoding]
    except (KeyError, TypeError):
        raise _ValueError(f"encoding must be one of {sorted(_ENCODINGS)}, got {encoding!r}") from None


def _limit(conflict_limit, max_conflicts=None):
    # `max_conflicts` is the name of every layer (logical.asp too); `conflict_limit` stays as its alias.
    if conflict_limit is not None and max_conflicts is not None:
        raise _TypeError("give max_conflicts or its alias conflict_limit, not both")
    limit = max_conflicts if max_conflicts is not None else conflict_limit
    if limit is None:
        return None
    if isinstance(limit, bool):
        raise _TypeError("max_conflicts must be an int or None, got bool")
    return limit


class _Deleted:
    """Stands for the native solver once :meth:`Solver.delete` released it."""

    __slots__ = ()

    def __getattr__(self, name):
        raise _ValueError("the solver was deleted")


class Solver:
    """A CDCL SAT solver over DIMACS literals.

    Args:
        bootstrap_with: Clauses to start with: an iterable of clauses, or an object with a ``clauses`` attribute
            (PySAT's ``CNF``).
        proof: Whether to record a DRAT proof of unsatisfiability (:meth:`proof`).
        restarts: ``"glucose"`` (restart when recent learnt clauses' LBD runs above average) or ``"luby"``.
        luby_unit: Conflicts per unit of the Luby sequence, for Luby restarts.
        variable_decay: EVSIDS decay of the variable activities, in [0.5, 1).
        clause_decay: Decay of the learnt clauses' activities, in [0.5, 1).

    A solver is a context manager; leaving the block releases it (:meth:`delete`). It may be used from several
    threads, one call at a time: a call made while another runs raises :class:`RuntimeError`, except
    :meth:`interrupt`, meant for exactly that.
    """

    __slots__ = ("_native", "_budget")

    def __init__(self, bootstrap_with=None, *, proof=False, restarts="glucose", luby_unit=100, variable_decay=0.95,
                 clause_decay=0.999):
        if restarts not in _RESTARTS:
            raise _ValueError(f"restarts must be 'glucose' or 'luby', got {restarts!r}")
        if isinstance(luby_unit, bool) or not isinstance(luby_unit, int):
            raise _TypeError(f"luby_unit must be an int, got {type(luby_unit).__name__}")
        if not 1 <= luby_unit < 2**32:
            raise _ValueError(f"luby_unit must lie in [1, 2**32), got {luby_unit}")
        decays = {"variable_decay": variable_decay, "clause_decay": clause_decay}
        for name, decay in decays.items():
            if isinstance(decay, bool) or not isinstance(decay, (int, float)):
                raise _TypeError(f"{name} must be a float, got {type(decay).__name__}")
            if not 0.5 <= decay < 1.0:
                raise _ValueError(f"{name} must lie in [0.5, 1), got {decay}")
        self._native = _logical.SatSolver(bool(proof), _RESTARTS[restarts], luby_unit, float(variable_decay),
                                          float(clause_decay))
        self._budget = None
        if bootstrap_with is not None:
            self.add_clauses(_clauses_of(bootstrap_with))

    # -- clauses ---------------------------------------------------------------------------------------------------

    def add_clause(self, clause, no_return=True):
        """Add a clause (an iterable of nonzero ints); its variables are created as needed.

        Returns:
            bool: False once the clauses are known unsatisfiable (a conflict at the root), True otherwise. (PySAT's
            ``no_return`` is accepted and ignored: the answer is always returned.)
        """
        return self._native.add_clause(clause)

    def add_clauses(self, clauses):
        """Add clauses, every one checked before any is added (a bad literal leaves the solver unchanged).

        Returns:
            bool: False once the clauses are known unsatisfiable.
        """
        return self._native.add_clauses(_clauses_of(clauses))

    def append_formula(self, formula, no_return=True):
        """PySAT's name for :meth:`add_clauses`; `formula` may be a PySAT ``CNF``."""
        return self._native.add_clauses(_clauses_of(formula))

    def new_var(self):
        """Create a fresh variable and return its number (one more than the largest so far)."""
        return self._native.new_var()

    def add_at_most_one(self, lits, encoding="auto"):
        """Add "at most one of `lits` is true" (``encoding``: ``"auto"``, ``"pairwise"`` or ``"sequential"``)."""
        return self._native.add_cardinality(0, lits, 0, _encoding(encoding))

    def add_exactly_one(self, lits, encoding="auto"):
        """Add "exactly one of `lits` is true"."""
        return self._native.add_cardinality(1, lits, 0, _encoding(encoding))

    def add_at_most_k(self, lits, k):
        """Add "at most `k` of `lits` are true" (Sinz's sequential counter; auxiliary variables are created)."""
        return self._native.add_cardinality(2, lits, k, 0)

    def add_at_least_k(self, lits, k):
        """Add "at least `k` of `lits` are true"."""
        return self._native.add_cardinality(3, lits, k, 0)

    def add_exactly_k(self, lits, k):
        """Add "exactly `k` of `lits` are true"."""
        return self._native.add_cardinality(4, lits, k, 0)

    # -- solving ---------------------------------------------------------------------------------------------------

    def solve(self, assumptions=(), conflict_limit=None, *, max_conflicts=None):
        """Decide the clauses added so far, under `assumptions` (literals forced true for this call only).

        Args:
            assumptions: An iterable of literals.
            conflict_limit: The older name of `max_conflicts`, kept as its alias.
            max_conflicts: The most conflicts this call may spend (at least one is), or None for no limit.

        Returns:
            True if satisfiable (:meth:`model` holds a model), False if not (:meth:`core` names the assumptions to
            blame), None if the budget ran out or the search was interrupted. Learnt clauses are kept for the next
            call.
        """
        return self._native.solve(assumptions, _limit(conflict_limit, max_conflicts))

    def solve_limited(self, assumptions=(), expect_interrupt=False):
        """PySAT's :meth:`solve` under the budget :meth:`conf_budget` set (none by default).

        Every search here can be interrupted, so `expect_interrupt` is accepted and ignored.
        """
        return self._native.solve(assumptions, self._budget)

    def conf_budget(self, budget=-1):
        """Set the conflict budget of :meth:`solve_limited`: a non-negative int, or a negative one for none."""
        if isinstance(budget, bool) or not isinstance(budget, int):
            raise _TypeError(f"budget must be an int, got {type(budget).__name__}")
        self._budget = budget if budget >= 0 else None

    def interrupt(self):
        """Stop a search running in another thread: it returns None. Later searches stop at once, too, until
        :meth:`clear_interrupt`."""
        self._native.interrupt()

    def clear_interrupt(self):
        """Let searches run again after :meth:`interrupt`."""
        self._native.clear_interrupt()

    def is_busy(self):
        """Whether a search is running in another thread."""
        return self._native.is_busy()

    @property
    def status(self):
        """The last :meth:`solve`'s answer: True, False, or None (none yet, or unknown)."""
        return self._native.status()

    def model(self):
        """The model the last :meth:`solve` found, one literal per variable (``v`` if true, ``-v`` if false), or None
        unless it answered True."""
        model = self._native.model()
        return model if self._native.status() is True else None

    def value(self, lit):
        """The value of `lit` in the last model: True, False, or None (no model, or a variable outside it)."""
        return self._native.value(lit)

    def core(self):
        """After an unsatisfiable :meth:`solve` under assumptions, a subset of them that with the clauses is already
        unsatisfiable (empty when the clauses alone are); None after any other answer."""
        return self._native.core() if self._native.status() is False else None

    def proof(self):
        """The DRAT proof recorded so far (``proof=True``), as drat-trim reads it beside the formula: the clauses
        learnt and deleted, ending with the empty clause once the clauses were found unsatisfiable. None when no
        proof is recorded."""
        return self._native.proof()

    def enum_models(self, assumptions=()):
        """Yield every model, each followed by a clause that blocks it (the clauses stay: the solver ends
        unsatisfiable, as PySAT's)."""
        while self._native.solve(assumptions, None):
            model = self._native.model()
            yield model
            self._native.add_clause([-lit for lit in model])

    @property
    def stats(self):
        """The work counters (solves, decisions, propagations, conflicts, restarts…) and sizes, as a dict."""
        return self._native.stats()

    @property
    def num_vars(self):
        """The number of variables."""
        return self._native.num_vars()

    @property
    def num_clauses(self):
        """The number of problem clauses held (the root-satisfied ones dropped)."""
        return self._native.num_clauses()

    def okay(self):
        """Whether the clauses may still be satisfiable (False once a conflict at the root was found)."""
        return self._native.okay()

    # -- PySAT's names -----------------------------------------------------------------------------------------------

    def get_model(self):
        """PySAT's name for :meth:`model`."""
        return self.model()

    def get_core(self):
        """PySAT's name for :meth:`core`."""
        return self.core()

    def get_status(self):
        """PySAT's name for :attr:`status`."""
        return self._native.status()

    def get_proof(self):
        """PySAT's shape of :meth:`proof`: a list of lines, or None."""
        text = self._native.proof()
        return None if text is None else text.splitlines()

    def nof_vars(self):
        """PySAT's name for :attr:`num_vars`."""
        return self._native.num_vars()

    def nof_clauses(self):
        """PySAT's name for :attr:`num_clauses`."""
        return self._native.num_clauses()

    def accum_stats(self):
        """PySAT's name for :attr:`stats`."""
        return self._native.stats()

    # -- lifetime -----------------------------------------------------------------------------------------------------

    def delete(self):
        """Release the solver's memory; any later call raises ValueError."""
        self._native = _Deleted()

    close = delete

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.delete()
        return False

    def __repr__(self):
        if isinstance(self._native, _Deleted):
            return "<logical.sat.Solver (deleted)>"
        return f"<logical.sat.Solver: {self.num_vars} variables, {self.num_clauses} clauses>"


class MaxSatSolver:
    """A weighted partial MaxSAT solver using core-guided OLL with RC2 refinements.

    Clauses may be added until the first :meth:`solve`. The status is one of ``"optimal"``, ``"satisfiable"``
    (a best model was found before a limit), ``"unsatisfiable"`` (the hard part), or ``"unknown"``.
    """

    __slots__ = ("_native", "_status")
    _ANSWERS = ("optimal", "satisfiable", "unsatisfiable", "unknown")

    def __init__(self, *, stratification=True, exhaustion=True, am1=True, am1_budget=10_000_000, trim=5,
                 minimisation=True, minimise_budget=1000):
        if isinstance(am1_budget, bool) or not isinstance(am1_budget, int):
            raise _TypeError(f"am1_budget must be an int, got {type(am1_budget).__name__}")
        if am1_budget < 0:
            raise _ValueError(f"am1_budget must be non-negative, got {am1_budget}")
        if isinstance(trim, bool) or not isinstance(trim, int):
            raise _TypeError(f"trim must be an int, got {type(trim).__name__}")
        if trim < 0:
            raise _ValueError(f"trim must be non-negative, got {trim}")
        self._native = _logical.MaxSatSolver(bool(stratification), bool(exhaustion), bool(am1), am1_budget, trim,
                                             bool(minimisation), minimise_budget)
        self._status = "unknown"

    def add_hard(self, clause):
        """Add a hard clause; formula additions are rejected after the first solve."""
        self._native.add_hard(clause)

    def add_soft(self, clause, weight):
        """Add a soft clause with a positive integer cost."""
        if isinstance(weight, bool) or not isinstance(weight, int):
            raise _TypeError(f"weight must be an int, got {type(weight).__name__}")
        self._native.add_soft(clause, weight)

    def solve(self, conflict_limit=None, *, max_conflicts=None):
        """Solve, optionally with a total incremental-SAT conflict limit (`max_conflicts`, or its alias
        `conflict_limit`); return the status string."""
        self._status = self._ANSWERS[self._native.solve(_limit(conflict_limit, max_conflicts))]
        return self._status

    def model(self):
        """The best model as signed DIMACS literals, or None before one is found."""
        model = self._native.model()
        return model if self._status in ("optimal", "satisfiable") else None

    @property
    def status(self):
        """The latest status."""
        return self._status

    @property
    def cost(self):
        """The best model's cost."""
        return self._native.cost()

    @property
    def lower_bound(self):
        """The proved cost lower bound."""
        return self._native.lower_bound()

    @property
    def stats(self):
        """Core counts, sizes, SAT calls and conflict count."""
        return self._native.stats()

    def interrupt(self):
        """Interrupt a running solve."""
        self._native.interrupt()

    def clear_interrupt(self):
        """Allow solving after :meth:`interrupt`."""
        self._native.clear_interrupt()


def solve(clauses, assumptions=(), conflict_limit=None, *, max_conflicts=None):
    """Decide a formula in one call, within `max_conflicts` (or its alias `conflict_limit`) when given.

    Returns:
        list[int] | None: A model (one literal per variable) if satisfiable, None if not.

    Raises:
        BudgetExhausted: The conflict budget ran out first.
    """
    with Solver(bootstrap_with=clauses) as s:
        limit = _limit(conflict_limit, max_conflicts)
        answer = s.solve(assumptions, max_conflicts=limit)
        if answer is None:
            raise BudgetExhausted(f"no answer within {limit} conflicts")
        return s.model() if answer else None


def read_dimacs(text):
    """Read a formula in DIMACS CNF (``p cnf V C`` then the clauses, ``c`` comment lines anywhere).

    Args:
        text: The DIMACS text, a str or bytes (ASCII).

    Returns:
        tuple[int, list[list[int]]]: The variable count of the header and the clauses, in file order.

    Raises:
        ValueError: A malformed text; the message names the line.
    """
    if isinstance(text, (bytes, bytearray, memoryview)):
        text = bytes(text).decode("ascii")
    if not isinstance(text, str):
        raise _TypeError(f"text must be a str or bytes, got {type(text).__name__}")
    return _logical.sat_parse_dimacs(text)


def to_dimacs(clauses, num_vars=None):
    """Write a formula in DIMACS CNF: the header ``p cnf V C``, then one clause per line.

    Args:
        clauses: The clauses (or a PySAT ``CNF``).
        num_vars: The variable count of the header: at least the largest variable used (None: that one).
    """
    return _logical.sat_to_dimacs(_clauses_of(clauses), num_vars)


def read_wcnf(text):
    """Read current (`h` / weight lines) or legacy (`p wcnf`) MaxSAT input.

    Returns:
        tuple[int, list[list[int]], list[tuple[int, list[int]]]]: Variables, hard clauses and
        ``(weight, clause)`` soft clauses.
    """
    if isinstance(text, (bytes, bytearray, memoryview)):
        text = bytes(text).decode("ascii")
    if not isinstance(text, str):
        raise _TypeError(f"text must be a str or bytes, got {type(text).__name__}")
    return _logical.sat_parse_wcnf(text)


def to_wcnf(hard=(), soft=(), num_vars=None):
    """Write current MaxSAT Evaluation WCNF from hard and ``(weight, clause)`` soft clauses."""
    hard = list(_clauses_of(hard))
    soft = [(int(weight), list(clause)) for weight, clause in soft]
    used = max((abs(lit) for clauses in [hard, [c for _, c in soft]] for clause in clauses for lit in clause),
               default=0)
    if num_vars is None:
        num_vars = used
    if isinstance(num_vars, bool) or not isinstance(num_vars, int):
        raise _TypeError(f"num_vars must be an int, got {type(num_vars).__name__}")
    if num_vars < used:
        raise _ValueError("num_vars must be at least the largest variable used")
    return _logical.sat_to_wcnf(num_vars, hard, soft)


def _cardinality(kind, lits, bound, top, encoding):
    return _logical.sat_cardinality(kind, lits, bound, top, encoding)


def _literal(lit):
    """`lit`, checked as a DIMACS literal: a nonzero int of magnitude at most MAX_VARIABLES."""
    if isinstance(lit, bool):
        raise _TypeError("a literal must be an int, got bool")
    try:
        lit = _operator.index(lit)
    except TypeError:
        raise _TypeError(f"a literal must be an int, got {type(lit).__name__}") from None
    if lit == 0:
        raise _ValueError("0 is not a literal: literals are nonzero DIMACS integers")
    if abs(lit) > MAX_VARIABLES:
        raise _ValueError(f"a literal's magnitude must be at most {MAX_VARIABLES}")
    return lit


def at_least_one(lits):
    """The clauses of "at least one of `lits`": the one clause of them (the empty clause when there is none)."""
    return [[_literal(lit) for lit in lits]]


def at_most_one(lits, top=None, encoding="auto"):
    """The clauses of "at most one of `lits`".

    Args:
        lits: The literals.
        top: The largest variable in use: auxiliary variables are numbered from ``top + 1`` (None: the largest
            variable of `lits`).
        encoding: ``"pairwise"`` (no auxiliary variable, n(n-1)/2 clauses), ``"sequential"`` (Sinz's counter, n-1
            auxiliary variables, 3n-4 clauses) or ``"auto"`` (pairwise up to 6 literals).
    """
    return _cardinality(0, lits, 0, top, _encoding(encoding))


def exactly_one(lits, top=None, encoding="auto"):
    """The clauses of "exactly one of `lits`" (`top`, `encoding`: as :func:`at_most_one`)."""
    return _cardinality(1, lits, 0, top, _encoding(encoding))


def at_most_k(lits, k, top=None):
    """The clauses of "at most `k` of `lits`", by Sinz's sequential counter ((n-1)k auxiliary variables numbered from
    ``top + 1``); literals count with multiplicity."""
    return _cardinality(2, lits, k, top, 0)


def at_least_k(lits, k, top=None):
    """The clauses of "at least `k` of `lits`" (`top`: as :func:`at_most_k`)."""
    return _cardinality(3, lits, k, top, 0)


def exactly_k(lits, k, top=None):
    """The clauses of "exactly `k` of `lits`" (`top`: as :func:`at_most_k`)."""
    return _cardinality(4, lits, k, top, 0)


def pigeonhole(pigeons, holes):
    """The pigeonhole formula PHP(pigeons, holes): variable ``p * holes + h + 1`` means "pigeon p in hole h";
    unsatisfiable exactly when ``pigeons > holes``.

    Returns:
        tuple[int, list[list[int]]]: The variable count and the clauses.
    """
    return _logical.sat_pigeonhole(pigeons, holes)


def random_k_cnf(variables, clauses, k=3, seed=0):
    """A uniform random k-CNF: `clauses` clauses of `k` distinct variables, each negated with probability 1/2; the
    same for the same arguments on every platform.

    Returns:
        tuple[int, list[list[int]]]: The variable count and the clauses.
    """
    if isinstance(seed, bool) or not isinstance(seed, int):
        raise _TypeError(f"seed must be an int, got {type(seed).__name__}")
    return _logical.sat_random_k_cnf(variables, clauses, k, seed & (2**64 - 1))


def check_proof(clauses, proof, num_vars=None):
    """Whether `proof` (DRAT text, or its lines) is a valid RUP refutation of `clauses`: each added clause follows
    from the formula and the clauses added before it by unit propagation, and the empty clause is added.

    A check of moderate proofs, by plain repeated propagation; drat-trim checks industrial ones.
    """
    lines = proof.splitlines() if isinstance(proof, str) else proof
    steps = []
    for number, line in enumerate(lines, 1):
        words = line.split()
        if not words or words[0] == "c":
            continue
        deletion = words[0] == "d"
        try:
            values = [int(word) for word in words[1 if deletion else 0:]]
        except ValueError:
            raise _ValueError(f"proof line {number}: expected integers") from None
        if not values or values[-1] != 0 or 0 in values[:-1]:
            raise _ValueError(f"proof line {number}: a step is literals ended by 0")
        steps.append((deletion, values[:-1]))
    clauses = [list(c) for c in _clauses_of(clauses)]
    used = max((abs(lit) for c in clauses for lit in c), default=0)
    if num_vars is None:
        num_vars = used
    return _logical.sat_check_rup_proof(max(num_vars, used), clauses, steps)

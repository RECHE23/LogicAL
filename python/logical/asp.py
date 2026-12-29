r"""Answer set programming (ASP): stable models of ASP-Core-2 programs, with grounding, enumeration and optimisation.

The solver parses and grounds once, then either enumerates answer sets or optimises one objective::

    from logical import asp

    s = asp.Solver("a :- not b. b :- not a.")
    list(s.answer_sets())                      # [frozenset({'a'}), frozenset({'b'})]
    asp.answer_sets("1 {p; q} 1.")            # [frozenset({'p'}), frozenset({'q'})]
    best = asp.Solver("1 {a; b} 1. #minimize { 1@1,a; 2@1,b }.").optimum(strategy="linear")
    best.answer, best.costs, best.priorities, best.optimal

Long parsing, grounding and solving calls run without the GIL and answer Ctrl-C; :meth:`Solver.interrupt` stops a
search from another thread. :attr:`Solver.status` tells an exhausted search (``"unsatisfiable"``) from one stopped by
its budget or an interrupt (``"unknown"``); the one-call :func:`answer_sets` and :func:`optimum` raise
:class:`BudgetExhausted` for the latter. A syntax error raises
:class:`ParseError` (a ``SyntaxError`` with line and column); an unsafe rule or unsupported non-head-cycle-free
disjunction raises ``ValueError``; a grounding beyond `max_size` raises :class:`GroundingError`.
"""
from typing import NamedTuple
import operator as _operator

from logical import _logical
from logical._errors import RuntimeError as _RuntimeError, TypeError as _TypeError, ValueError as _ValueError
from logical.sat import BudgetExhausted

__all__ = ["ParseError", "GroundingError", "BudgetExhausted", "Stats", "Optimum", "Solver", "answer_sets", "optimum"]

_STRATEGIES = {"linear": 0, "core_guided": 1, "race": 2}
_STATUSES = ("satisfiable", "unsatisfiable", "unknown")


class ParseError(_logical.error, SyntaxError):
    """A syntax error in an ASP program; ``lineno`` and ``offset`` (also ``line`` and ``column``) locate it, from
    1."""

    @property
    def line(self):
        return self.lineno

    @property
    def column(self):
        return self.offset


class GroundingError(_logical.error, RuntimeError):
    """Grounding exceeded `max_size`."""


class Stats(NamedTuple):
    """Counters of one solver.

    Attributes:
        answers: Answer sets found.
        models: SAT models explored.
        loop_nogoods: Loop nogoods learnt by unfounded-set checks.
        cores: Unsatisfiable cores relaxed by core-guided optimisation.
        conflicts: SAT conflicts.
        decisions: SAT decisions.
    """

    answers: int
    models: int
    loop_nogoods: int
    cores: int
    conflicts: int
    decisions: int


class Optimum(NamedTuple):
    """The best answer set a minimisation found."""

    answer: frozenset[str]
    costs: tuple[int, ...]
    priorities: tuple[int, ...]
    optimal: bool


def _text(value, what):
    if not isinstance(value, str):
        raise _TypeError(f"{what} must be a str, got {type(value).__name__}")
    return value


def _count(value, what):
    if isinstance(value, bool):
        raise _TypeError(f"{what} must be an int, got bool")
    try:
        out = _operator.index(value)
    except TypeError:
        raise _TypeError(f"{what} must be an int, got {type(value).__name__}") from None
    if out < 0:
        raise _ValueError(f"{what} must be non-negative, got {out}")
    return out


def _max_conflicts(value):
    if value is None:
        return None
    if isinstance(value, bool):
        raise _TypeError(f"max_conflicts must be an int, -1 or None, got {type(value).__name__}")
    try:
        out = _operator.index(value)
    except TypeError:
        raise _TypeError(f"max_conflicts must be an int, -1 or None, got {type(value).__name__}") from None
    if out < -1:
        raise _ValueError(f"max_conflicts must be non-negative, -1 or None, got {out}")
    return out


def _strategy(value):
    try:
        return _STRATEGIES[value]
    except (KeyError, TypeError):
        raise _ValueError(f"strategy must be 'linear', 'core_guided' or 'race', got {value!r}") from None


def _status(value):
    if not 0 <= value < len(_STATUSES):
        raise _RuntimeError(f"logical.asp: unexpected native status {value}")
    return _STATUSES[value]


_logical.asp_set_types(ParseError, GroundingError)


class Solver:
    """An ASP solver over one source text (parsed and grounded at construction)."""

    __slots__ = ("_native", "_mode", "_status")

    def __init__(self, text, *, max_size=1 << 23):
        self._native = _logical.asp_solver(_text(text, "text"), _count(max_size, "max_size"))
        self._mode = None
        self._status = None

    def _enter_mode(self, mode):
        if self._mode is None:
            self._mode = mode
            return
        if self._mode != mode:
            if mode == "enumerate":
                raise _RuntimeError("this Solver was already used for optimisation; create a new Solver to enumerate")
            raise _RuntimeError("this Solver was already used for enumeration; create a new Solver to optimise")
        if mode == "optimise":
            raise _RuntimeError("optimum() may be called only once per Solver")

    def answer_sets(self, *, limit=None, max_conflicts=None):
        """Yield answer sets as frozensets of shown atoms.

        Args:
            limit: The number of answer sets to produce (None: all).
            max_conflicts: The conflict budget of each answer set's search (None or -1: no limit). One that runs out
                ends the generator with :attr:`status` ``"unknown"``, as does :meth:`interrupt`; a new generator
                carries on the search.
        """
        if limit is not None:
            limit = _count(limit, "limit")
        budget = _max_conflicts(max_conflicts)
        self._enter_mode("enumerate")  # after the arguments: a refused call leaves the solver unused
        produced = 0
        while limit is None or produced < limit:
            self._status = status = _status(self._native.next(budget))
            if status != "satisfiable":
                return  # no more answer sets, or the budget ran out
            produced += 1
            yield frozenset(self._native.answer())

    def optimum(self, *, strategy="linear", max_conflicts=None):
        """The best answer set under the objective, or None when no answer set exists (:attr:`status`
        ``"unsatisfiable"``) or none was found before the budget ran out or :meth:`interrupt` (``"unknown"``).

        `strategy` is ``"linear"`` (each answer set bounds the next), ``"core_guided"`` (unsatisfiable cores raise a
        lower bound), or ``"race"``: both on two threads, the first optimum stopping the other (each search then has
        `max_conflicts`); neither wins on every program. With ``"race"``, which optimal answer set comes back (when
        several are optimal) can vary from run to run."""
        how, budget = _strategy(strategy), _max_conflicts(max_conflicts)
        self._enter_mode("optimise")  # after the arguments: a refused call leaves the solver unused
        self._status = status = _status(self._native.minimise(how, budget))
        if status == "unsatisfiable":
            return None
        if status == "unknown" and self.stats.answers == 0:
            return None
        return Optimum(frozenset(self._native.answer()), tuple(self._native.costs()), tuple(self._native.priorities()),
                       bool(self._native.optimal()))

    @property
    def status(self):
        """The last search's answer: ``"satisfiable"``, ``"unsatisfiable"`` (no further answer set), ``"unknown"``
        (out of budget or interrupted), or None before any search."""
        return self._status

    def interrupt(self):
        """Stop a search running in another thread: it ends with :attr:`status` ``"unknown"``. Later searches stop at
        once, too, until :meth:`clear_interrupt`."""
        self._native.interrupt()

    def clear_interrupt(self):
        """Let searches run again after :meth:`interrupt`."""
        self._native.clear_interrupt()

    @property
    def stats(self):
        """The work counters."""
        return Stats(*self._native.stats())


def answer_sets(text, *, max_size=1 << 23, limit=None, max_conflicts=None):
    """Every answer set of `text` (the first `limit`) as a list of frozensets.

    Raises:
        BudgetExhausted: The search for one ran out of its `max_conflicts`.
    """
    solver = Solver(text, max_size=max_size)
    found = list(solver.answer_sets(limit=limit, max_conflicts=max_conflicts))
    if solver.status == "unknown":
        raise BudgetExhausted(f"answer set {len(found) + 1} not decided within {max_conflicts} conflicts")
    return found


def optimum(text, *, max_size=1 << 23, strategy="linear", max_conflicts=None):
    """The objective's best answer set (``optimal`` False when the budget ran out first), or None when there is no
    answer set.

    Raises:
        BudgetExhausted: The budget ran out before a first answer set.
    """
    solver = Solver(text, max_size=max_size)
    best = solver.optimum(strategy=strategy, max_conflicts=max_conflicts)
    if best is None and solver.status == "unknown":
        raise BudgetExhausted(f"no answer set within {max_conflicts} conflicts")
    return best

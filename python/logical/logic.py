r"""Logic programming and propositional logic: a Prolog interpreter, unification, stratified Datalog, and
propositional formulas with their normal forms and their CNF encodings for :mod:`logical.sat`.

Prolog programs are text, as in any Prolog; answers come back as Python values::

    from logical import logic

    p = logic.Program('''
        parent(tom, bob).  parent(bob, ann).  parent(bob, pat).
        grandparent(X, Z) :- parent(X, Y), parent(Y, Z).
    ''')
    [a["Z"] for a in p.query("grandparent(tom, Z)")]   # [Atom('ann'), Atom('pat')]
    logic.unify("f(X, b)", "f(a, Y)")                  # {'X': Atom('a'), 'Y': Atom('b')}

    d = logic.Datalog("edge(1, 2). edge(2, 3). path(X, Y) :- edge(X, Y). path(X, Y) :- edge(X, Z), path(Z, Y).")
    d.query("path(1, X)")                              # [(2,), (3,)]

    f = logic.Formula.parse("(a -> b) & a")
    f.tautology(), f.satisfiable()                     # (False, True)
    cnf = f.tseitin()                                  # clauses over 1..n for logical.sat.Solver

A term is an ``int``, an :class:`Atom` (a ``str``), a :class:`Var` (an unbound variable), a ``list`` (a proper Prolog
list, ``[]`` included) or a :class:`Term` (a compound ``functor(args…)``, and a partial list ``'.'(H, T)``); without the
occurs check, a cyclic answer shows ``Atom("...")`` where its cycle closes. A syntax error raises
:class:`ParseError` (a ``SyntaxError``, with the line and the column); a Prolog run-time error ends a query with
:class:`PrologError`. Queries run under an inference budget, without the GIL, and answer Ctrl-C and
:meth:`Program.interrupt`.
"""
import re as _re

from logical import _logical
from logical._errors import TypeError as _TypeError

__all__ = ["Atom", "Var", "Term", "ParseError", "PrologError", "Program", "Query", "QueryResult", "unify", "Datalog",
           "Formula", "CNF", "to_prolog"]


class ParseError(_logical.error, SyntaxError):
    """A syntax error in a program, a goal, a term or a formula; ``lineno`` and ``offset`` (also ``line`` and
    ``column``) locate it, from 1."""

    @property
    def line(self):
        return self.lineno

    @property
    def column(self):
        return self.offset


class PrologError(_logical.error, RuntimeError):
    """A run-time error ended a query (an uncaught Prolog exception: an unbound variable in arithmetic, a type
    error…)."""


class Atom(str):
    """A Prolog atom: a ``str`` (so ``Atom('a') == 'a'``), told apart from other strings by its type."""

    __slots__ = ()

    def __repr__(self):
        return f"Atom({str.__repr__(self)})"


class Var:
    """An unbound variable in an answer, by its name (``_0``, ``_1``… for the anonymous ones of an answer)."""

    __slots__ = ("name",)

    def __init__(self, name):
        self.name = str(name)

    def __eq__(self, other):
        return isinstance(other, Var) and other.name == self.name

    def __hash__(self):
        return hash(("Var", self.name))

    def __repr__(self):
        return f"Var({self.name!r})"


class Term:
    """A compound term ``functor(args…)``: ``functor`` a ``str``, ``args`` a tuple of terms."""

    __slots__ = ("functor", "args")

    def __init__(self, functor, args):
        self.functor = str(functor)
        self.args = tuple(args)

    @property
    def arity(self):
        return len(self.args)

    def __eq__(self, other):
        return isinstance(other, Term) and other.functor == self.functor and other.args == self.args

    def __hash__(self):
        return hash(("Term", self.functor, self.args))

    def __repr__(self):
        return f"Term({self.functor!r}, {self.args!r})"

    def __str__(self):
        return to_prolog(self)


_logical.logic_set_types(Atom, Var, Term, ParseError)

_PLAIN_ATOM = _re.compile(r"[a-z][A-Za-z0-9_]*\Z")
_SYMBOL_ATOM = _re.compile(r"[+\-*/\\^<>=~:.?@#&$]+\Z")


def _quote(name):
    if _PLAIN_ATOM.match(name) or _SYMBOL_ATOM.match(name) or name in ("[]", "!", ";", "{}"):
        return name
    return "'" + name.replace("\\", "\\\\").replace("'", "\\'") + "'"


def to_prolog(value):
    """The Prolog text of a term built of ints, Atoms (or plain strs, read as atoms), Vars, lists and Terms, in
    canonical form (``f(a, B)``, ``[1, 2]``, operators written as functors)."""
    out = []
    stack = [value]
    while stack:
        item = stack.pop()
        if isinstance(item, _Text):
            out.append(item.text)
        elif isinstance(item, bool):
            raise _TypeError("a term cannot be a bool")
        elif isinstance(item, int):
            out.append(str(item))
        elif isinstance(item, Var):
            out.append(item.name)
        elif isinstance(item, str):
            out.append(_quote(item))
        elif isinstance(item, (list, tuple)) and not isinstance(item, Term):
            parts = [_Text("[")]
            for i, element in enumerate(item):
                if i:
                    parts.append(_Text(", "))
                parts.append(element)
            parts.append(_Text("]"))
            stack.extend(reversed(parts))
        elif isinstance(item, Term):
            if not item.args:
                out.append(_quote(item.functor))
                continue
            parts = [_Text(_quote(item.functor) + "(")]
            for i, arg in enumerate(item.args):
                if i:
                    parts.append(_Text(", "))
                parts.append(arg)
            parts.append(_Text(")"))
            stack.extend(reversed(parts))
        else:
            raise _TypeError(f"cannot write a {type(item).__name__} as a Prolog term")
    return "".join(out)


class _Text:
    __slots__ = ("text",)

    def __init__(self, text):
        self.text = text


def _text(value, what):
    if not isinstance(value, str):
        raise _TypeError(f"{what} must be a str, got {type(value).__name__}")
    return value


def unify(a, b, occurs_check=True):
    """The most general unifier of two terms, written as text or built as Python terms (:func:`to_prolog`); a
    variable named in both is one variable.

    Returns:
        dict | None: Each named variable to its value (itself when left unbound), or None when they do not unify.
    """
    a = a if isinstance(a, str) and not isinstance(a, Atom) else to_prolog(a)
    b = b if isinstance(b, str) and not isinstance(b, Atom) else to_prolog(b)
    return _logical.logic_unify(a, b, bool(occurs_check))


# -- Prolog ----------------------------------------------------------------------------------------------------------

class QueryResult:
    """A query run to its end: ``answers`` (dicts variable name → value, in Prolog's order), ``status``
    (``"exhausted"``, ``"solution_limit"``, ``"inference_limit"`` or ``"error"``), ``inferences`` and ``message``
    (the error)."""

    __slots__ = ("answers", "status", "inferences", "message")

    def __init__(self, answers, status, inferences, message):
        self.answers = answers
        self.status = status
        self.inferences = inferences
        self.message = message

    def __iter__(self):
        return iter(self.answers)

    def __len__(self):
        return len(self.answers)

    def __bool__(self):
        return bool(self.answers)

    def __repr__(self):
        return f"<QueryResult {self.status}, {len(self.answers)} answers, {self.inferences} inferences>"


class Query:
    """The answers of a query, lazily: an iterator of dicts variable name → value. Once it ends, ``status`` says
    why; a run-time error raises :class:`PrologError` from the iteration."""

    __slots__ = ("_native", "_buffer")

    def __init__(self, native):
        self._native = native
        self._buffer = []

    def __iter__(self):
        return self

    def __next__(self):
        if not self._buffer:
            self._buffer = self._native.take(64)
            self._buffer.reverse()
            if not self._buffer:
                status, _, message, _, _ = self._native.state()
                if status == "error":
                    raise PrologError(message)
                raise StopIteration
        return self._buffer.pop()

    @property
    def status(self):
        """``"running"`` while answers may remain, then ``"exhausted"``, ``"solution_limit"``,
        ``"inference_limit"`` (also after an interrupt) or ``"error"``."""
        return self._native.state()[0]

    @property
    def inferences(self):
        """The goals called by the current run."""
        return self._native.state()[1]

    @property
    def message(self):
        """The error message, when ``status`` is ``"error"``."""
        return self._native.state()[2]

    @property
    def interrupted(self):
        """Whether :meth:`Program.interrupt` stopped it."""
        return self._native.state()[4]


class Program:
    """A Prolog program: clauses grouped by predicate in the order given.

    The interpreter runs Prolog's search (depth first, left to right) with cut, negation as failure, if-then-else,
    ``call/1``, unification and identity tests, integer arithmetic (``is``, comparisons) and the type tests, with the
    occurs check on by default. A program may be extended (:meth:`consult`) while queries run on it: they keep the
    version they started with.
    """

    __slots__ = ("_native",)

    def __init__(self, source=""):
        self._native = _logical.logic_program()
        if source:
            self.consult(source)

    def consult(self, text):
        """Add the clauses of a Prolog text (and record its queries ``?- G.``); on an error the program is
        unchanged."""
        self._native.consult(_text(text, "text"))

    @property
    def clause_count(self):
        return self._native.counts()[0]

    @property
    def predicate_count(self):
        return self._native.counts()[1]

    @property
    def queries(self):
        """The goals of the queries ``?- G.`` read by :meth:`consult`, as text."""
        return [self._native.query_text(i) for i in range(self._native.counts()[2])]

    def query(self, goal, *, limit=None, max_inferences=10_000_000, occurs_check=True):
        """The answers of `goal` (text; a leading ``?-`` and a final ``.`` are optional), lazily.

        Args:
            limit: The most answers to produce (None: all).
            max_inferences: The budget of goals called (None: none). The query runs in runs of budgets growing fourfold
                up to it, replaying the answers given, so as to answer Ctrl-C and :meth:`interrupt` between them.
            occurs_check: Sound unification (on), or ISO Prolog's (off: cyclic terms come back as their text).

        Returns:
            Query
        """
        return Query(_logical.LogicQuery(self._native, _text(goal, "goal"), max_inferences, limit, bool(occurs_check)))

    def solve_all(self, goal, *, limit=None, max_inferences=10_000_000, occurs_check=True):
        """Run `goal` to its end (arguments as :meth:`query`) and return a :class:`QueryResult`; a run-time error is
        its status, not an exception."""
        q = self.query(goal, limit=limit, max_inferences=max_inferences, occurs_check=occurs_check)
        answers = []
        while True:
            batch = q._native.take(1024)
            answers += batch
            if not batch:
                break
        status, inferences, message, _, _ = q._native.state()
        return QueryResult(answers, status, inferences, message)

    def interrupt(self):
        """Stop the queries running on this program, from another thread, at their next budget step."""
        self._native.interrupt()

    def __repr__(self):
        clauses, predicates, _ = self._native.counts()
        return f"<logical.logic.Program: {clauses} clauses, {predicates} predicates>"


# -- Datalog -----------------------------------------------------------------------------------------------------------

class Datalog:
    """A stratified Datalog program, evaluated bottom up (semi-naive) when queried.

    Facts and rules in Prolog syntax over constants (atoms and integers): no function symbol; rules safe; negation
    (``\\+ p(X)``) on lower strata; comparisons (``=``, ``\\=``, ``<``, ``=<``…). Arithmetic: ``X is Expr`` binds
    the 64-bit-checked value of an expression (``+ - * // mod min max abs``, unary minus) over integers and bound
    variables, and the numeric comparisons (``<``, ``=<``, ``>``, ``>=``, ``=:=``, ``=\\=``) take such expressions
    on both sides. Aggregates, stratified like negation: ``aggregate_all(count, Goal, N)`` and
    ``aggregate_all(sum(E)/max(E)/min(E), Goal, R)`` over the goal's distinct solutions, grouped by the variables
    bound before it; an empty group counts and sums to 0, and has no maximum or minimum. Answers are sorted tuples
    of the values of the query's named variables.
    """

    __slots__ = ("_native",)

    def __init__(self, source=""):
        self._native = _logical.logic_datalog()
        if source:
            self.consult(source)

    def consult(self, text):
        """Add facts, rules and queries; on an error the program is unchanged."""
        self._native.consult(_text(text, "text"))

    def query(self, goal):
        """The answers of `goal` (``path(a, X)``, or a conjunction), as sorted tuples of its variables' values."""
        return self._native.query(_text(goal, "goal"))

    def run(self, index):
        """The answers of the query ``?- G.`` number `index` read by :meth:`consult`."""
        return self._native.stored_query(index)

    def facts(self, name, arity):
        """The tuples of relation `name`/`arity` in the model, sorted."""
        return self._native.facts(_text(name, "name"), arity)

    @property
    def fact_count(self):
        """The tuples of the model, all relations together."""
        return self._native.counts()[0]

    @property
    def strata(self):
        """The number of strata."""
        return self._native.counts()[1]

    def __repr__(self):
        return f"<logical.logic.Datalog: {self._native.counts()[0]} facts in its model>"


# -- propositional logic -------------------------------------------------------------------------------------------

class CNF:
    """Clauses over the variables 1 … ``num_vars`` in DIMACS convention, ready for :class:`logical.sat.Solver`
    (``Solver(bootstrap_with=cnf)``). ``variables[i]`` names variable ``i + 1``; the others are Tseitin's."""

    __slots__ = ("num_vars", "clauses", "variables")

    def __init__(self, num_vars, clauses, variables):
        self.num_vars = num_vars
        self.clauses = clauses
        self.variables = variables

    @property
    def nv(self):
        """PySAT's name for ``num_vars``."""
        return self.num_vars

    def __iter__(self):
        return iter(self.clauses)

    def __len__(self):
        return len(self.clauses)

    def to_dimacs(self):
        """The DIMACS CNF text."""
        return _logical.sat_to_dimacs(self.clauses, self.num_vars)

    def __repr__(self):
        return f"<logical.logic.CNF: {self.num_vars} variables, {len(self.clauses)} clauses>"


class Formula:
    """A propositional formula, immutable: parsed (:meth:`parse`) or built from :meth:`var` and :meth:`constant`
    with ``~`` (not), ``&``, ``|``, ``^`` (xor), ``>>`` (implies) and :meth:`iff`.

    Syntax of :meth:`parse`, loosest first: ``<->`` (``<=>``), ``->`` (``=>``), ``|`` (``||``, ``\\/``), ``^``, ``&``
    (``&&``, ``/\\``), prefix ``!`` (``~``); constants ``true``, ``false``, ``1``, ``0``; identifiers; parentheses.
    """

    __slots__ = ("_f",)

    def __init__(self, native):
        if not isinstance(native, _logical.Formula):
            raise _TypeError("build a Formula with Formula.parse, Formula.var or Formula.constant")
        self._f = native

    @classmethod
    def parse(cls, text):
        return cls(_logical.logic_formula_parse(_text(text, "text")))

    @classmethod
    def var(cls, name):
        return cls(_logical.logic_formula_variable(_text(name, "name")))

    @classmethod
    def constant(cls, value):
        return cls(_logical.logic_formula_constant(bool(value)))

    def _combine(self, op, other):
        if not isinstance(other, Formula):
            return NotImplemented
        return Formula(_logical.logic_formula_combine(op, self._f, other._f))

    def __invert__(self):
        return Formula(_logical.logic_formula_combine(0, self._f, self._f))

    def __and__(self, other):
        return self._combine(1, other)

    def __or__(self, other):
        return self._combine(2, other)

    def __xor__(self, other):
        return self._combine(3, other)

    def __rshift__(self, other):
        return self._combine(4, other)

    def implies(self, other):
        """self → other."""
        out = self._combine(4, other)
        if out is NotImplemented:
            raise _TypeError("expected a Formula")
        return out

    def iff(self, other):
        """self ↔ other."""
        out = self._combine(5, other)
        if out is NotImplemented:
            raise _TypeError("expected a Formula")
        return out

    @property
    def variables(self):
        """The variables' names, in the order the truth table and the CNF number them."""
        return self._f.variables()

    def evaluate(self, assignment):
        """The truth value under `assignment`: a dict name → bool, or one value per variable in order."""
        names = self._f.variables()
        if isinstance(assignment, dict):
            values = [bool(assignment[name]) for name in names]
        else:
            values = [bool(v) for v in assignment]
        return self._f.evaluate(values)

    def truth_table(self):
        """The values under the 2**n assignments, assignment k giving variable i the bit i of k (at most 24
        variables)."""
        bits = self._f.truth_table()
        return [bool(bits >> k & 1) for k in range(1 << len(self._f.variables()))]

    def model_count(self):
        return self._f.model_count()

    def satisfiable(self):
        return self._f.satisfiable()

    def tautology(self):
        return self._f.tautology()

    def equivalent(self, other):
        """Whether both agree under every assignment (variables merged by name)."""
        if not isinstance(other, Formula):
            raise _TypeError("expected a Formula")
        return self._f.equivalent(other._f)

    def nnf(self):
        """The negation normal form."""
        return Formula(self._f.nnf())

    def simplify(self):
        """An equivalent formula without constants (unless it is one), double negations or duplicates."""
        return Formula(self._f.simplify())

    def to_cnf(self, max_clauses=1_000_000):
        """An equivalent CNF by distribution (ValueError past `max_clauses`)."""
        num_vars, clauses = self._f.to_cnf(max_clauses)
        return CNF(num_vars, clauses, self._f.variables())

    def tseitin(self):
        """Tseitin's equisatisfiable CNF: the variables 1 … n, then one per connective; linear in size."""
        num_vars, clauses = self._f.tseitin()
        return CNF(num_vars, clauses, self._f.variables())

    @property
    def size(self):
        """The nodes of its DAG."""
        return self._f.size()

    def __eq__(self, other):
        if not isinstance(other, Formula):
            return NotImplemented
        return self._f == other._f

    def __hash__(self):
        return hash(str(self))

    def __str__(self):
        return self._f.text()

    def __repr__(self):
        return f"Formula.parse({self._f.text()!r})"

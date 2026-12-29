r"""Constraint programming over finite integer domains: a model of variables and constraints, and a search that
finds a solution, an optimal one, or all of them.

Variables come from a :class:`Model` and combine with Python's operators into linear expressions and constraints::

    from logical import csp

    m = csp.Model()
    x = m.int_var(0, 9, "x")
    y = m.int_var(0, 9, "y")
    m.add(2 * x + 3 * y <= 20)
    m.add(x != y)
    m.maximize(x + y)
    r = csp.solve(m)
    r.status          # 'optimal'
    r[x], r[y]        # (9, 0)
    r.objective       # 9

Beyond linear constraints (``<=``, ``>=``, ``<``, ``>``, ``==``, ``!=``), a model takes reified and half-reified ones
(:meth:`Model.reify`, :meth:`Model.imply`), ``all_different`` (Régin's filtering or value elimination), ``element``,
``table`` (compact-table), clauses over Boolean variables, ``minimum``, ``maximum``, ``abs``, ``times`` and
``count``. Values lie within ±2**30 and a domain spans at most 2**24 integers. The search is depth-first with
propagation, first-fail or dom/wdeg branching, optional Luby restarts, branch and bound for an objective, and node and
failure budgets; it runs without the GIL and answers Ctrl-C and :meth:`Model.interrupt`.
"""
import operator as _operator

from logical import _logical

__all__ = ["Model", "IntVar", "LinearExpr", "Constraint", "Result", "solve", "solve_all", "propagate"]

_RELATIONS = {"<=": 0, "==": 1, "!=": 2}
_VAR_HEURISTICS = {"input_order": 0, "first_fail": 1, "dom_wdeg": 2}
_VALUE_HEURISTICS = {"min": 0, "max": 1, "split": 2, "random": 3}


def _integer(value, what):
    if isinstance(value, bool):
        raise TypeError(f"{what} must be an int, got bool")
    try:
        return _operator.index(value)
    except TypeError:
        raise TypeError(f"{what} must be an int, got {type(value).__name__}") from None


class LinearExpr:
    """A linear expression ``Σ coef·x + constant`` over the variables of one model; ``+``, ``-``, and ``*`` by an
    integer build them (the product of two expressions is not linear: post :meth:`Model.times`)."""

    __slots__ = ("_model", "_terms", "_constant")

    def __init__(self, model, terms, constant):
        self._model = model
        self._terms = terms  # variable index -> coefficient
        self._constant = constant

    @staticmethod
    def _of(value, model=None):
        """`value` (an expression, a variable or an int) as (model, terms, constant)."""
        if isinstance(value, LinearExpr):
            return value._model, value._terms, value._constant
        if isinstance(value, Constraint):
            raise TypeError("a constraint is not an expression")
        return model, {}, _integer(value, "a constant")

    def _combine(self, other, sign):
        model, terms, constant = LinearExpr._of(other, self._model)
        if model is not None and self._model is not None and model is not self._model:
            raise ValueError("the expressions belong to different models")
        merged = dict(self._terms)
        for index, coef in terms.items():
            merged[index] = merged.get(index, 0) + sign * coef
        return LinearExpr(self._model or model, merged, self._constant + sign * constant)

    def __add__(self, other):
        return self._combine(other, 1)

    def __radd__(self, other):
        return self._combine(other, 1)

    def __sub__(self, other):
        return self._combine(other, -1)

    def __rsub__(self, other):
        return (-self)._combine(other, 1)

    def __neg__(self):
        return LinearExpr(self._model, {i: -c for i, c in self._terms.items()}, -self._constant)

    def __pos__(self):
        return self

    def __mul__(self, k):
        if isinstance(k, LinearExpr):
            raise TypeError("the product of two expressions is not linear: post Model.times(z, x, y)")
        k = _integer(k, "a coefficient")
        return LinearExpr(self._model, {i: c * k for i, c in self._terms.items()}, self._constant * k)

    __rmul__ = __mul__

    def __le__(self, other):
        return Constraint(self - other, "<=")

    def __ge__(self, other):
        return Constraint(-(self - other), "<=")

    def __lt__(self, other):
        return Constraint(self - other + 1, "<=")

    def __gt__(self, other):
        return Constraint(-(self - other) + 1, "<=")

    @staticmethod
    def _comparable(other):
        return isinstance(other, LinearExpr) or (not isinstance(other, bool) and hasattr(other, "__index__"))

    def __eq__(self, other):
        if not LinearExpr._comparable(other):
            return NotImplemented
        return Constraint(self - other, "==")

    def __ne__(self, other):
        if not LinearExpr._comparable(other):
            return NotImplemented
        return Constraint(self - other, "!=")

    __hash__ = None

    def __bool__(self):
        raise TypeError("an expression has no truth value")

    def _value(self, values):
        return self._constant + sum(c * values[i] for i, c in self._terms.items())

    def __repr__(self):
        names = self._model._names if self._model is not None else {}
        parts = [f"{c}*{names.get(i, f'x{i}')}" for i, c in self._terms.items() if c != 0]
        if self._constant or not parts:
            parts.append(str(self._constant))
        return " + ".join(parts)


class IntVar(LinearExpr):
    """A variable of a :class:`Model`: an expression of its own, usable as a dict key (``==`` between two variables
    builds a constraint, whose truth is identity)."""

    __slots__ = ("_index", "name", "is_bool")

    def __init__(self, model, index, name, is_bool):
        super().__init__(model, {index: 1}, 0)
        self._index = index
        self.name = name
        self.is_bool = is_bool

    @property
    def index(self):
        """The variable's index in its model, in creation order."""
        return self._index

    def __hash__(self):
        return hash((id(self._model), self._index))

    def __repr__(self):
        return self.name


class Constraint:
    """A linear constraint ``expr rel 0`` (``rel`` one of ``<=``, ``==``, ``!=``), made by comparing expressions; post
    it with :meth:`Model.add`. Its truth value is defined only for ``==`` and ``!=`` between two variables, where it is
    identity, so that variables work as dict keys."""

    __slots__ = ("expr", "relation")

    def __init__(self, expr, relation):
        self.expr = expr
        self.relation = relation

    def __bool__(self):
        terms = self.expr._terms
        if self.relation in ("==", "!=") and self.expr._constant == 0:
            same = all(c == 0 for c in terms.values())
            pair = sorted(terms.values()) == [-1, 1]
            if same or pair:
                return same if self.relation == "==" else not same
        raise TypeError("a constraint has no truth value: post it with Model.add")

    def __repr__(self):
        return f"<Constraint {self.expr!r} {self.relation} 0>"


def _consistency(level):
    if level not in ("domain", "value"):
        raise ValueError(f"consistency must be 'domain' or 'value', got {level!r}")
    return level == "domain"


class Model:
    """A constraint model: variables over finite integer domains, constraints, and an optional objective.

    A constraint is checked when posted (TypeError, ValueError); one that merely cannot hold makes the model
    unsatisfiable. A model may be solved many times, and changed between solves; a search works on a copy taken when
    it starts.
    """

    __slots__ = ("_native", "_vars", "_names", "_hidden", "__weakref__")

    def __init__(self):
        self._native = _logical.csp_model()
        self._vars = []
        self._names = {}
        self._hidden = set()

    # -- variables ---------------------------------------------------------------------------------------------------

    def _new(self, index, name, is_bool, hidden=False):
        if name is None:
            name = f"{'_' if hidden else ''}x{index}"
        elif not isinstance(name, str):
            raise TypeError(f"name must be a str, got {type(name).__name__}")
        var = IntVar(self, index, name, is_bool)
        if hidden:
            self._hidden.add(index)
        self._vars.append(var)
        self._names[index] = name
        return var

    def _sync(self):
        """Wraps the variables a constraint created on its own (count's indicators)."""
        for index in range(len(self._vars), self._native.var_count()):
            self._new(index, None, True, hidden=True)

    def int_var(self, lo, hi=None, name=None):
        """A new integer variable: ``int_var(lo, hi)`` over ``lo … hi``, or ``int_var(values)`` over exactly the
        values of an iterable."""
        if hi is None and not isinstance(lo, int) and hasattr(lo, "__iter__"):
            if isinstance(lo, (str, bytes)):
                raise TypeError("values must be an iterable of ints")
            values = list(lo)
            index = self._native.int_values(values)
            return self._new(index, name, set(values) <= {0, 1})
        if hi is None:
            raise TypeError("int_var takes (lo, hi) or (values)")
        lo, hi = _integer(lo, "lo"), _integer(hi, "hi")
        index = self._native.int_var(lo, hi)
        return self._new(index, name, 0 <= lo and hi <= 1)

    def int_vars(self, count, lo, hi, prefix="x"):
        """`count` new variables over ``lo … hi``, named ``prefix0``, ``prefix1``…"""
        count = _integer(count, "count")
        if count < 0:
            raise ValueError(f"count must be non-negative, got {count}")
        return [self.int_var(lo, hi, f"{prefix}{i}") for i in range(count)]

    def bool_var(self, name=None):
        """A new Boolean variable: an integer one over {0, 1}, 1 meaning true."""
        return self._new(self._native.bool_var(), name, True)

    @property
    def variables(self):
        """The variables created by the caller, in creation order."""
        return [v for v in self._vars if v._index not in self._hidden]

    def domain(self, x):
        """The initial domain of `x`, increasing."""
        return self._native.domain(self._var(x))

    def __repr__(self):
        return f"<logical.csp.Model: {len(self.variables)} variables, {self._native.constraint_count()} constraints>"

    # -- arguments -----------------------------------------------------------------------------------------------

    def _var(self, x, what="a variable"):
        if not isinstance(x, IntVar):
            raise TypeError(f"{what} must be an IntVar, got {type(x).__name__}")
        if x._model is not self:
            raise ValueError(f"{x!r} belongs to another model")
        return x._index

    def _vars_of(self, xs, what="a variable"):
        if isinstance(xs, IntVar):
            raise TypeError("expected a sequence of variables, got one variable")
        return [self._var(x, what) for x in xs]

    def _linear(self, c):
        if isinstance(c, bool):
            raise TypeError("a constraint evaluated to a bool: compare variables or expressions, not plain values")
        if not isinstance(c, Constraint):
            raise TypeError(f"expected a constraint (such as x + y <= 3), got {type(c).__name__}")
        expr = c.expr
        if expr._model is not None and expr._model is not self:
            raise ValueError("the constraint belongs to another model")
        items = list(expr._terms.items())
        return [i for i, _ in items], [k for _, k in items], expr._constant, _RELATIONS[c.relation]

    # -- constraints ---------------------------------------------------------------------------------------------

    def add(self, constraint):
        """Post a linear constraint (``x + y <= 3``, ``2 * x == y``, ``x != y + 1``…), or each of an iterable of
        them."""
        if not isinstance(constraint, (Constraint, bool)) and hasattr(constraint, "__iter__"):
            for c in constraint:
                self.add(c)
            return
        self._native.linear(0, *self._linear(constraint), None)

    def reify(self, b, constraint):
        """Post ``b ↔ constraint``: the Boolean variable `b` is 1 exactly when the linear constraint holds."""
        vars_, coefs, constant, rel = self._linear(constraint)
        self._native.linear(1, vars_, coefs, constant, rel, self._var(b, "b"))

    def imply(self, b, constraint):
        """Post ``b → constraint``: when `b` is 1, the linear constraint holds."""
        vars_, coefs, constant, rel = self._linear(constraint)
        self._native.linear(2, vars_, coefs, constant, rel, self._var(b, "b"))

    def all_different(self, xs, consistency="domain", offsets=None):
        """Post that the variables take pairwise distinct values (with `offsets`, that the ``xs[i] + offsets[i]``
        do: the diagonals of N-queens). ``consistency``: ``"domain"`` (Régin's matching-based filtering) or
        ``"value"`` (a fixed value removed from the others)."""
        level = _consistency(consistency)
        self._native.all_different(self._vars_of(xs), None if offsets is None else list(offsets), level)

    def element(self, index, values, result):
        """Post ``result == values[index]``, `index` counted from 0 (a variable), `values` integers."""
        self._native.element(self._var(index, "index"), list(values), self._var(result, "result"))

    def table(self, xs, tuples):
        """Post that ``(xs[0], …, xs[k-1])`` is one of `tuples` (an extensional constraint; no tuple makes the model
        unsatisfiable)."""
        self._native.table(self._vars_of(xs), [list(t) for t in tuples])

    def clause(self, positive, negative=()):
        """Post the clause ``p1 ∨ p2 ∨ … ∨ ¬n1 ∨ …`` over Boolean variables (an empty one makes the model
        unsatisfiable)."""
        self._native.clause(self._vars_of(positive), self._vars_of(negative))

    def minimum(self, y, xs):
        """Post ``y == min(xs)``."""
        self._native.extremum(0, self._var(y, "y"), self._vars_of(xs))

    def maximum(self, y, xs):
        """Post ``y == max(xs)``."""
        self._native.extremum(1, self._var(y, "y"), self._vars_of(xs))

    def abs(self, y, x):
        """Post ``y == |x|``."""
        self._native.abs(self._var(y, "y"), self._var(x, "x"))

    def times(self, z, x, y):
        """Post ``z == x * y``."""
        self._native.times(self._var(z, "z"), self._var(x, "x"), self._var(y, "y"))

    def count(self, xs, value, n):
        """Post ``n == |{i : xs[i] == value}|`` (one indicator variable per x, created by the model)."""
        self._native.count(self._vars_of(xs), _integer(value, "value"), self._var(n, "n"))
        self._sync()

    def _objective(self, expr, maximize):
        if isinstance(expr, IntVar) or isinstance(expr, LinearExpr):
            if expr._model is not None and expr._model is not self:
                raise ValueError("the objective belongs to another model")
            items = list(expr._terms.items())
            self._native.objective([i for i, _ in items], [k for _, k in items], expr._constant, maximize)
        else:
            self._native.objective([], [], _integer(expr, "the objective"), maximize)

    def minimize(self, expr):
        """Make the model an optimisation problem: minimise the linear expression (replaces an earlier objective)."""
        self._objective(expr, False)

    def maximize(self, expr):
        """Make the model an optimisation problem: maximise the linear expression (replaces an earlier objective)."""
        self._objective(expr, True)

    def interrupt(self):
        """Stop the searches running on this model, from another thread: between two runs of a search, or two of its
        solutions, it returns with what it has found."""
        self._native.interrupt()

    def solve(self, **options):
        """:func:`solve` of this model."""
        return solve(self, **options)


class Result:
    """The answer of :func:`solve`.

    Attributes:
        status: ``"optimal"`` (a solution proved optimal), ``"satisfiable"`` (a solution; for an optimisation, not
            proved optimal before a budget ran out or an interruption), ``"unsatisfiable"`` or ``"unknown"`` (no
            solution found within the budget).
        values: The solution as a dict variable → value (empty without one).
        objective: The objective's value at the solution, or None.
        stats: What the search did: nodes, fails, propagations, solutions, restarts, dives, dive_fails, max_depth, runs,
            interrupted.

    ``result[x]`` is the value of a variable, or of a linear expression, at the solution.
    """

    __slots__ = ("status", "values", "objective", "stats", "_raw")

    def __init__(self, status, values, objective, stats, raw):
        self.status = status
        self.values = values
        self.objective = objective
        self.stats = stats
        self._raw = raw

    def __getitem__(self, x):
        if self._raw is None:
            raise KeyError("no solution")
        if isinstance(x, LinearExpr):
            return x._value(self._raw)
        raise TypeError(f"expected a variable or an expression, got {type(x).__name__}")

    def __bool__(self):
        return self._raw is not None

    def __repr__(self):
        return f"<logical.csp.Result {self.status}, objective {self.objective}>"


def _options(model, var_heuristic, value_heuristic, seed):
    if not isinstance(model, Model):
        raise TypeError(f"expected a Model, got {type(model).__name__}")
    if var_heuristic not in _VAR_HEURISTICS:
        raise ValueError(f"var_heuristic must be one of {sorted(_VAR_HEURISTICS)}, got {var_heuristic!r}")
    if value_heuristic not in _VALUE_HEURISTICS:
        raise ValueError(f"value_heuristic must be one of {sorted(_VALUE_HEURISTICS)}, got {value_heuristic!r}")
    seed = _integer(seed, "seed") & (2**64 - 1)
    return _VAR_HEURISTICS[var_heuristic], _VALUE_HEURISTICS[value_heuristic], seed


def _solution(variables, raw):
    return {v: raw[v._index] for v in variables}


def solve(model, *, var_heuristic="first_fail", value_heuristic="min", restarts=False, seed=0, lns=False,
          max_nodes=None, max_fails=None):
    """Solve `model`: a solution, or an optimal one when it has an objective (branch and bound).

    Args:
        var_heuristic: ``"first_fail"`` (the smallest domain), ``"dom_wdeg"`` (domain size over the failures of its
            constraints) or ``"input_order"``.
        value_heuristic: ``"min"``, ``"max"``, ``"split"`` (halve the domain) or ``"random"`` (seeded by `seed`).
        restarts: Luby restarts: False, True (100 failures per unit) or the failures per unit.
        lns: Large neighbourhood search, once an objective has a solution: False, True (300 failures per dive) or the
            failures per dive. Dives fix part of the variables to their values in the best solution (seeded by
            `seed`) and get 1/256 of the failures, a quarter after one finds a better solution (stats["dive_fails"]);
            the rest go to the complete search, which still proves optimality.
            It needs restarts, and turns them on (100 failures per unit) if `restarts` is False.
        max_nodes, max_fails: Budgets of decisions and failures (None: none). With them or without, Ctrl-C and
            :meth:`Model.interrupt` stop the search at its next decision.

    Returns:
        Result
    """
    variables, values, seed = _options(model, var_heuristic, value_heuristic, seed)
    if isinstance(restarts, bool):
        use_restarts, scale = restarts, 100
    else:
        use_restarts, scale = True, _integer(restarts, "restarts")
    if isinstance(lns, bool):
        lns_fails = 300 if lns else None
    else:
        lns_fails = _integer(lns, "lns")
    use_restarts = use_restarts or lns_fails is not None
    status, raw, objective, stats = _logical.csp_solve(model._native, variables, values, seed, use_restarts, scale,
                                                       lns_fails, max_nodes, max_fails)
    return Result(status, {} if raw is None else _solution(model.variables, raw), objective, stats, raw)


def solve_all(model, limit=None, *, var_heuristic="first_fail", value_heuristic="min", seed=0, max_nodes=None,
              max_fails=None):
    """Every solution of `model` (its objective ignored), as dicts variable → value, lazily: an iterator, each
    solution listed once, at most `limit` of them. It ends early only when `max_nodes` or `max_fails` runs out or on
    :meth:`Model.interrupt`; Ctrl-C raises, as in :func:`solve`."""
    variables, values, seed = _options(model, var_heuristic, value_heuristic, seed)
    if limit is not None and _integer(limit, "limit") < 0:
        raise ValueError(f"limit must be non-negative, got {limit}")
    enumeration = _logical.CspEnumeration(model._native, variables, values, seed, max_nodes, max_fails)
    # The model's variables now, as the enumeration sees them: one declared later is not in its solutions.
    return _solutions(tuple(model.variables), enumeration, limit)


def _solutions(variables, enumeration, limit):
    produced = 0
    while limit is None or produced < limit:
        wanted = 256 if limit is None else min(256, limit - produced)
        batch = enumeration.take(wanted)
        for raw in batch:
            yield _solution(variables, raw)
        produced += len(batch)
        if not batch:  # a short batch hands over what was found; only an empty one ends the search
            return


def propagate(model):
    """The domains after propagation at the root, before any decision (the objective ignored): a dict variable →
    its values, increasing; None when propagation alone proves the model unsatisfiable."""
    if not isinstance(model, Model):
        raise TypeError(f"expected a Model, got {type(model).__name__}")
    domains = _logical.csp_propagate(model._native)
    if domains is None:
        return None
    return {v: domains[v._index] for v in model.variables}

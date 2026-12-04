// LogicAL: the Python extension module, its `csp` layer: the constraint model as a type (CspModel) that the Python
// surface fills with variables (indices) and constraints (indices and integers), the search as a function that
// answers Ctrl-C and Model.interrupt() between runs and between solutions, and the enumeration of every solution as a
// type that hands them out a batch at a time. logical.csp builds the expressions and the variables' operators.
#include "binding.hpp"

#include <logical/csp/csp.hpp>

#include <algorithm>
#include <limits>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lc = logical::csp;

namespace logical_binding {

  namespace {

    // ----------------------------------------------------------------------------------------------------------------
    // Errors and arguments.
    // ----------------------------------------------------------------------------------------------------------------

    /*!
     * Runs `body` with the model's std::out_of_range read as ValueError: the Python surface checks the variables
     * itself, so that exception can only be a value, an offset or a coefficient past the layer's limits.
     */
    template <class F>
    decltype(auto) limits_checked(F && body)
    {
      try {
        return std::forward<F>(body)();
      }
      catch (const std::out_of_range& refused) {
        raise(PyExc_ValueError, refused.what());
      }
    }

    //! A value of the layer: a signed 64-bit integer (the model checks it against `value_limit`).
    std::int64_t read_value(PyObject  * object,
                            const char* what)
    {
      bool            overflowed {false};
      const long long value      {read_integer(object, what, &overflowed)};
      if (overflowed) {
        raise(PyExc_ValueError, std::string {what} + " is out of range");
      }
      return static_cast<std::int64_t>(value);
    }

    std::vector<std::int64_t> read_values(PyObject  * iterable,
                                          const char* what)
    {
      return read_vector<std::int64_t>(iterable, what, [what](PyObject* item) { return read_value(item, what); });
    }

    //! A variable of `m`: an index below its variable count.
    lc::var read_var(PyObject       * object,
                     const lc::model& m)
    {
      return lc::var {read_index(object, "variable", m.var_count())};
    }

    std::vector<lc::var> read_vars(PyObject       * iterable,
                                   const lc::model& m)
    {
      return read_vector<lc::var>(iterable, "the variables", [&m](PyObject* item) { return read_var(item, m); });
    }

    //! The linear expression `Σ coefs[i]·vars[i] + constant`.
    lc::linear_expr read_linear(PyObject       * vars,
                                PyObject       * coefs,
                                PyObject       * constant,
                                const lc::model& m)
    {
      const std::vector<lc::var>      xs {read_vars(vars, m)};
      const std::vector<std::int64_t> cs {read_values(coefs, "a coefficient")};
      if (xs.size() != cs.size()) {
        raise(PyExc_ValueError, "one coefficient per variable is needed");
      }
      lc::linear_expr e;
      e.constant = read_value(constant, "the constant");
      for (std::size_t i {0}; i < xs.size(); ++i) {
        e.terms.push_back(lc::term {.coef = cs[i], .x = xs[i]});
      }
      static_cast<void>(e.checked());
      return e;
    }

    lc::relation read_relation(PyObject* object)
    {
      switch (read_integer(object, "relation")) {
        case 0: return lc::relation::less_equal;
        case 1: return lc::relation::equal;
        case 2: return lc::relation::not_equal;
        default: raise(PyExc_ValueError, "relation must be 0 (<=), 1 (==) or 2 (!=)");
      }
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The model.
    // ----------------------------------------------------------------------------------------------------------------

    /*!
     * What a CspModel holds: the model, the flag that keeps it to one change at a time (`busy`; a search works on a
     * copy, taken under it) and the flag that stops the searches running on it (`interrupted`).
     */
    struct model_box
    {
      lc::model         model;
      std::atomic<bool> busy        {false};
      std::atomic<bool> interrupted {false};

      model_box() = default;

      // The flags do not move: a box moves only before it is shared (into its Python object).
      model_box(model_box&& other) noexcept : model {std::move(other.model)}
      {}

      model_box(const model_box&)            = delete;
      model_box& operator=(const model_box&) = delete;
      model_box& operator=(model_box&&)      = delete;
      ~model_box()                           = default;
    };

    //! A new, empty model (a factory: a constructor takes at least one argument in the substrate).
    PyObject* new_model()
    {
      return sb::class_wrap<model_box>(model_box {});
    }

    //! Runs `change(model)` on the model, under its lock, the limits read as ValueError.
    template <class F>
    PyObject* changed(model_box& self,
                      F&&        change)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the model"};
                          return limits_checked([&] { return std::forward<F>(change)(self.model); });
                        });
    }

    PyObject* model_int_var(model_box& self,
                            PyObject * lo,
                            PyObject * hi)
    {
      return changed(self, [&](lc::model& m) {
                       return new_uint(m.int_var(read_value(lo, "lo"), read_value(hi, "hi")).id).release();
                     });
    }

    PyObject* model_int_values(model_box& self,
                               PyObject * values)
    {
      return changed(self, [&](lc::model& m) { return new_uint(m.int_var(read_values(values, "a value")).id).release(); });
    }

    PyObject* model_bool_var(model_box& self)
    {
      return changed(self, [&](lc::model& m) { return new_uint(m.bool_var().id).release(); });
    }

    PyObject* model_var_count(model_box& self)
    {
      return changed(self, [&](lc::model& m) { return new_uint(m.var_count()).release(); });
    }

    PyObject* model_constraint_count(model_box& self)
    {
      return changed(self, [&](lc::model& m) { return new_uint(m.constraints().size()).release(); });
    }

    PyObject* model_domain(model_box& self,
                           PyObject * x)
    {
      return changed(self, [&](lc::model& m) { return new_int_list(m.domain(read_var(x, m))).release(); });
    }

    //! `how` 0 posts the linear constraint, 1 `b ↔ c`, 2 `b → c`.
    PyObject* model_linear(model_box& self,
                           PyObject * how,
                           PyObject * vars,
                           PyObject * coefs,
                           PyObject * constant,
                           PyObject * rel,
                           PyObject * b)
    {
      return changed(self, [&](lc::model& m) {
                       const long long              mode {read_integer(how, "how")};
                       const lc::linear_constraint c {.expr = read_linear(vars, coefs, constant, m), .rel = read_relation(rel)};
                       if (mode == 0) {
                         m.add(c);
                       }
                       else if (mode == 1 || mode == 2) {
                         const lc::var flag {read_var(b, m)};
                         if (mode == 1) {
                           m.reify(flag, c);
                         }
                         else {
                           m.imply(flag, c);
                         }
                       }
                       else {
                         raise(PyExc_ValueError, "how must be 0 (add), 1 (reify) or 2 (imply)");
                       }
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_all_different(model_box& self,
                                  PyObject * vars,
                                  PyObject * offsets,
                                  bool       domain)
    {
      return changed(self, [&](lc::model& m) {
                       const std::vector<lc::var> xs {read_vars(vars, m)};
                       const lc::consistency      level {domain ? lc::consistency::domain : lc::consistency::value};
                       if (offsets == Py_None) {
                         m.all_different(xs, level);
                       }
                       else {
                         m.all_different(xs, read_values(offsets, "an offset"), level);
                       }
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_element(model_box& self,
                            PyObject * index,
                            PyObject * values,
                            PyObject * result)
    {
      return changed(self, [&](lc::model& m) {
                       const lc::var i {read_var(index, m)};
                       const lc::var r {read_var(result, m)};
                       m.element(i, read_values(values, "a value"), r);
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_table(model_box& self,
                          PyObject * vars,
                          PyObject * tuples)
    {
      return changed(self, [&](lc::model& m) {
                       const std::vector<lc::var>             xs {read_vars(vars, m)};
                       std::vector<std::vector<std::int64_t>> rows;
                       for_each_item(tuples, "the tuples", [&](PyObject* row) { rows.push_back(read_values(row, "a tuple's value")); });
                       m.table(xs, rows);
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_clause(model_box& self,
                           PyObject * positive,
                           PyObject * negative)
    {
      return changed(self, [&](lc::model& m) {
                       const std::vector<lc::var> p {read_vars(positive, m)};
                       const std::vector<lc::var> n {read_vars(negative, m)};
                       m.clause(p, n);
                       Py_RETURN_NONE;
                     });
    }

    //! `kind` 0 `y = min(xs)`, 1 `y = max(xs)`.
    PyObject* model_extremum(model_box& self,
                             PyObject * kind,
                             PyObject * y,
                             PyObject * xs)
    {
      return changed(self, [&](lc::model& m) {
                       const long long            which {read_integer(kind, "kind")};
                       const lc::var              target {read_var(y, m)};
                       const std::vector<lc::var> args {read_vars(xs, m)};
                       if (which == 0) {
                         m.minimum(target, args);
                       }
                       else if (which == 1) {
                         m.maximum(target, args);
                       }
                       else {
                         raise(PyExc_ValueError, "kind must be 0 (minimum) or 1 (maximum)");
                       }
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_abs(model_box& self,
                        PyObject * y,
                        PyObject * x)
    {
      return changed(self, [&](lc::model& m) {
                       const lc::var a {read_var(y, m)};
                       const lc::var b {read_var(x, m)};
                       m.abs(a, b);
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_times(model_box& self,
                          PyObject * z,
                          PyObject * x,
                          PyObject * y)
    {
      return changed(self, [&](lc::model& m) {
                       const lc::var a {read_var(z, m)};
                       const lc::var b {read_var(x, m)};
                       const lc::var c {read_var(y, m)};
                       m.times(a, b, c);
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_count(model_box& self,
                          PyObject * xs,
                          PyObject * value,
                          PyObject * n)
    {
      return changed(self, [&](lc::model& m) {
                       const std::vector<lc::var> args {read_vars(xs, m)};
                       const std::int64_t         v {read_value(value, "the value")};
                       const lc::var              target {read_var(n, m)};
                       m.count(args, v, target);
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_objective(model_box& self,
                              PyObject * vars,
                              PyObject * coefs,
                              PyObject * constant,
                              bool       maximize)
    {
      return changed(self, [&](lc::model& m) {
                       const lc::linear_expr e {read_linear(vars, coefs, constant, m)};
                       if (maximize) {
                         m.maximize(e);
                       }
                       else {
                         m.minimize(e);
                       }
                       Py_RETURN_NONE;
                     });
    }

    PyObject* model_interrupt(model_box& self)
    {
      self.interrupted.store(true, std::memory_order_release);
      Py_RETURN_NONE;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Searching.
    // ----------------------------------------------------------------------------------------------------------------

    model_box& model_of(PyObject* object)
    {
      return sb::class_unwrap<model_box>(object);
    }

    //! A copy of the model, taken under its lock: a search runs on it while the model stays free to change.
    lc::model snapshot(model_box& box)
    {
      const exclusive lock {box.busy, "the model"};
      return box.model;
    }

    //! The largest count a budget or a scale takes: a C++ int64's largest, or a 32-bit size_t's where that is smaller.
    constexpr std::size_t largest_count {
      static_cast<std::size_t>(std::min<std::uint64_t>(LLONG_MAX, std::numeric_limits<std::size_t>::max()))};

    //! A budget: None for none, else a non-negative integer.
    std::uint64_t read_budget(PyObject  * object,
                              const char* what)
    {
      return object == Py_None ? lc::unlimited : std::uint64_t {read_count(object, what, largest_count)};
    }

    lc::solve_options read_options(PyObject* variables,
                                   PyObject* values,
                                   PyObject* seed,
                                   PyObject* restarts,
                                   PyObject* restart_scale,
                                   PyObject* max_nodes,
                                   PyObject* max_fails)
    {
      lc::solve_options o;
      switch (read_integer(variables, "var_heuristic")) {
        case 0: o.variables = lc::variable_selection::input_order; break;
        case 1: o.variables = lc::variable_selection::first_fail; break;
        case 2: o.variables = lc::variable_selection::dom_wdeg; break;
        default: raise(PyExc_ValueError, "var_heuristic must lie in [0, 2]");
      }
      switch (read_integer(values, "value_heuristic")) {
        case 0: o.values = lc::value_selection::min; break;
        case 1: o.values = lc::value_selection::max; break;
        case 2: o.values = lc::value_selection::split; break;
        case 3: o.values = lc::value_selection::random; break;
        default: raise(PyExc_ValueError, "value_heuristic must lie in [0, 3]");
      }
      o.seed          = sb::caster<std::uint64_t>::from_python(seed);
      o.restarts      = sb::caster<bool>::from_python(restarts);
      o.restart_scale = read_count(restart_scale, "restart_scale", largest_count);
      if (o.restart_scale == 0) {
        raise(PyExc_ValueError, "restart_scale must be positive");
      }
      o.max_nodes = read_budget(max_nodes, "max_nodes");
      o.max_fails = read_budget(max_fails, "max_fails");
      return o;
    }

    /*!
     * Whether a search over this model runs without the GIL: always, but for a model of a few variables with no
     * constraint (whose enumeration hands out a solution every microsecond or so). A search of a dozen variables can
     * take hours, and an interrupt() from another thread needs the GIL to be heard.
     */
    bool releases_gil_searching(const lc::model& m) noexcept
    {
      return m.var_count() > 4 || !m.constraints().empty();
    }

    ref new_status(lc::status s)
    {
      switch (s) {
        case lc::status::satisfiable: return checked(PyUnicode_FromString("satisfiable"));
        case lc::status::unsatisfiable: return checked(PyUnicode_FromString("unsatisfiable"));
        case lc::status::optimal: return checked(PyUnicode_FromString("optimal"));
        default: return checked(PyUnicode_FromString("unknown"));
      }
    }

    void add_stats(lc::statistics&       total,
                   const lc::statistics& run)
    {
      total.nodes        += run.nodes;
      total.fails        += run.fails;
      total.propagations += run.propagations;
      total.solutions    += run.solutions;
      total.restarts     += run.restarts;
      total.max_depth     = std::max(total.max_depth, run.max_depth);
    }

    ref new_stats(const lc::statistics& s,
                  std::uint64_t         runs,
                  bool                  interrupted)
    {
      ref        dict {checked(PyDict_New())};
      const auto put = [&](const char* key, const ref& value) {
                         if (PyDict_SetItemString(dict.get(), key, value.get()) != 0) {
                           throw sb::error_already_set {};
                         }
                       };
      put("nodes", new_uint(s.nodes));
      put("fails", new_uint(s.fails));
      put("propagations", new_uint(s.propagations));
      put("solutions", new_uint(s.solutions));
      put("restarts", new_uint(s.restarts));
      put("max_depth", new_uint(s.max_depth));
      put("runs", new_uint(runs));
      put("interrupted", new_bool(interrupted));
      return dict;
    }

    //! Whether to stop: the model was interrupted, or a signal handler raised (then error_already_set is thrown).
    bool stop_requested(const model_box& box)
    {
      if (PyErr_CheckSignals() != 0) {
        throw sb::error_already_set {};
      }
      return box.interrupted.load(std::memory_order_acquire);
    }

    /*!
     * The nodes of the first run of a search without a node budget. Such a search runs in runs of doubling node
     * budgets, each from the root with the best objective found so far as a bound, so that between two runs it can
     * look at Ctrl-C and Model.interrupt(): the reruns cost at most the last run's work again, and a search done
     * within this many nodes runs once, exactly as logical::csp::solve.
     */
    constexpr std::uint64_t first_run_nodes {std::uint64_t {1} << 15U};

    /*!
     * Solves the model: `(status, values or None, objective or None, stats)`. With a node budget, one run, as
     * logical::csp::solve under the same options; without, runs of doubling budgets (see first_run_nodes). Between
     * two solutions of an optimisation, and between two runs, Ctrl-C raises and Model.interrupt() stops the search,
     * which answers with what it has (status unknown or satisfiable).
     */
    PyObject* csp_solve(PyObject* model,
                        PyObject* variables,
                        PyObject* values,
                        PyObject* seed,
                        PyObject* restarts,
                        PyObject* restart_scale,
                        PyObject* max_nodes,
                        PyObject* max_fails)
    {
      return translated([&] {
                          model_box&              box {model_of(model)};
                          lc::solve_options       options {read_options(variables, values, seed, restarts, restart_scale, max_nodes,
                                                                        max_fails)};
                          const lc::model         m {snapshot(box)};
                          box.interrupted.store(false, std::memory_order_release);
                          const bool              release {releases_gil_searching(m)};
                          const bool              chunked {options.max_nodes == lc::unlimited};
                          std::uint64_t           budget {chunked ? first_run_nodes : options.max_nodes};
                          std::vector<std::int64_t> best;
                          bool                    incumbent {false};
                          std::int64_t            objective {0};
                          std::int64_t            bound {0};
                          lc::statistics          total;
                          std::uint64_t           runs {0};
                          bool                    interrupted {false};
                          lc::status              answer {lc::status::unknown};
                          bool                    finished {false};
                          while (!finished) {
                            options.max_nodes = budget;
                            lc::detail::searcher search {m, options, true};
                            ++runs;
                            if (incumbent && m.has_objective()) {
                              search.engine().bound_objective(bound);
                            }
                            lc::detail::step step {lc::detail::step::limit};
                            while (true) {
                              step = without_gil(release, [&] { return search.next(); });
                              if (step != lc::detail::step::solution) {
                                break;
                              }
                              search.found();
                              best      = search.values();
                              incumbent = true;
                              if (!m.has_objective()) {
                                break;
                              }
                              objective                 = lc::detail::objective_value(m, best);
                              const std::int64_t internal {objective - m.objective().constant};
                              bound                     = m.maximizing() ? -internal - 1 : internal - 1;
                              search.engine().bound_objective(bound);
                              if (stop_requested(box)) {
                                interrupted = true;
                                break;
                              }
                            }
                            add_stats(total, search.stats());
                            if (step == lc::detail::step::solution && !m.has_objective()) {
                              answer   = lc::status::satisfiable;
                              finished = true;
                            }
                            else if (step == lc::detail::step::exhausted) {
                              answer   = incumbent ? lc::status::optimal : lc::status::unsatisfiable;
                              finished = true;
                            }
                            else {
                              // A budget ran out (or the search was interrupted between two solutions).
                              const bool fails_spent {search.stats().fails >= options.max_fails};
                              if (interrupted || !chunked || fails_spent || budget >= (std::uint64_t {1} << 62U) || stop_requested(box)) {
                                interrupted = interrupted || box.interrupted.load(std::memory_order_acquire);
                                answer      = incumbent ? lc::status::satisfiable : lc::status::unknown;
                                finished    = true;
                              }
                              budget *= 2;
                            }
                          }
                          ref values_out {incumbent ? new_int_list(best) : new_none()};
                          ref objective_out {incumbent && m.has_objective() ? new_int(objective) : new_none()};
                          return new_tuple(new_status(answer), values_out, objective_out, new_stats(total, runs, interrupted)).release();
                        });
    }

    //! The root domains after propagation, or None when propagation proves the model unsatisfiable.
    PyObject* csp_propagate(PyObject* model)
    {
      return translated([&] {
                          const lc::model m {snapshot(model_of(model))};
                          const auto      domains {without_gil(releases_gil_searching(m), [&] { return lc::propagate(m); })};
                          if (!domains) {
                            return new_none().release();
                          }
                          return new_list(*domains, [](const std::vector<std::int64_t>& d) { return new_int_list(d); }).release();
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Enumerating.
    // ----------------------------------------------------------------------------------------------------------------

    //! Every solution of a model, a batch at a time: the search of logical::csp::solve_all, kept between calls.
    struct enumeration_box
    {
      ref                       owner; // the CspModel whose interrupt() stops it, kept alive while this lives
      lc::model                 model;
      lc::detail::searcher      search;
      bool                      release   {false};
      bool                      done      {false};
      bool                      exhausted {false};
      std::atomic<bool>         busy      {false};

      enumeration_box(PyObject               * from,
                      lc::model                m,
                      const lc::solve_options& options)
        : owner {Py_NewRef(from)}, model {std::move(m)}, search {model, options, false}, release {releases_gil_searching(model)}
      {}

      // The flag does not move: a box moves only before it is shared (into its Python object).
      enumeration_box(enumeration_box&& other) noexcept
        : owner {std::move(other.owner)}, model {std::move(other.model)}, search {std::move(other.search)},
          release {other.release}, done {other.done}, exhausted {other.exhausted}
      {}

      enumeration_box(const enumeration_box&)            = delete;
      enumeration_box& operator=(const enumeration_box&) = delete;
      enumeration_box& operator=(enumeration_box&&)      = delete;
      ~enumeration_box()                                 = default;
    };

    enumeration_box make_enumeration(PyObject* model,
                                     PyObject* variables,
                                     PyObject* values,
                                     PyObject* seed,
                                     PyObject* max_nodes,
                                     PyObject* max_fails)
    {
      return translated([&] {
                          model_box&              box {model_of(model)};
                          const ref               scale {new_int(100)};
                          const lc::solve_options options {read_options(variables, values, seed, Py_False, scale.get(), max_nodes,
                                                                        max_fails)};
                          box.interrupted.store(false, std::memory_order_release);
                          return enumeration_box {model, snapshot(box), options};
                        });
    }

    //! The next `count` solutions at most: fewer when the search ends (exhausted, a budget spent, interrupted).
    PyObject* enumeration_take(enumeration_box& self,
                               PyObject       * count)
    {
      return translated([&] {
                          const exclusive   lock {self.busy, "the enumeration"};
                          const std::size_t wanted {read_count(count, "count", std::size_t {1} << 24U)};
                          ref               batch {checked(PyList_New(0))};
                          for (std::size_t i {0}; i < wanted && !self.done; ++i) {
                            const lc::detail::step step {without_gil(self.release, [&] { return self.search.next(); })};
                            if (step != lc::detail::step::solution) {
                              self.done      = true;
                              self.exhausted = step == lc::detail::step::exhausted;
                              break;
                            }
                            self.search.found();
                            const ref solution {new_int_list(self.search.values())};
                            if (PyList_Append(batch.get(), solution.get()) != 0) {
                              throw sb::error_already_set {};
                            }
                            if (stop_requested(model_of(self.owner.get()))) {
                              self.done = true;
                            }
                          }
                          return batch.release();
                        });
    }

    PyObject* enumeration_exhausted(enumeration_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the enumeration"};
                          return new_bool(self.exhausted).release();
                        });
    }

    PyObject* enumeration_stats(enumeration_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the enumeration"};
                          return new_stats(self.search.stats(), 1, model_of(self.owner.get()).interrupted.load(std::memory_order_acquire)).release();
                        });
    }
  } // namespace

  void register_csp(module& m)
  {
    m.type<model_box>("logical._logical.CspModel")
    .def<&model_int_var>("int_var", "int_var(lo, hi) -> int\nA new variable over [lo, hi]; its index.")
    .def<&model_int_values>("int_values", "int_values(values) -> int\nA new variable over the values; its index.")
    .def<&model_bool_var>("bool_var", "bool_var() -> int\nA new variable over {0, 1}; its index.")
    .def<&model_var_count>("var_count", "var_count() -> int\nThe number of variables.")
    .def<&model_constraint_count>("constraint_count", "constraint_count() -> int\nThe number of constraints.")
    .def<&model_domain>("domain", "domain(x) -> list[int]\nThe initial domain of x.")
    .def<&model_linear>("linear", "linear(how, vars, coefs, constant, rel, b)\nPosts Σ coefs·vars + constant rel 0 "
                        "(rel 0 <=, 1 ==, 2 !=): how 0 alone, 1 b <-> it, 2 b -> it.")
    .def<&model_all_different>("all_different", "all_different(vars, offsets, domain)\nvars[i] + offsets[i] pairwise "
                               "distinct (offsets None: 0), Régin's filtering if domain.")
    .def<&model_element>("element", "element(index, values, result)\nresult = values[index].")
    .def<&model_table>("table", "table(vars, tuples)\nThe variables' values form one of the tuples.")
    .def<&model_clause>("clause", "clause(positive, negative)\nOne positive variable is 1 or one negative one is 0.")
    .def<&model_extremum>("extremum", "extremum(kind, y, xs)\ny = min(xs) (kind 0) or max(xs) (kind 1).")
    .def<&model_abs>("abs", "abs(y, x)\ny = |x|.")
    .def<&model_times>("times", "times(z, x, y)\nz = x * y.")
    .def<&model_count>("count", "count(xs, value, n)\nn = the number of xs equal to value.")
    .def<&model_objective>("objective", "objective(vars, coefs, constant, maximize)\nThe objective to minimise or "
                           "maximise.")
    .def<&model_interrupt>("interrupt", "interrupt()\nStops the searches running on this model (between two runs or "
                           "two solutions).");
    m.type<enumeration_box>("logical._logical.CspEnumeration")
    .def_init<&make_enumeration>(sb::arg("model"), sb::arg("var_heuristic"), sb::arg("value_heuristic"),
                                 sb::arg("seed"), sb::arg("max_nodes"), sb::arg("max_fails"))
    .def<&enumeration_take>("take", "take(count) -> list[list[int]]\nThe next solutions, count at most.")
    .def<&enumeration_exhausted>("exhausted", "exhausted() -> bool\nWhether every solution was listed.")
    .def<&enumeration_stats>("stats", "stats() -> dict[str, int]\nWhat the search did so far.");
    m.def<&csp_solve>("csp_solve",
                      "csp_solve(model, var_heuristic, value_heuristic, seed, restarts, restart_scale, max_nodes, "
                      "max_fails) -> (status, values, objective, stats)",
                      sb::arg("model"), sb::arg("var_heuristic"), sb::arg("value_heuristic"), sb::arg("seed"),
                      sb::arg("restarts"), sb::arg("restart_scale"), sb::arg("max_nodes"), sb::arg("max_fails"));
    m.def<&new_model>("csp_model", "csp_model() -> CspModel\nA new, empty model.");
    m.def<&csp_propagate>("csp_propagate", "csp_propagate(model) -> list[list[int]] | None\nThe root domains.",
                          sb::arg("model"));
  }
} // namespace logical_binding

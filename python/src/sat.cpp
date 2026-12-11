// LogicAL: the Python extension module, its `sat` layer: the CDCL solver as a type (SatSolver), DIMACS input and
// output, the cardinality encodings, the formula generators and the RUP proof checker. Literals cross the boundary as
// DIMACS integers (variable v is v + 1, its negation -(v + 1)); logical.sat is the Python surface over them.
#include "binding.hpp"

#include <logical/sat/sat.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical_binding {

  namespace {

    namespace ls = logical::sat;

    // ----------------------------------------------------------------------------------------------------------------
    // Literals and clauses.
    // ----------------------------------------------------------------------------------------------------------------

    //! The literal a DIMACS integer names: nonzero, its magnitude at most `max_variables`; ValueError otherwise.
    ls::literal read_literal(PyObject* item)
    {
      bool            overflowed {false};
      const long long value      {read_integer(item, "a literal", &overflowed)};
      if (value == 0) {
        raise(PyExc_ValueError, "0 is not a literal: literals are nonzero DIMACS integers");
      }
      constexpr long long limit {ls::max_variables};
      if (overflowed || value > limit || value < -limit) {
        raise(PyExc_ValueError, "a literal's magnitude must be at most " + std::to_string(limit));
      }
      const long long magnitude {value < 0 ? -value : value};
      return ls::literal::make(static_cast<std::uint32_t>(magnitude - 1), value < 0);
    }

    //! The literals of `clause` (an iterable of DIMACS integers) into `out`, replacing its contents.
    void read_clause(PyObject                * clause,
                     std::vector<ls::literal>& out,
                     const char              * what = "a clause")
    {
      out.clear();
      for_each_item(clause, what, [&](PyObject* item) { out.push_back(read_literal(item)); });
    }

    //! The clauses of `clauses` (an iterable of iterables of DIMACS integers), every one read before any is used.
    std::vector<ls::clause> read_clauses(PyObject* clauses)
    {
      std::vector<ls::clause> out;
      for_each_item(clauses, "the clauses", [&](PyObject* clause) {
                      ls::clause literals;
                      read_clause(clause, literals);
                      out.push_back(std::move(literals));
                    });
      return out;
    }

    ref new_literal(ls::literal l)
    {
      return new_int(l.to_dimacs());
    }

    ref new_clause(const ls::clause& c)
    {
      return new_list(c, new_literal);
    }

    ref new_clauses(const std::vector<ls::clause>& clauses)
    {
      return new_list(clauses, new_clause);
    }

    //! The formula as Python sees it: `(num_vars, clauses)`.
    ref new_formula(const ls::cnf& formula)
    {
      return new_tuple(new_uint(formula.num_vars()), new_clauses(formula.clauses()));
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Cardinality encodings, written into a formula or a solver alike.
    // ----------------------------------------------------------------------------------------------------------------

    //! The encoding of "at most one" a Python caller names: 0 automatic, 1 pairwise, 2 sequential.
    ls::amo_encoding read_amo_encoding(PyObject* object)
    {
      switch (read_integer(object, "encoding")) {
        case 0: return ls::amo_encoding::automatic;
        case 1: return ls::amo_encoding::pairwise;
        case 2: return ls::amo_encoding::sequential;
        default: raise(PyExc_ValueError, "encoding must be 0 (automatic), 1 (pairwise) or 2 (sequential)");
      }
    }

    /*!
     * Adds to `sink` the constraint `kind` over `lits`: 0 at most one, 1 exactly one, 2 at most `bound`, 3 at least
     * `bound`, 4 exactly `bound`.
     */
    template <class Sink>
    void encode(Sink&                        sink,
                long long                    kind,
                std::span<const ls::literal> lits,
                std::size_t                  bound,
                ls::amo_encoding             encoding)
    {
      switch (kind) {
        case 0: ls::at_most_one(sink, lits, encoding); break;
        case 1: ls::exactly_one(sink, lits, encoding); break;
        case 2: ls::at_most_k(sink, lits, bound); break;
        case 3: ls::at_least_k(sink, lits, bound); break;
        case 4: ls::exactly_k(sink, lits, bound); break;
        default: raise(PyExc_ValueError, "kind must lie in [0, 4]");
      }
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The solver.
    // ----------------------------------------------------------------------------------------------------------------

    //! The answer of the last solve, as the Python object it reads as: True, False or None.
    enum class answer : std::uint8_t
    {
      none,
      satisfiable,
      unsatisfiable,
      unknown,
    };

    /*!
     * What a SatSolver holds: the solver, its last answer, and the flags that keep it to one thread's call at a time
     * (`busy`) and let another thread stop a search (`interrupted`).
     */
    struct sat_box
    {
      ls::solver               solver;
      bool                     proof       {false};
      answer                   last        {answer::none};
      std::uint64_t            solves      {0};
      std::vector<ls::literal> scratch;
      std::atomic<bool>        busy        {false};
      std::atomic<bool>        interrupted {false};

      sat_box(ls::solver s,
              bool       record_proof) : solver {std::move(s)}, proof {record_proof}
      {}

      // The flags do not move: a box moves only before it is shared (into its Python object).
      sat_box(sat_box&& other) noexcept
        : solver {std::move(other.solver)}, proof {other.proof}, last {other.last}, solves {other.solves}
      {}

      sat_box(const sat_box&)            = delete;
      sat_box& operator=(const sat_box&) = delete;
      sat_box& operator=(sat_box&&)      = delete;
      ~sat_box()                         = default;
    };

    /*!
     * The conflicts one solve runs between two looks at the outside world (Ctrl-C, `interrupt()`, the caller's
     * budget): each pause is a restart, which the solver makes every few hundred conflicts on its own anyway.
     */
    constexpr std::uint64_t conflicts_per_step {std::uint64_t {1} << 14U};

    /*!
     * Whether a solver of this size searches without the GIL. A formula of a few dozen variables can still be hard
     * (a pigeonhole formula), so the bar is low: a release costs microseconds, a hard search seconds.
     */
    bool releases_gil_solving(const ls::solver& s) noexcept
    {
      return std::size_t {s.num_vars()} + s.num_clauses() >= 256;
    }

    sat_box make_solver(bool          proof,
                        bool          luby,
                        std::uint32_t luby_unit,
                        double        variable_decay,
                        double        clause_decay)
    {
      return translated([&] {
                          ls::solver_options options;
                          options.restarts       = luby ? ls::restart_policy::luby : ls::restart_policy::glucose;
                          options.luby_unit      = luby_unit;
                          options.variable_decay = variable_decay;
                          options.clause_decay   = clause_decay;
                          options.record_proof   = proof;
                          return sat_box {ls::solver {options}, proof};
                        });
    }

    PyObject* solver_add_clause(sat_box&  self,
                                PyObject* clause)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          read_clause(clause, self.scratch);
                          return new_bool(self.solver.add_clause(self.scratch)).release();
                        });
    }

    PyObject* solver_add_clauses(sat_box&  self,
                                 PyObject* clauses)
    {
      return translated([&] {
                          const exclusive               lock {self.busy, "the solver"};
                          const std::vector<ls::clause> all {read_clauses(clauses)};
                          std::size_t                   literals {0};
                          for (const ls::clause& c : all) {
                            literals += c.size();
                          }
                          const bool ok {without_gil(releases_gil(literals), [&] {
                                                       for (const ls::clause& c : all) {
                                                         static_cast<void>(self.solver.add_clause(c));
                                                       }
                                                       return self.solver.okay();
                                                     })};
                          return new_bool(ok).release();
                        });
    }

    PyObject* solver_new_var(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          return new_int(static_cast<long long>(self.solver.new_var()) + 1).release();
                        });
    }

    PyObject* solver_cardinality(sat_box&  self,
                                 PyObject* kind,
                                 PyObject* lits,
                                 PyObject* bound,
                                 PyObject* encoding)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          read_clause(lits, self.scratch, "the literals");
                          const long long        which {read_integer(kind, "kind")};
                          const std::size_t      k {read_count(bound, "the bound", std::size_t {ls::max_variables})};
                          const ls::amo_encoding how {read_amo_encoding(encoding)};
                          encode(self.solver, which, self.scratch, k, how);
                          return new_bool(self.solver.okay()).release();
                        });
    }

    PyObject* solver_solve(sat_box&  self,
                           PyObject* assumptions,
                           PyObject* conflict_limit)
    {
      return translated([&] {
                          const exclusive          lock {self.busy, "the solver"};
                          std::vector<ls::literal> assumed;
                          read_clause(assumptions, assumed, "the assumptions");
                          std::uint64_t left {ls::unlimited};
                          if (conflict_limit != Py_None) {
                            left = read_count(conflict_limit, "conflict_limit", largest_count);
                          }
                          ++self.solves;
                          self.last = answer::unknown;
                          const bool release {releases_gil_solving(self.solver)};
                          ls::status status {ls::status::unknown};
                          while (true) {
                            const std::uint64_t step {left == ls::unlimited ? conflicts_per_step : std::min(left, conflicts_per_step)};
                            const std::uint64_t before {self.solver.stats().conflicts};
                            status    = without_gil(release, [&] { return self.solver.solve(assumed, step, &self.interrupted); });
                            if (status != ls::status::unknown) {
                              break;
                            }
                            if (left != ls::unlimited) {
                              const std::uint64_t spent {self.solver.stats().conflicts - before};
                              left = spent >= left ? 0 : left - spent;
                              if (left == 0) {
                                break;
                              }
                            }
                            if (self.interrupted.load(std::memory_order_acquire)) {
                              break;
                            }
                            if (PyErr_CheckSignals() != 0) {
                              throw sb::error_already_set {}; // Ctrl-C: the solver is back at its root, as after an unknown answer
                            }
                          }
                          switch (status) {
                            case ls::status::satisfiable: self.last   = answer::satisfiable; return new_bool(true).release();
                            case ls::status::unsatisfiable: self.last = answer::unsatisfiable; return new_bool(false).release();
                            default: return new_none().release();
                          }
                        });
    }

    PyObject* solver_interrupt(sat_box& self)
    {
      self.interrupted.store(true, std::memory_order_release);
      Py_RETURN_NONE;
    }

    PyObject* solver_clear_interrupt(sat_box& self)
    {
      self.interrupted.store(false, std::memory_order_release);
      Py_RETURN_NONE;
    }

    PyObject* solver_is_busy(sat_box& self)
    {
      return new_bool(self.busy.load(std::memory_order_acquire)).release();
    }

    PyObject* solver_status(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          switch (self.last) {
                            case answer::satisfiable: return new_bool(true).release();
                            case answer::unsatisfiable: return new_bool(false).release();
                            default: return new_none().release();
                          }
                        });
    }

    PyObject* solver_model(sat_box& self)
    {
      return translated([&] {
                          const exclusive          lock {self.busy, "the solver"};
                          const std::vector<bool>& model {self.solver.model()};
                          ref                      list {checked(PyList_New(static_cast<Py_ssize_t>(model.size())))};
                          for (std::size_t v {0}; v < model.size(); ++v) {
                            const long long number {static_cast<long long>(v) + 1};
                            PyList_SetItem(list.get(), static_cast<Py_ssize_t>(v), new_int(model[v] ? number : -number).release());
                          }
                          return list.release();
                        });
    }

    PyObject* solver_value(sat_box&  self,
                           PyObject* lit)
    {
      return translated([&] {
                          const exclusive   lock {self.busy, "the solver"};
                          const ls::literal l {read_literal(lit)};
                          if (l.var() >= self.solver.model().size()) {
                            return new_none().release();
                          }
                          return new_bool(self.solver.model_value(l)).release();
                        });
    }

    PyObject* solver_core(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          return new_clause(self.solver.core()).release();
                        });
    }

    PyObject* solver_proof(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          if (!self.proof) {
                            return new_none().release();
                          }
                          const std::string text {ls::to_drat(self.solver.proof())};
                          return checked(PyUnicode_FromStringAndSize(text.data(), static_cast<Py_ssize_t>(text.size()))).release();
                        });
    }

    PyObject* solver_stats(sat_box& self)
    {
      return translated([&] {
                          const exclusive        lock {self.busy, "the solver"};
                          const ls::statistics& s {self.solver.stats()};
                          ref                    dict {checked(PyDict_New())};
                          const auto             put = [&](const char* key, unsigned long long value) {
                                                         const ref number {new_uint(value)};
                                                         if (PyDict_SetItemString(dict.get(), key, number.get()) != 0) {
                                                           throw sb::error_already_set {};
                                                         }
                                                       };
                          put("solves", self.solves);
                          put("decisions", s.decisions);
                          put("random_decisions", s.random_decisions);
                          put("random_sequences", s.random_sequences);
                          put("propagations", s.propagations);
                          put("search_ticks", s.search_ticks);
                          put("conflicts", s.conflicts);
                          put("restarts", s.restarts);
                          put("blocked_restarts", s.blocked_restarts);
                          put("mode_switches", s.mode_switches);
                          put("rephases", s.rephases);
                          put("walks", s.walks);
                          put("walk_flips", s.walk_flips);
                          put("walk_warmup_props", s.walk_warmup_props);
                          put("reductions", s.reductions);
                          put("learnt_literals", s.learnt_literals);
                          put("minimised_literals", s.minimised_literals);
                          put("substituted_vars", s.substituted_vars);
                          put("gate_eliminated_vars", s.gate_eliminated_vars);
                          put("congruent_vars", s.congruent_vars);
                          put("congruence_gates", s.congruence_gates);
                          put("variables", self.solver.num_vars());
                          put("clauses", self.solver.num_clauses());
                          put("learnts", self.solver.num_learnts());
                          return dict.release();
                        });
    }

    PyObject* solver_num_vars(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          return new_uint(self.solver.num_vars()).release();
                        });
    }

    PyObject* solver_num_clauses(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          return new_uint(self.solver.num_clauses()).release();
                        });
    }

    PyObject* solver_okay(sat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the solver"};
                          return new_bool(self.solver.okay()).release();
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Weighted partial MaxSAT.
    // ----------------------------------------------------------------------------------------------------------------

    struct maxsat_box
    {
      ls::maxsat_solver solver;
      std::atomic<bool> busy        {false};
      std::atomic<bool> interrupted {false};

      explicit maxsat_box(ls::maxsat_solver s) : solver {std::move(s)}
      {}

      maxsat_box(maxsat_box&& other) noexcept : solver {std::move(other.solver)}
      {}

      maxsat_box(const maxsat_box&)            = delete;
      maxsat_box& operator=(const maxsat_box&) = delete;
      maxsat_box& operator=(maxsat_box&&)      = delete;
      ~maxsat_box()                            = default;
    };

    maxsat_box make_maxsat_solver(bool          stratification,
                                  bool          exhaustion,
                                  bool          am1,
                                  std::uint64_t am1_budget,
                                  std::size_t   trim,
                                  bool          minimisation,
                                  std::uint64_t minimise_budget)
    {
      ls::maxsat_options options;
      options.stratification  = stratification;
      options.exhaustion      = exhaustion;
      options.am1             = am1;
      options.am1_budget      = am1_budget;
      options.trim            = trim;
      options.minimisation    = minimisation;
      options.minimise_budget = minimise_budget;
      return maxsat_box {ls::maxsat_solver {options}};
    }

    PyObject* maxsat_add_hard(maxsat_box& self,
                              PyObject  * clause)
    {
      return translated([&] {
                          const exclusive        lock {self.busy, "the MaxSAT solver"};
                          std::vector<ls::literal> literals;
                          read_clause(clause, literals);
                          self.solver.add_hard(literals);
                          Py_RETURN_NONE;
                        });
    }

    PyObject* maxsat_add_soft(maxsat_box& self,
                              PyObject  * clause,
                              PyObject  * weight)
    {
      return translated([&] {
                          const exclusive        lock {self.busy, "the MaxSAT solver"};
                          std::vector<ls::literal> literals;
                          read_clause(clause, literals);
                          const std::uint64_t w {read_count(weight, "weight", std::numeric_limits<std::uint64_t>::max())};
                          self.solver.add_soft(literals, w);
                          Py_RETURN_NONE;
                        });
    }

    PyObject* maxsat_solve(maxsat_box& self,
                           PyObject  * conflict_limit)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the MaxSAT solver"};
                          std::uint64_t limit {ls::unlimited};
                          if (conflict_limit != Py_None) {
                            limit = read_count(conflict_limit, "conflict_limit", largest_count);
                          }
                          const ls::maxsat_status answer {without_gil(
                                                            self.solver.formula().num_vars() + self.solver.formula().num_clauses() >= 256,
                                                            [&] { return self.solver.solve(limit, &self.interrupted); })};
                          return new_uint(static_cast<unsigned long long>(answer)).release();
                        });
    }

    PyObject* maxsat_model(maxsat_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the MaxSAT solver"};
                          ref list {checked(PyList_New(static_cast<Py_ssize_t>(self.solver.model().size())))};
                          for (std::size_t v {0}; v < self.solver.model().size(); ++v) {
                            const long long lit {self.solver.model()[v] ? static_cast<long long>(v + 1)
                                                                        : -static_cast<long long>(v + 1)};
                            PyList_SetItem(list.get(), static_cast<Py_ssize_t>(v), new_int(lit).release());
                          }
                          return list.release();
                        });
    }

    PyObject* maxsat_cost(maxsat_box& self)
    {
      const exclusive lock {self.busy, "the MaxSAT solver"};
      return new_uint(self.solver.cost()).release();
    }

    PyObject* maxsat_lower_bound(maxsat_box& self)
    {
      const exclusive lock {self.busy, "the MaxSAT solver"};
      return new_uint(self.solver.lower_bound()).release();
    }

    PyObject* maxsat_stats(maxsat_box& self)
    {
      const exclusive              lock {self.busy, "the MaxSAT solver"};
      const ls::maxsat_statistics& s {self.solver.stats()};
      ref                          dict {checked(PyDict_New())};
      const auto                   put = [&](const char* key, unsigned long long value) {
                                           const ref number {new_uint(value)};
                                           if (PyDict_SetItemString(dict.get(), key, number.get()) != 0) {
                                             throw sb::error_already_set {};
                                           }
                                         };
      put("sat_calls", s.sat_calls);
      put("sat_conflicts", s.sat_conflicts);
      put("cores", s.cores);
      put("core_literals", s.core_literals);
      put("largest_core", s.largest_core);
      put("minimised_cores", s.minimised_cores);
      put("exhaustion_steps", s.exhaustion_steps);
      put("hardened", s.hardened);
      put("strata", s.strata);
      put("am1_constraints", s.am1_constraints);
      put("am1_literals", s.am1_literals);
      return dict.release();
    }

    PyObject* maxsat_interrupt(maxsat_box& self)
    {
      self.interrupted.store(true, std::memory_order_release);
      Py_RETURN_NONE;
    }

    PyObject* maxsat_clear_interrupt(maxsat_box& self)
    {
      self.interrupted.store(false, std::memory_order_release);
      Py_RETURN_NONE;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Formulas.
    // ----------------------------------------------------------------------------------------------------------------

    //! A variable count: at most `max_variables`.
    std::uint32_t read_variables(PyObject  * object,
                                 const char* what)
    {
      return static_cast<std::uint32_t>(read_count(object, what, std::size_t {ls::max_variables}));
    }

    PyObject* cardinality(PyObject* kind,
                          PyObject* lits,
                          PyObject* bound,
                          PyObject* top,
                          PyObject* encoding)
    {
      return translated([&] {
                          std::vector<ls::literal> literals;
                          read_clause(lits, literals, "the literals");
                          const long long        which {read_integer(kind, "kind")};
                          const std::size_t      k {read_count(bound, "the bound", std::size_t {ls::max_variables})};
                          const ls::amo_encoding how {read_amo_encoding(encoding)};
                          std::uint32_t          used {0};
                          for (const ls::literal l : literals) {
                            used = std::max(used, l.var() + 1);
                          }
                          const std::uint32_t first_free {top == Py_None ? used : read_variables(top, "top")};
                          if (first_free < used) {
                            raise(PyExc_ValueError, "top must be at least the largest variable of the literals");
                          }
                          ls::cnf formula {first_free};
                          encode(formula, which, literals, k, how);
                          return new_clauses(formula.clauses()).release();
                        });
    }

    PyObject* parse_dimacs(std::string_view text)
    {
      return translated([&] {
                          const ls::cnf formula {without_gil(releases_gil(text.size()), [&] { return ls::parse_dimacs(text); })};
                          return new_formula(formula).release();
                        });
    }

    PyObject* parse_wcnf(std::string_view text)
    {
      return translated([&] {
                          const ls::wcnf formula {without_gil(releases_gil(text.size()), [&] { return ls::parse_wcnf(text); })};
                          ref soft {checked(PyList_New(static_cast<Py_ssize_t>(formula.soft().size())))};
                          for (std::size_t i {0}; i < formula.soft().size(); ++i) {
                            const ls::soft_clause& c {formula.soft()[i]};
                            PyList_SetItem(soft.get(), static_cast<Py_ssize_t>(i),
                                           new_tuple(new_uint(c.weight), new_clause(c.literals)).release());
                          }
                          return new_tuple(new_uint(formula.num_vars()), new_clauses(formula.hard()), soft).release();
                        });
    }

    PyObject* to_dimacs(PyObject* clauses,
                        PyObject* num_vars)
    {
      return translated([&] {
                          ls::cnf formula {num_vars == Py_None ? 0U : read_variables(num_vars, "num_vars")};
                          for (const ls::clause& c : read_clauses(clauses)) {
                            formula.add_clause(c);
                          }
                          const std::string text {ls::to_dimacs(formula)};
                          return checked(PyUnicode_FromStringAndSize(text.data(), static_cast<Py_ssize_t>(text.size()))).release();
                        });
    }

    PyObject* to_wcnf(PyObject* num_vars,
                      PyObject* hard,
                      PyObject* soft)
    {
      return translated([&] {
                          ls::wcnf formula {read_variables(num_vars, "num_vars")};
                          for (const ls::clause& c : read_clauses(hard)) {
                            formula.add_hard(c);
                          }
                          for_each_item(soft, "the soft clauses", [&](PyObject* item) {
                                          if (!PyTuple_Check(item) || PyTuple_Size(item) != 2) {
                                            raise(PyExc_TypeError, "a soft clause must be a (weight, clause) tuple");
                                          }
                                          std::vector<ls::literal> clause;
                                          read_clause(PyTuple_GetItem(item, 1), clause);
                                          const std::uint64_t weight {read_count(
                                                                        PyTuple_GetItem(item, 0), "weight", std::numeric_limits<std::uint64_t>::max())};
                                          formula.add_soft(clause, weight);
                                        });
                          const std::string text {ls::to_wcnf(formula)};
                          return checked(PyUnicode_FromStringAndSize(text.data(), static_cast<Py_ssize_t>(text.size()))).release();
                        });
    }

    PyObject* pigeonhole(PyObject* pigeons,
                         PyObject* holes)
    {
      return translated([&] {
                          const std::uint32_t p {read_variables(pigeons, "pigeons")};
                          const std::uint32_t h {read_variables(holes, "holes")};
                          return new_formula(ls::pigeonhole(p, h)).release();
                        });
    }

    PyObject* random_k_cnf(PyObject    * variables,
                           PyObject    * clauses,
                           PyObject    * k,
                           std::uint64_t seed)
    {
      return translated([&] {
                          const std::uint32_t n {read_variables(variables, "variables")};
                          const std::uint32_t m {read_variables(clauses, "clauses")};
                          const std::uint32_t width {read_variables(k, "k")};
                          return new_formula(ls::random_k_cnf(n, m, width, seed)).release();
                        });
    }

    PyObject* check_rup_proof(PyObject* num_vars,
                              PyObject* clauses,
                              PyObject* steps)
    {
      return translated([&] {
                          ls::cnf formula {read_variables(num_vars, "num_vars")};
                          for (const ls::clause& c : read_clauses(clauses)) {
                            formula.add_clause(c);
                          }
                          std::vector<ls::proof_step> proof;
                          for_each_item(steps, "the proof", [&](PyObject* step) {
                                          if (!PyTuple_Check(step) || PyTuple_Size(step) != 2) {
                                            raise(PyExc_TypeError, "a proof step must be a (deletion, clause) tuple");
                                          }
                                          ls::proof_step parsed;
                                          parsed.deletion = sb::caster<bool>::from_python(PyTuple_GetItem(step, 0));
                                          read_clause(PyTuple_GetItem(step, 1), parsed.literals);
                                          proof.push_back(std::move(parsed));
                                        });
                          std::size_t size {0};
                          for (const ls::proof_step& step : proof) {
                            size += step.literals.size();
                          }
                          const bool valid {without_gil(releases_gil(size), [&] { return ls::check_rup_proof(formula, proof); })};
                          return new_bool(valid).release();
                        });
    }
  } // namespace

  void register_sat(module& m)
  {
    m.type<sat_box>("logical._logical.SatSolver")
    .def_init<&make_solver>(sb::arg("proof")          = false, sb::arg("luby") = false, sb::arg("luby_unit") = 100,
                            sb::arg("variable_decay") = 0.95, sb::arg("clause_decay") = 0.999)
    .def<&solver_add_clause>("add_clause", "add_clause(clause) -> bool\nAdds a clause of DIMACS literals; False once "
                             "the clauses are known unsatisfiable.")
    .def<&solver_add_clauses>("add_clauses", "add_clauses(clauses) -> bool\nAdds clauses, every one read before any "
                              "is added; False once the clauses are known unsatisfiable.")
    .def<&solver_new_var>("new_var", "new_var() -> int\nA fresh variable's DIMACS number.")
    .def<&solver_cardinality>("add_cardinality",
                              "add_cardinality(kind, lits, bound, encoding) -> bool\nAdds a cardinality constraint "
                              "(kind 0 at most one, 1 exactly one, 2 at most bound, 3 at least, 4 exactly), its "
                              "auxiliary variables created in the solver.")
    .def<&solver_solve>("solve", "solve(assumptions, conflict_limit) -> bool | None\nDecides the clauses under the "
                        "assumptions; None when the budget ran out or the search was interrupted.")
    .def<&solver_interrupt>("interrupt", "interrupt()\nStops a search running in another thread (solve returns None) "
                            "and every later one, until clear_interrupt().")
    .def<&solver_clear_interrupt>("clear_interrupt", "clear_interrupt()\nLets searches run again after interrupt().")
    .def<&solver_is_busy>("is_busy", "is_busy() -> bool\nWhether a solve is running in another thread.")
    .def<&solver_status>("status", "status() -> bool | None\nThe last solve's answer.")
    .def<&solver_model>("model", "model() -> list[int]\nThe last model, one signed literal per variable; empty unless "
                        "the last solve answered True.")
    .def<&solver_value>("value", "value(lit) -> bool | None\nThe literal's value in the last model.")
    .def<&solver_core>("core", "core() -> list[int]\nThe failed assumptions of the last unsatisfiable solve.")
    .def<&solver_proof>("proof", "proof() -> str | None\nThe DRAT proof recorded so far; None unless recorded.")
    .def<&solver_stats>("stats", "stats() -> dict[str, int]\nThe work counters.")
    .def<&solver_num_vars>("num_vars", "num_vars() -> int\nThe number of variables.")
    .def<&solver_num_clauses>("num_clauses", "num_clauses() -> int\nThe number of problem clauses held.")
    .def<&solver_okay>("okay", "okay() -> bool\nWhether the clauses may still be satisfiable.");

    m.type<maxsat_box>("logical._logical.MaxSatSolver")
    .def_init<&make_maxsat_solver>(sb::arg("stratification")  = true, sb::arg("exhaustion") = true,
                                   sb::arg("am1")             = true, sb::arg("am1_budget") = 10000000,
                                   sb::arg("trim")            = 5, sb::arg("minimisation") = true,
                                   sb::arg("minimise_budget") = 1000)
    .def<&maxsat_add_hard>("add_hard", "add_hard(clause)\nAdds a hard clause before solving.")
    .def<&maxsat_add_soft>("add_soft", "add_soft(clause, weight)\nAdds a soft clause before solving.")
    .def<&maxsat_solve>("solve", "solve(conflict_limit) -> int\nSolves; 0 optimal, 1 satisfiable, 2 unsatisfiable, "
                        "3 unknown.")
    .def<&maxsat_model>("model", "model() -> list[int]\nThe best model over original variables.")
    .def<&maxsat_cost>("cost", "cost() -> int\nThe best model's cost.")
    .def<&maxsat_lower_bound>("lower_bound", "lower_bound() -> int\nThe proved lower bound.")
    .def<&maxsat_stats>("stats", "stats() -> dict[str, int]\nThe MaxSAT work counters.")
    .def<&maxsat_interrupt>("interrupt", "interrupt()\nInterrupts a running solve.")
    .def<&maxsat_clear_interrupt>("clear_interrupt", "clear_interrupt()\nClears an interruption request.");

    m.def<&cardinality>("sat_cardinality",
                        "sat_cardinality(kind, lits, bound, top, encoding) -> list[list[int]]\nThe clauses of a "
                        "cardinality constraint, its auxiliary variables numbered from top + 1.",
                        sb::arg("kind"), sb::arg("lits"), sb::arg("bound"), sb::arg("top"), sb::arg("encoding"));
    m.def<&parse_dimacs>("sat_parse_dimacs", "sat_parse_dimacs(text) -> (int, list[list[int]])\nA DIMACS CNF text's "
                         "variable count and clauses.");
    m.def<&parse_wcnf>("sat_parse_wcnf", "sat_parse_wcnf(text) -> (int, list[list[int]], list[tuple[int, list[int]]])\n"
                       "A MaxSAT WCNF's variables, hard clauses and weighted soft clauses.");
    m.def<&to_dimacs>("sat_to_dimacs", "sat_to_dimacs(clauses, num_vars) -> str\nThe DIMACS CNF text of the clauses.",
                      sb::arg("clauses"), sb::arg("num_vars") = sb::none);
    m.def<&to_wcnf>("sat_to_wcnf", "sat_to_wcnf(num_vars, hard, soft) -> str\nWrites a MaxSAT WCNF.",
                    sb::arg("num_vars"), sb::arg("hard"), sb::arg("soft"));
    m.def<&pigeonhole>("sat_pigeonhole", "sat_pigeonhole(pigeons, holes) -> (int, list[list[int]])\nThe pigeonhole "
                       "formula.",
                       sb::arg("pigeons"), sb::arg("holes"));
    m.def<&random_k_cnf>("sat_random_k_cnf",
                         "sat_random_k_cnf(variables, clauses, k, seed) -> (int, list[list[int]])\nA uniform random "
                         "k-CNF.",
                         sb::arg("variables"), sb::arg("clauses"), sb::arg("k"), sb::arg("seed"));
    m.def<&check_rup_proof>("sat_check_rup_proof",
                            "sat_check_rup_proof(num_vars, clauses, steps) -> bool\nWhether the steps, (deletion, "
                            "clause) pairs, are a RUP refutation of the clauses.",
                            sb::arg("num_vars"), sb::arg("clauses"), sb::arg("steps"));
  }
} // namespace logical_binding

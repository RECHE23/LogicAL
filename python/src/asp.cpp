// LogicAL: the Python extension module, its `asp` layer: ASP-Core-2 parsing, grounding and answer-set solving, with
// Ctrl-C stopping long calls.
#include "binding.hpp"

#include <logical/asp/asp.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical_binding {

  namespace {

    namespace la = logical::asp;
    namespace ls = logical::sat;

    // --------------------------------------------------------------------------------------------------------------
    // The Python exception types of this layer, registered by logical.asp at import.
    // --------------------------------------------------------------------------------------------------------------

    struct asp_types
    {
      PyObject* parse_error     {nullptr}; // ParseError, a SyntaxError subclass
      PyObject* grounding_error {nullptr}; // GroundingError, a RuntimeError subclass
    };

    asp_types& types()
    {
      static asp_types registered;
      return registered;
    }

    PyObject* set_types(PyObject* parse_error,
                        PyObject* grounding_error)
    {
      return translated([&] {
                          for (PyObject* type : {parse_error, grounding_error}) {
                            if (PyType_Check(type) == 0) {
                              raise(PyExc_TypeError, "asp_set_types takes two types");
                            }
                          }
                          asp_types& t {types()};
                          for (PyObject** slot : {&t.parse_error, &t.grounding_error}) {
                            Py_XDECREF(*slot);
                          }
                          t.parse_error     = Py_NewRef(parse_error);
                          t.grounding_error = Py_NewRef(grounding_error);
                          Py_RETURN_NONE;
                        });
    }

    const asp_types& ready_types()
    {
      const asp_types& t {types()};
      if (t.parse_error == nullptr) {
        raise(PyExc_RuntimeError, "logical.asp has not registered its exception types");
      }
      return t;
    }

    /*!
     * Runs `body` with ASP parse errors raised as logical.asp.ParseError (a SyntaxError carrying line and column) and
     * grounding size errors as logical.asp.GroundingError.
     */
    template <class F>
    decltype(auto) asp_checked(F && body)
    {
      try {
        return std::forward<F>(body)();
      }
      catch (const la::parse_error& error) {
        const asp_types& t     {ready_types()};
        const ref        value {checked(Py_BuildValue("(s(zKKz))", error.what(), nullptr,
                                                      static_cast<unsigned long long>(error.line()),
                                                      static_cast<unsigned long long>(error.column()), nullptr))};
        const ref        instance {checked(PyObject_CallObject(t.parse_error, value.get()))};
        PyErr_SetObject(t.parse_error, instance.get());
        throw sb::error_already_set {};
      }
      catch (const std::length_error& refused) {
        const asp_types& t {ready_types()};
        raise(t.grounding_error, refused.what());
      }
    }

    //! A conflict budget: None or -1 means no limit.
    std::uint64_t read_conflict_budget(PyObject  * object,
                                       const char* what)
    {
      if (object == Py_None) {
        return ls::unlimited;
      }
      bool            overflowed {false};
      const long long value      {read_integer(object, what, &overflowed)};
      if (value == -1) {
        return ls::unlimited;
      }
      if (value < 0) {
        raise(PyExc_ValueError, std::string {what} + " must be non-negative, -1 or None");
      }
      if (overflowed || std::cmp_greater(value, largest_count)) {
        raise(PyExc_ValueError, std::string {what} + " is too large (at most " + std::to_string(largest_count) + ")");
      }
      return static_cast<std::uint64_t>(value);
    }

    //! The optimisation strategy a Python caller names: 0 linear, 1 core-guided.
    la::optimisation read_optimisation(PyObject* object)
    {
      switch (read_integer(object, "strategy")) {
        case 0: return la::optimisation::linear;
        case 1: return la::optimisation::core_guided;
        default: raise(PyExc_ValueError, "strategy must be 0 (linear) or 1 (core_guided)");
      }
    }

    struct asp_box
    {
      la::answer_set_solver solver;
      std::atomic<bool>     busy {false};

      explicit asp_box(la::answer_set_solver s) : solver {std::move(s)}
      {}

      asp_box(asp_box&& other) noexcept : solver {std::move(other.solver)}
      {}

      asp_box(const asp_box&)            = delete;
      asp_box& operator=(const asp_box&) = delete;
      asp_box& operator=(asp_box&&)      = delete;
      ~asp_box()                         = default;
    };

    PyObject* new_solver(std::string_view text,
                         PyObject       * max_size)
    {
      return translated([&] {
                          return asp_checked([&] {
                                               const std::uint64_t size_limit {
                                                 static_cast<std::uint64_t>(read_count(max_size, "max_size", largest_count))};
                                               const std::string source {text};
                                               la::answer_set_solver solver {interruptible(true, [&](logical::stop_flag stop) {
                                                                                             const la::program p {source};
                                                                                             la::grounding_options options;
                                                                                             options.max_size = size_limit;
                                                                                             options.stop     = stop;
                                                                                             return la::answer_set_solver {la::ground(p, options)};
                                                                                           })};
                                               return sb::class_wrap<asp_box>(asp_box {std::move(solver)});
                                             });
                        });
    }

    PyObject* solver_next(asp_box&  self,
                          PyObject* max_conflicts)
    {
      return translated([&] {
                          const exclusive   lock {self.busy, "the answer-set solver"};
                          const std::uint64_t budget {read_conflict_budget(max_conflicts, "max_conflicts")};
                          const ls::status answer {
                            asp_checked([&] {
                                          return interruptible(true, [&](logical::stop_flag stop) {
                                                                 return self.solver.next(stop, budget);
                                                               });
                                        })};
                          return new_uint(static_cast<unsigned long long>(answer)).release();
                        });
    }

    PyObject* solver_minimise(asp_box&  self,
                              PyObject* strategy,
                              PyObject* max_conflicts)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the answer-set solver"};
                          const la::optimisation how {read_optimisation(strategy)};
                          const std::uint64_t    budget {read_conflict_budget(max_conflicts, "max_conflicts")};
                          const ls::status answer {
                            asp_checked([&] {
                                          return interruptible(true, [&](logical::stop_flag stop) {
                                                                 return self.solver.minimise(stop, budget, how);
                                                               });
                                        })};
                          return new_uint(static_cast<unsigned long long>(answer)).release();
                        });
    }

    PyObject* solver_answer(asp_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the answer-set solver"};
                          return new_list(self.solver.answer(), [](const std::string& atom) {
                                            return checked(PyUnicode_FromStringAndSize(atom.data(), static_cast<Py_ssize_t>(atom.size())));
                                          })
                                 .release();
                        });
    }

    PyObject* solver_costs(asp_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the answer-set solver"};
                          return new_int_list(self.solver.costs()).release();
                        });
    }

    PyObject* solver_priorities(asp_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the answer-set solver"};
                          return new_int_list(self.solver.priorities()).release();
                        });
    }

    PyObject* solver_optimal(asp_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the answer-set solver"};
                          return new_bool(self.solver.optimal()).release();
                        });
    }

    PyObject* solver_stats(asp_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the answer-set solver"};
                          const la::answer_set_statistics& s  {self.solver.stats()};
                          const ls::statistics&          sat {self.solver.sat_statistics()};
                          return new_tuple(new_uint(s.answers), new_uint(s.models), new_uint(s.loop_nogoods),
                                           new_uint(s.cores), new_uint(sat.conflicts), new_uint(sat.decisions))
                                 .release();
                        });
    }
  } // namespace

  void register_asp(module& m)
  {
    m.def<&set_types>("asp_set_types", "asp_set_types(ParseError, GroundingError)\nThe Python exception types.",
                      sb::arg("parse_error"), sb::arg("grounding_error"));
    m.type<asp_box>("logical._logical.AnswerSetSolver")
    .def<&solver_next>("next", "next(max_conflicts) -> int\nFinds the next answer set: 0 satisfiable, 1 unsatisfiable, "
                       "2 unknown.")
    .def<&solver_minimise>("minimise", "minimise(strategy, max_conflicts) -> int\nOptimises once: strategy 0 linear, "
                           "1 core-guided; 0 satisfiable, 1 unsatisfiable, 2 unknown.")
    .def<&solver_answer>("answer", "answer() -> list[str]\nThe shown atoms of the current answer set.")
    .def<&solver_costs>("costs", "costs() -> list[int]\nThe current answer set's costs, highest priority first.")
    .def<&solver_priorities>("priorities", "priorities() -> list[int]\nThe objective priorities, highest first.")
    .def<&solver_optimal>("optimal", "optimal() -> bool\nWhether minimise proved the current answer set optimal.")
    .def<&solver_stats>("stats", "stats() -> tuple\n(answers, models, loop_nogoods, cores, conflicts, decisions).");

    m.def<&new_solver>("asp_solver", "asp_solver(text, max_size) -> AnswerSetSolver\nParses and grounds a program, "
                       "then builds its answer-set solver.",
                       sb::arg("text"), sb::arg("max_size") = (1ULL << 23U));
  }
} // namespace logical_binding

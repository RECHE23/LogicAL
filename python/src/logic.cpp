// LogicAL: the Python extension module, its `logic` layer: Prolog programs (LogicProgram) and their queries
// (LogicQuery, answers handed out a batch at a time), unification of terms read from text, stratified Datalog
// (Datalog) and propositional formulas (Formula). Terms cross the boundary as the Python objects logical.logic
// defines (Atom, Var, Term, int, list), which it registers here at import; every conversion is iterative, so a term of
// any depth converts without native recursion.
#include "binding.hpp"

#include <logical/logic/logic.hpp>

#include <algorithm>
#include <array>
#include <exception>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
// windows.h defines min and max as macros unless told not to; they would take std::numeric_limits<T>::max().
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#endif

namespace ll = logical::logic;

SCIFORGE_WRAPPED(ll::formula)

namespace logical_binding {

  namespace {

    // ----------------------------------------------------------------------------------------------------------------
    // The Python types of terms, registered by logical.logic at import (the import lock serialises it; read after).
    // ----------------------------------------------------------------------------------------------------------------

    struct term_types
    {
      PyObject* atom        {nullptr}; // Atom(name), a str subclass
      PyObject* variable    {nullptr}; // Var(name)
      PyObject* compound    {nullptr}; // Term(functor, args)
      PyObject* parse_error {nullptr}; // ParseError, a SyntaxError subclass
    };

    term_types& types()
    {
      static term_types registered;
      return registered;
    }

    PyObject* set_types(PyObject* atom,
                        PyObject* variable,
                        PyObject* compound,
                        PyObject* parse_error)
    {
      return translated([&] {
                          for (PyObject* type : {atom, variable, compound, parse_error}) {
                            if (PyType_Check(type) == 0) {
                              raise(PyExc_TypeError, "logic_set_types takes four types");
                            }
                          }
                          term_types& t {types()};
                          for (PyObject** slot : {&t.atom, &t.variable, &t.compound, &t.parse_error}) {
                            Py_XDECREF(*slot);
                          }
                          t.atom        = Py_NewRef(atom);
                          t.variable    = Py_NewRef(variable);
                          t.compound    = Py_NewRef(compound);
                          t.parse_error = Py_NewRef(parse_error);
                          Py_RETURN_NONE;
                        });
    }

    const term_types& ready_types()
    {
      const term_types& t {types()};
      if (t.atom == nullptr) {
        raise(PyExc_RuntimeError, "logical.logic has not registered its term types");
      }
      return t;
    }

    /*!
     * Runs `body` with the layer's parse_error raised as logical.logic.ParseError (a SyntaxError carrying the line and
     * the column) and its std::out_of_range, which can only name a limit here, as ValueError.
     */
    template <class F>
    decltype(auto) logic_checked(F && body)
    {
      try {
        return std::forward<F>(body)();
      }
      catch (const ll::parse_error& error) {
        const term_types& t     {ready_types()};
        const ref         value {checked(Py_BuildValue("(s(zKKz))", error.what(), nullptr,
                                                       static_cast<unsigned long long>(error.line()),
                                                       static_cast<unsigned long long>(error.column()), nullptr))};
        const ref         instance {checked(PyObject_CallObject(t.parse_error, value.get()))};
        PyErr_SetObject(t.parse_error, instance.get());
        throw sb::error_already_set {};
      }
      catch (const std::out_of_range& refused) {
        raise(PyExc_ValueError, refused.what());
      }
    }


    // ----------------------------------------------------------------------------------------------------------------
    // A stack for the reader. The layer's term reader recurses once per nesting level (a bracket, a prefix operator,
    // a link of a right-associative chain such as `a, b, c`), with no limit of its own: a deep enough text would
    // overflow the calling thread's stack. A level takes at least two characters and, measured, at most about 360
    // bytes of stack per character (933 per three-character `s(` level, 715 per `- `) in an optimised build: a text
    // read on a stack of 2 KiB per character, a margin for unoptimised and sanitised builds, cannot overflow it.
    // ----------------------------------------------------------------------------------------------------------------

    constexpr std::size_t stack_per_char {std::size_t {2048}};
    //! Texts this short are read on the calling thread: 256 KiB of stack at most, which any thread has.
    constexpr std::size_t inline_chars   {std::size_t {128}};
#if defined(_WIN32)
    constexpr std::size_t largest_stack  {std::size_t {3} << 30U};  // _beginthreadex takes an unsigned size
#else
    constexpr std::size_t largest_stack  {std::size_t {64} << 30U}; // reserved, committed only where touched
#endif

    /*!
     * Runs `body` (C++ alone: it touches no Python object) where a text of `length` characters can be read: on the
     * calling thread when short, else on a thread of its own whose stack is sized for it, the GIL released meanwhile
     * when the caller holds it (`holds_gil`). Its value or its exception is handed back.
     */
    template <class F>
    auto on_reader_stack(std::size_t length,
                         F&&         body,
                         bool        holds_gil = true) -> decltype(body())
    {
      if (length <= inline_chars) {
        return std::forward<F>(body)();
      }
      constexpr std::size_t granule {std::size_t {1} << 16U}; // a multiple of every page size
      if (length > (largest_stack - (std::size_t {1} << 20U)) / stack_per_char) {
        throw std::length_error("the text is too long to be read at once (" + std::to_string(length) + " characters)");
      }
      const std::size_t size {(((length * stack_per_char) + (std::size_t {1} << 20U) + granule - 1) / granule) * granule};
      using result_type = decltype(body());
      struct job
      {
        std::remove_reference_t<F>* body;
        std::optional<result_type>  result;
        std::exception_ptr          failure;

        void run() noexcept
        {
          try {
            result.emplace((*body)());
          }
          catch (...) {
            failure = std::current_exception();
          }
        }
      };
      job work {.body = &body, .result = std::nullopt, .failure = nullptr};
#if defined(_WIN32)
      const auto start = [](void* p) -> unsigned {
                           static_cast<job*>(p)->run();
                           return 0;
                         };
      const auto handle {_beginthreadex(nullptr, static_cast<unsigned>(size), start, &work,
                                        STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)};
      if (handle == 0) {
        throw std::bad_alloc {};
      }
      {
        const sb::scoped_gil_release unlocked {holds_gil};
        WaitForSingleObject(reinterpret_cast<HANDLE>(handle), INFINITE);
      }
      CloseHandle(reinterpret_cast<HANDLE>(handle));
#else
      void* memory {mmap(nullptr, size + granule, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                         -1, 0)};
      if (memory == MAP_FAILED) {
        throw std::bad_alloc {};
      }
      // A guard below the stack (it grows down): an overflow, which the sizing rules out, would fault, not corrupt.
      static_cast<void>(mprotect(memory, granule, PROT_NONE));
      pthread_attr_t attributes;
      pthread_attr_init(&attributes);
      pthread_attr_setstack(&attributes, static_cast<char*>(memory) + granule, size);
      const auto start = [](void* p) -> void* {
                           static_cast<job*>(p)->run();
                           return nullptr;
                         };
      pthread_t thread  {};
      const int created {pthread_create(&thread, &attributes, start, &work)};
      pthread_attr_destroy(&attributes);
      if (created == 0) {
        const sb::scoped_gil_release unlocked {holds_gil};
        pthread_join(thread, nullptr);
      }
      munmap(memory, size + granule);
      if (created != 0) {
        throw std::bad_alloc {};
      }
#endif
      if (work.failure) {
        std::rethrow_exception(work.failure);
      }
      return std::move(*work.result);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Terms to Python, iteratively.
    // ----------------------------------------------------------------------------------------------------------------

    ref call(PyObject * type,
             const ref& a)
    {
      return checked(PyObject_CallFunctionObjArgs(type, a.get(), nullptr));
    }

    ref new_str(std::string_view text)
    {
      return checked(PyUnicode_FromStringAndSize(text.data(), static_cast<Py_ssize_t>(text.size())));
    }

    //! The name a variable is shown by: its own, or `_G<id>` for an unnamed one.
    std::string variable_name(const ll::term_store& s,
                              ll::term_id           t)
    {
      const std::string_view name {s.name(t)};
      return name.empty() ? "_G" + std::to_string(t) : std::string {name};
    }

    /*!
     * The Python value of `t` (its variables resolved through `binds` when given): an int, an Atom, a Var, a list for
     * a proper list, a Term otherwise. Built post-order with an explicit stack.
     */
    ref to_python(const ll::term_store& s,
                  ll::term_id           root,
                  const ll::bindings  * binds = nullptr)
    {
      const term_types& t {ready_types()};
      const auto        deref = [&](ll::term_id x) {
                                  if (binds == nullptr) {
                                    return x;
                                  }
                                  while (s.is_variable(x) && binds->value(x) != ll::no_id) {
                                    x = binds->value(x);
                                  }
                                  return x;
                                };
      // An atom: `[]`, the empty list, as a Python list; any other as an Atom.
      const auto atom_value = [&](ll::term_id x) {
                                return s.symbol(x) == ll::term_store::nil_symbol ? checked(PyList_New(0)) : call(t.atom, new_str(s.name(x)));
                              };
      // A frame: the term, whether it is a proper list (elements gathered, then the list) and its children.
      struct frame
      {
        ll::term_id              term;
        std::vector<ll::term_id> children;
        bool                     list {false};
        std::size_t              next {0};
        std::vector<ref>         done;
      };
      const auto expand = [&](ll::term_id x) {
                            frame f {.term = x, .children = {}, .list = false, .next = 0, .done = {}};
                            if (s.is_compound(x)) {
                              // A proper list: '.'/2 cells ending in [].
                              ll::term_id              cursor {x};
                              std::vector<ll::term_id> elements;
                              std::size_t              steps  {0};
                              while (s.is_compound(cursor) && s.arity(cursor) == 2 && s.symbol(cursor) == ll::term_store::dot_symbol &&
                                     steps < (std::size_t {1} << 26U)) {
                                elements.push_back(s.arg(cursor, 0));
                                cursor = deref(s.arg(cursor, 1));
                                ++steps;
                              }
                              if (s.is_atom(cursor) && s.symbol(cursor) == ll::term_store::nil_symbol) {
                                f.list     = true;
                                f.children = std::move(elements);
                              }
                              else {
                                const auto args {s.args(x)};
                                f.children.assign(args.begin(), args.end());
                              }
                            }
                            return f;
                          };
      std::vector<frame> stack;
      stack.push_back(expand(deref(root)));
      ref result;
      while (!stack.empty()) {
        frame& top {stack.back()};
        if (top.next < top.children.size()) {
          const ll::term_id child {deref(top.children[top.next])};
          ++top.next;
          if (s.is_compound(child)) {
            stack.push_back(expand(child));
          }
          else {
            ref value;
            if (s.is_integer(child)) {
              value = new_int(s.value(child));
            }
            else if (s.is_atom(child)) {
              value = atom_value(child);
            }
            else {
              value = call(t.variable, new_str(variable_name(s, child)));
            }
            top.done.push_back(std::move(value));
          }
          continue;
        }
        ref               built;
        const ll::term_id x {top.term};
        if (s.is_integer(x)) {
          built = new_int(s.value(x));
        }
        else if (s.is_atom(x)) {
          built = atom_value(x);
        }
        else if (s.is_variable(x)) {
          built = call(t.variable, new_str(variable_name(s, x)));
        }
        else {
          ref list {checked(PyList_New(static_cast<Py_ssize_t>(top.done.size())))};
          for (std::size_t i {0}; i < top.done.size(); ++i) {
            PyList_SetItem(list.get(), static_cast<Py_ssize_t>(i), top.done[i].release());
          }
          if (top.list) {
            built = std::move(list);
          }
          else {
            const ref args {checked(PyList_AsTuple(list.get()))};
            built = checked(PyObject_CallFunctionObjArgs(t.compound, new_str(s.name(x)).get(), args.get(), nullptr));
          }
        }
        stack.pop_back();
        if (stack.empty()) {
          result = std::move(built);
        }
        else {
          stack.back().done.push_back(std::move(built));
        }
      }
      return result;
    }

    //! The Python value of a term written as text (an answer's value): parsed, then converted; the text itself when it
    //! does not read back (a cyclic term, written with `...`).
    ref text_to_python(std::string_view text)
    {
      ll::term_store scratch;
      ll::term_id    root {ll::no_id};
      try {
        root = on_reader_stack(text.size(), [&] { return ll::parse_term(scratch, text).term; });
      }
      catch (const ll::parse_error&) {
        return new_str(text);
      }
      return to_python(scratch, root);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Unification of terms read from text.
    // ----------------------------------------------------------------------------------------------------------------

    /*!
     * The most general unifier of the terms `a` and `b` (texts; a variable named in both is one variable): a dict
     * from each named variable of either to its value, or None when they do not unify.
     */
    PyObject* unify_text(std::string_view a,
                         std::string_view b,
                         bool             occurs_check)
    {
      return translated([&] {
                          return logic_checked([&] {
                                                 ll::term_store          store;
                                                 const ll::parsed_clause left {on_reader_stack(a.size(), [&] { return ll::parse_term(store, a); })};
                                                 const ll::parsed_clause right {on_reader_stack(b.size(), [&] { return ll::parse_term(store, b); })};
                                                 ll::bindings            binds;
                                                 // A name in both texts is one variable: bind the right's to the left's first.
                                                 for (const auto& [name, v] : right.variables) {
                                                   for (const auto& [other, u] : left.variables) {
                                                     if (name == other) {
                                                       static_cast<void>(ll::unify(store, binds, v, u, occurs_check));
                                                     }
                                                   }
                                                 }
                                                 if (!ll::unify(store, binds, left.term, right.term, occurs_check)) {
                                                   return new_none().release();
                                                 }
                                                 ref dict {checked(PyDict_New())};
                                                 for (const auto* vars : {&left.variables, &right.variables}) {
                                                   for (const auto& [name, v] : *vars) {
                                                     const ll::term_id value {ll::resolve(store, binds, v)};
                                                     const ref         key {new_str(name)};
                                                     if (PyDict_Contains(dict.get(), key.get()) == 0) {
                                                       const ref converted {to_python(store, value)};
                                                       if (PyDict_SetItem(dict.get(), key.get(), converted.get()) != 0) {
                                                         throw sb::error_already_set {};
                                                       }
                                                     }
                                                   }
                                                 }
                                                 return dict.release();
                                               });
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Prolog programs and their queries.
    // ----------------------------------------------------------------------------------------------------------------

    /*!
     * What a LogicProgram holds: the program, shared with the queries running on it (a consult while one runs
     * copies it first), the flag that keeps it to one change at a time, and the one that stops its queries.
     */
    struct program_box
    {
      std::shared_ptr<ll::program> program     {std::make_shared<ll::program>()};
      std::atomic<bool>            busy        {false};
      std::atomic<bool>            interrupted {false};

      program_box() = default;

      // The flags do not move: a box moves only before it is shared (into its Python object).
      program_box(program_box&& other) noexcept : program {std::move(other.program)}
      {}

      program_box(const program_box&)            = delete;
      program_box& operator=(const program_box&) = delete;
      program_box& operator=(program_box&&)      = delete;
      ~program_box()                             = default;
    };

    PyObject* new_program()
    {
      return sb::class_wrap<program_box>(program_box {});
    }

    PyObject* program_consult(program_box&     self,
                              std::string_view source)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the program"};
                          return logic_checked([&] {
                                                 // Copy on write: a query running on the program keeps the version it started with; a consult that fails
                                                 // leaves the program as it was.
                                                 auto updated {std::make_shared<ll::program>(*self.program)};
                                                 on_reader_stack(source.size(), [&] {
                                                                   updated->consult(source);
                                                                   return 0;
                                                                 });
                                                 self.program = std::move(updated);
                                                 Py_RETURN_NONE;
                                               });
                        });
    }

    PyObject* program_counts(program_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the program"};
                          return new_tuple(new_uint(self.program->clause_count()), new_uint(self.program->predicate_count()),
                                           new_uint(self.program->queries().size()))
                                 .release();
                        });
    }

    PyObject* program_query_text(program_box& self,
                                 PyObject   * index)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the program"};
                          const auto&     queries {self.program->queries()};
                          const auto      i {read_index(index, "query", queries.size())};
                          return new_str(self.program->store().to_string(queries[i].goal)).release();
                        });
    }

    PyObject* program_interrupt(program_box& self)
    {
      self.interrupted.store(true, std::memory_order_release);
      Py_RETURN_NONE;
    }

    PyObject* new_status(ll::sld_status s)
    {
      switch (s) {
        case ll::sld_status::running: return new_str("running").release();
        case ll::sld_status::exhausted: return new_str("exhausted").release();
        case ll::sld_status::solution_limit: return new_str("solution_limit").release();
        case ll::sld_status::inference_limit: return new_str("inference_limit").release();
        default: return new_str("error").release();
      }
    }

    /*!
     * The inferences of a query's first run. A query runs under a budget that grows fourfold, from this, up to the
     * caller's own: between two runs it looks at Ctrl-C and LogicProgram.interrupt(), and each run replays the answers
     * already given (Prolog's search is deterministic) before producing new ones. The reruns cost at most a third of
     * the last run again; a query done within this many inferences (a fraction of a second) runs once.
     */
    constexpr std::size_t first_run_inferences {std::size_t {1} << 18U};

    //! A query's search, kept between the batches of its answers.
    struct query_box
    {
      ref                           owner; // the LogicProgram, for its interrupt flag
      std::shared_ptr<ll::program>  program;
      std::string                   goal;
      ll::sld_options               options;
      std::size_t                   limit; // the caller's inference budget
      std::optional<ll::sld_engine> engine;
      std::size_t                   given       {0};
      std::size_t                   runs        {0};
      ll::sld_status                status      {ll::sld_status::running};
      std::string                   message;
      bool                          interrupted {false};
      std::atomic<bool>             busy        {false};

      query_box(PyObject                   * from,
                std::shared_ptr<ll::program> p,
                std::string                  g,
                const ll::sld_options&       o)
        : owner {Py_NewRef(from)}, program {std::move(p)}, goal {std::move(g)}, options {o}, limit {o.max_inferences}
      {}

      // The flag does not move: a box moves only before it is shared (into its Python object).
      query_box(query_box&& other) noexcept
        : owner {std::move(other.owner)}, program {std::move(other.program)}, goal {std::move(other.goal)},
          options {other.options}, limit {other.limit}, engine {std::move(other.engine)}, given {other.given},
          runs {other.runs}, status {other.status}, message {std::move(other.message)}, interrupted {other.interrupted}
      {}

      query_box(const query_box&)            = delete;
      query_box& operator=(const query_box&) = delete;
      query_box& operator=(query_box&&)      = delete;
      ~query_box()                           = default;

      //! A new run under `budget` inferences, the answers already given replayed.
      void start(std::size_t budget)
      {
        options.max_inferences = budget;
        on_reader_stack(goal.size(), [&] {
                          engine.emplace(*program, goal, options);
                          return 0;
                        });
        ++runs;
        without_gil(given > 0, [&] {
                      for (std::size_t i {0}; i < given; ++i) {
                        if (!engine->next()) {
                          break; // cannot happen: a larger budget replays every answer a smaller one gave
                        }
                      }
                    });
      }
    };

    program_box& program_of(PyObject* object)
    {
      return sb::class_unwrap<program_box>(object);
    }

    query_box make_query(PyObject       * program,
                         std::string_view goal,
                         PyObject       * max_inferences,
                         PyObject       * max_solutions,
                         bool             occurs_check)
    {
      return translated([&] {
                          program_box&    box {program_of(program)};
                          ll::sld_options options;
                          options.max_inferences = max_inferences == Py_None ? std::numeric_limits<std::size_t>::max()
                                                           : read_count(max_inferences, "max_inferences",
                                                                        std::numeric_limits<std::size_t>::max());
                          if (max_solutions != Py_None) {
                            options.max_solutions = read_count(max_solutions, "limit", std::numeric_limits<std::size_t>::max());
                          }
                          options.occurs_check = occurs_check;
                          std::shared_ptr<ll::program> snapshot;
                          {
                            const exclusive lock {box.busy, "the program"};
                            snapshot = box.program;
                          }
                          box.interrupted.store(false, std::memory_order_release);
                          query_box q {program, std::move(snapshot), std::string {goal}, options};
                          logic_checked([&] { q.start(std::min(q.limit, first_run_inferences)); });
                          return q;
                        });
    }

    //! The next `count` answers at most, each a dict from variable name to value: fewer when the query ends.
    PyObject* query_take(query_box& self,
                         PyObject * count)
    {
      return translated([&] {
                          const exclusive   lock {self.busy, "the query"};
                          const std::size_t wanted {read_count(count, "count", std::size_t {1} << 24U)};
                          ref               batch {checked(PyList_New(0))};
                          std::size_t       taken {0};
                          while (taken < wanted && self.status == ll::sld_status::running) {
                            std::optional<ll::sld_answer> answer {without_gil(true, [&] { return self.engine->next(); })};
                            if (answer) {
                              ref dict {checked(PyDict_New())};
                              for (const ll::sld_binding& b : answer->bindings) {
                                const ref value {text_to_python(b.value)};
                                if (PyDict_SetItemString(dict.get(), b.variable.c_str(), value.get()) != 0) {
                                  throw sb::error_already_set {};
                                }
                              }
                              if (PyList_Append(batch.get(), dict.get()) != 0) {
                                throw sb::error_already_set {};
                              }
                              ++self.given;
                              ++taken;
                              continue;
                            }
                            const ll::sld_status ended {self.engine->status()};
                            const std::size_t    budget {self.options.max_inferences};
                            if (ended == ll::sld_status::inference_limit && budget < self.limit) {
                              if (PyErr_CheckSignals() != 0) {
                                throw sb::error_already_set {};
                              }
                              if (program_of(self.owner.get()).interrupted.load(std::memory_order_acquire)) {
                                self.interrupted = true;
                                self.status      = ll::sld_status::inference_limit;
                                break;
                              }
                              const std::size_t next_budget {budget > self.limit / 4 ? self.limit : budget * 4};
                              self.start(next_budget);
                              continue;
                            }
                            self.status  = ended;
                            self.message = self.engine->message();
                          }
                          return batch.release();
                        });
    }

    PyObject* query_state(query_box& self)
    {
      return translated([&] {
                          const exclusive lock {self.busy, "the query"};
                          return new_tuple(ref {new_status(self.status)}, new_uint(self.engine->inferences()), new_str(self.message),
                                           new_uint(self.runs), new_bool(self.interrupted))
                                 .release();
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Datalog.
    // ----------------------------------------------------------------------------------------------------------------

    struct datalog_box
    {
      ll::datalog       program;
      std::atomic<bool> busy {false};

      datalog_box() = default;

      datalog_box(datalog_box&& other) noexcept : program {std::move(other.program)}
      {}

      datalog_box(const datalog_box&)            = delete;
      datalog_box& operator=(const datalog_box&) = delete;
      datalog_box& operator=(datalog_box&&)      = delete;
      ~datalog_box()                             = default;
    };

    PyObject* new_datalog()
    {
      return sb::class_wrap<datalog_box>(datalog_box {});
    }

    //! Runs `body(program)` under the Datalog program's lock, without the GIL, the layer's errors translated.
    template <class F>
    auto with_datalog(datalog_box& self,
                      F&&          body)
    {
      const exclusive lock {self.busy, "the Datalog program"};
      return logic_checked([&] { return without_gil(true, [&] { return std::forward<F>(body)(self.program); }); });
    }

    ref new_tuples(const std::vector<ll::datalog::tuple>& tuples)
    {
      return new_list(tuples, [](const ll::datalog::tuple& row) {
                        ref tuple {checked(PyTuple_New(static_cast<Py_ssize_t>(row.size())))};
                        for (std::size_t i {0}; i < row.size(); ++i) {
                          PyTuple_SetItem(tuple.get(), static_cast<Py_ssize_t>(i), text_to_python(row[i]).release());
                        }
                        return tuple;
                      });
    }

    PyObject* datalog_consult(datalog_box&     self,
                              std::string_view source)
    {
      return translated([&] {
                          // A consult that fails leaves the program as it was.
                          with_datalog(self, [&](ll::datalog& p) {
                                         ll::datalog updated {p};
                                         on_reader_stack(source.size(), [&] {
                                                           updated.consult(source);
                                                           return 0;
                                                         }, false);
                                         p = std::move(updated);
                                         return 0;
                                       });
                          Py_RETURN_NONE;
                        });
    }

    PyObject* datalog_query(datalog_box&     self,
                            std::string_view goal)
    {
      return translated([&] {
                          return new_tuples(with_datalog(self, [&](ll::datalog& p) {
                                                           return on_reader_stack(goal.size(), [&] { return p.query(goal); }, false);
                                                         }))
                                 .release();
                        });
    }

    PyObject* datalog_stored_query(datalog_box& self,
                                   PyObject   * index)
    {
      return translated([&] {
                          const std::size_t i {read_count(index, "index", std::numeric_limits<std::size_t>::max())};
                          return new_tuples(with_datalog(self, [&](ll::datalog& p) {
                                                           if (i >= p.query_count()) {
                                                             raise(PyExc_IndexError, "no such query");
                                                           }
                                                           return p.query(i);
                                                         }))
                                 .release();
                        });
    }

    PyObject* datalog_facts(datalog_box&     self,
                            std::string_view name,
                            PyObject       * arity)
    {
      return translated([&] {
                          const std::size_t k {read_count(arity, "arity", std::size_t {1} << 20U)};
                          return new_tuples(with_datalog(self, [&](ll::datalog& p) { return p.facts(name, k); })).release();
                        });
    }

    PyObject* datalog_counts(datalog_box& self)
    {
      return translated([&] {
                          const auto counts {with_datalog(self, [&](ll::datalog& p) {
                                                            return std::array<std::size_t, 3> {p.fact_count(), p.strata(), p.query_count()};
                                                          })};
                          return new_tuple(new_uint(counts[0]), new_uint(counts[1]), new_uint(counts[2])).release();
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Propositional formulas (immutable values).
    // ----------------------------------------------------------------------------------------------------------------

    ll::formula formula_parse(std::string_view text)
    {
      return translated([&] {
                          return logic_checked([&] { return on_reader_stack(text.size(), [&] { return ll::formula::parse(text); }); });
                        });
    }

    ll::formula formula_variable(std::string_view name)
    {
      return translated([&] { return ll::formula::variable(name); });
    }

    ll::formula formula_constant(bool value)
    {
      return translated([&] { return ll::formula::constant(value); });
    }

    //! `op` 0 ¬a (b ignored), 1 a ∧ b, 2 a ∨ b, 3 a ⊕ b, 4 a → b, 5 a ↔ b.
    ll::formula formula_combine(PyObject         * op,
                                const ll::formula& a,
                                const ll::formula& b)
    {
      return translated([&] {
                          switch (read_integer(op, "op")) {
                            case 0: return !a;
                            case 1: return a & b;
                            case 2: return a | b;
                            case 3: return a ^ b;
                            case 4: return implies(a, b);
                            case 5: return iff(a, b);
                            default: raise(PyExc_ValueError, "op must lie in [0, 5]");
                          }
                        });
    }

    PyObject* formula_text(const ll::formula& f)
    {
      return translated([&] { return new_str(f.to_string()).release(); });
    }

    PyObject* formula_variables(const ll::formula& f)
    {
      return translated([&] {
                          ref list {checked(PyList_New(static_cast<Py_ssize_t>(f.variable_count())))};
                          for (std::size_t i {0}; i < f.variable_count(); ++i) {
                            PyList_SetItem(list.get(), static_cast<Py_ssize_t>(i), new_str(f.variable_name(i)).release());
                          }
                          return list.release();
                        });
    }

    PyObject* formula_evaluate(const ll::formula& f,
                               PyObject         * assignment)
    {
      return translated([&] {
                          const std::vector<bool> values {
                            read_vector<bool>(assignment, "the assignment", [](PyObject* item) { return sb::caster<bool>::from_python(item); })};
                          if (values.size() != f.variable_count()) {
                            raise(PyExc_ValueError, "the assignment needs one value per variable");
                          }
                          return new_bool(f.evaluate(values)).release();
                        });
    }

    //! The truth table as an int: bit k is the value under the assignment giving variable i the bit i of k.
    PyObject* formula_truth_table(const ll::formula& f)
    {
      return translated([&] {
                          const logical::dynamic_bitset table {without_gil(f.variable_count() >= 12, [&] { return f.truth_table(); })};
                          std::string                   hex;
                          const std::size_t             digits {(table.size() + 3) / 4};
                          for (std::size_t d {digits}; d > 0; --d) {
                            unsigned nibble {0};
                            for (std::size_t b {0}; b < 4; ++b) {
                              const std::size_t bit {((d - 1) * 4) + b};
                              if (bit < table.size() && table.test(bit)) {
                                nibble |= 1U << b;
                              }
                            }
                            hex += "0123456789abcdef"[nibble];
                          }
                          return checked(PyLong_FromString(hex.c_str(), nullptr, 16)).release();
                        });
    }

    PyObject* formula_model_count(const ll::formula& f)
    {
      return translated([&] {
                          return new_uint(without_gil(f.variable_count() >= 12, [&] { return f.model_count(); })).release();
                        });
    }

    PyObject* formula_satisfiable(const ll::formula& f)
    {
      return translated([&] {
                          return new_bool(without_gil(f.variable_count() >= 12, [&] { return f.satisfiable(); })).release();
                        });
    }

    PyObject* formula_tautology(const ll::formula& f)
    {
      return translated([&] {
                          return new_bool(without_gil(f.variable_count() >= 12, [&] { return f.tautology(); })).release();
                        });
    }

    PyObject* formula_equivalent(const ll::formula& a,
                                 const ll::formula& b)
    {
      return translated([&] {
                          return new_bool(without_gil(a.variable_count() + b.variable_count() >= 12, [&] { return equivalent(a, b); }))
                                 .release();
                        });
    }

    ll::formula formula_nnf(const ll::formula& f)
    {
      return translated([&] { return f.nnf(); });
    }

    ll::formula formula_simplify(const ll::formula& f)
    {
      return translated([&] { return f.simplify(); });
    }

    PyObject* formula_size(const ll::formula& f)
    {
      return translated([&] { return new_uint(f.size()).release(); });
    }

    bool formula_identical(const ll::formula& a,
                           const ll::formula& b)
    {
      return a == b;
    }

    ref new_cnf(const ll::cnf& c)
    {
      return new_tuple(new_uint(c.variable_count),
                       new_list(c.clauses, [](const std::vector<std::int32_t>& clause) { return new_int_list(clause); }));
    }

    PyObject* formula_to_cnf(const ll::formula& f,
                             PyObject         * max_clauses)
    {
      return translated([&] {
                          const std::size_t limit {read_count(max_clauses, "max_clauses", std::numeric_limits<std::size_t>::max())};
                          return new_cnf(without_gil(f.size() >= 64, [&] { return f.to_cnf(limit); })).release();
                        });
    }

    PyObject* formula_tseitin(const ll::formula& f)
    {
      return translated([&] { return new_cnf(without_gil(f.size() >= 64, [&] { return f.tseitin(); })).release(); });
    }
  } // namespace

  void register_logic(module& m)
  {
    m.def<&set_types>("logic_set_types", "logic_set_types(Atom, Var, Term, ParseError)\nThe Python types of terms.",
                      sb::arg("atom"), sb::arg("var"), sb::arg("term"), sb::arg("parse_error"));
    m.def<&unify_text>("logic_unify", "logic_unify(a, b, occurs_check) -> dict | None\nThe most general unifier of two "
                       "terms read from text.",
                       sb::arg("a"), sb::arg("b"), sb::arg("occurs_check") = true);
    m.type<program_box>("logical._logical.LogicProgram")
    .def<&program_consult>("consult", "consult(text)\nAdds the clauses of a Prolog text, and records its queries.")
    .def<&program_counts>("counts", "counts() -> (clauses, predicates, queries)")
    .def<&program_query_text>("query_text", "query_text(i) -> str\nThe goal of a query read by consult.")
    .def<&program_interrupt>("interrupt", "interrupt()\nStops the queries running on this program.");
    m.def<&new_program>("logic_program", "logic_program() -> LogicProgram\nAn empty program.");
    m.type<query_box>("logical._logical.LogicQuery")
    .def_init<&make_query>(sb::arg("program"), sb::arg("goal"), sb::arg("max_inferences"), sb::arg("limit"),
                           sb::arg("occurs_check"))
    .def<&query_take>("take", "take(count) -> list[dict]\nThe next answers, count at most.")
    .def<&query_state>("state", "state() -> (status, inferences, message, runs, interrupted)");
    m.type<datalog_box>("logical._logical.Datalog")
    .def<&datalog_consult>("consult", "consult(text)\nAdds facts, rules and queries.")
    .def<&datalog_query>("query", "query(goal) -> list[tuple]\nThe answers, sorted.")
    .def<&datalog_stored_query>("stored_query", "stored_query(i) -> list[tuple]\nThe answers of a query read by "
                                "consult.")
    .def<&datalog_facts>("facts", "facts(name, arity) -> list[tuple]\nThe tuples of a relation in the model.")
    .def<&datalog_counts>("counts", "counts() -> (facts, strata, queries)");
    m.def<&new_datalog>("logic_datalog", "logic_datalog() -> Datalog\nAn empty Datalog program.");
    m.type<ll::formula>("logical._logical.Formula")
    .def_richcompare<&formula_identical>()
    .def<&formula_text>("text", "text() -> str")
    .def<&formula_variables>("variables", "variables() -> list[str]")
    .def<&formula_evaluate>("evaluate", "evaluate(values) -> bool\nOne value per variable, in order.")
    .def<&formula_truth_table>("truth_table", "truth_table() -> int\nBit k: the value under assignment k.")
    .def<&formula_model_count>("model_count", "model_count() -> int")
    .def<&formula_satisfiable>("satisfiable", "satisfiable() -> bool")
    .def<&formula_tautology>("tautology", "tautology() -> bool")
    .def<&formula_equivalent>("equivalent", "equivalent(other) -> bool")
    .def<&formula_nnf>("nnf", "nnf() -> Formula")
    .def<&formula_simplify>("simplify", "simplify() -> Formula")
    .def<&formula_size>("size", "size() -> int\nThe nodes of the DAG.")
    .def<&formula_to_cnf>("to_cnf", "to_cnf(max_clauses) -> (variables, clauses)")
    .def<&formula_tseitin>("tseitin", "tseitin() -> (variables, clauses)");
    m.def<&formula_parse>("logic_formula_parse", "logic_formula_parse(text) -> Formula");
    m.def<&formula_variable>("logic_formula_variable", "logic_formula_variable(name) -> Formula");
    m.def<&formula_constant>("logic_formula_constant", "logic_formula_constant(value) -> Formula");
    m.def<&formula_combine>("logic_formula_combine", "logic_formula_combine(op, a, b) -> Formula\nop 0 not a, 1 and, "
                            "2 or, 3 xor, 4 implies, 5 iff.");
  }
} // namespace logical_binding

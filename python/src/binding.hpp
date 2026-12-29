// LogicAL: the Python extension module (CPython Limited API, abi3), logical._logical. The helpers every unit shares,
// each `inline` or a template: the reading of Python arguments (integers, iterables), the building of results (lists,
// tuples), the translation of C++ exceptions into Python ones, the GIL policy and the guard that keeps a mutable
// object to one thread at a time. The layers are bound in sat.cpp, graph.cpp, sets.cpp, csp.cpp, logic.cpp and asp.cpp;
// the module and its registration in _logical.cpp.
#ifndef LOGICAL_PYTHON_BINDING_HPP
#define LOGICAL_PYTHON_BINDING_HPP

#define PY_SSIZE_T_CLEAN
// Py_LIMITED_API (0x030B0000, abi3) comes from setup.py, which leaves it out for a free-threaded CPython: its headers
// refuse the limited API, and that build is a wheel of its own.
#include <Python.h>

#include <sciforge/binding/class.hpp>
#include <sciforge/binding/convert.hpp>
#include <sciforge/binding/dispatch.hpp>
#include <sciforge/binding/error.hpp>
#include <sciforge/binding/gil.hpp>
#include <sciforge/binding/module.hpp>

#include <logical/core/stop.hpp>

#if !defined(_WIN32)
#include <pthread.h>
#endif

#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// The module error type (logical.error) is created by SCIFORGE_MODULE in _logical.cpp and reached through this
// fixed-name getter.
SCIFORGE_BINDING_ERROR_GETTER;

namespace logical_binding {

  namespace sb = sciforge::binding;

  //! The module builder every unit registers its functions and types with.
  using module = sb::module_builder<&sciforge_module_error>;

  void register_sat(module& m);
  void register_graph(module& m);
  void register_sets(module& m);
  void register_csp(module& m);
  void register_logic(module& m);
  void register_asp(module& m);

  // ------------------------------------------------------------------------------------------------------------------
  // Errors. No C++ exception crosses the C API: every entry point ends in set_python_error, which names the Python
  // exception of the in-flight C++ one.
  // ------------------------------------------------------------------------------------------------------------------

  //! A Python exception decided in C++: its type (a PyExc_* object) and its message.
  struct python_error : std::runtime_error
  {
    PyObject* type;

    python_error(PyObject         * kind,
                 const std::string& message) : std::runtime_error {message}, type {kind}
    {}
  };

  //! Throws the Python exception `type(message)`.
  [[noreturn]] inline void raise(PyObject         * type,
                                 const std::string& message)
  {
    throw python_error {type, message};
  }

  /*!
   * A C++ error message as a Python str: UTF-8 as it should be, a stray byte (a parser quoting one byte of a
   * multi-byte character) written `\xNN` rather than refused, so that the error raised is never a UnicodeDecodeError.
   * Null when even that fails (its error set).
   */
  inline PyObject* message_text(const char* message) noexcept
  {
    return PyUnicode_DecodeUTF8(message, static_cast<Py_ssize_t>(std::char_traits<char>::length(message)),
                                "backslashreplace");
  }

  /*!
   * The library's exceptions beside logical.error (norm Q6): for each built-in type the library raises, the class of
   * logical/_errors.py that is both a logical.error and that type, registered by set_error_types when logical imports.
   * Empty until then, when the built-in type is raised as it is.
   */
  struct error_type
  {
    PyObject*              builtin;
    std::atomic<PyObject*> library {nullptr};
  };

  inline std::array<error_type, 6>& error_types() noexcept
  {
    static std::array<error_type, 6> types {{{PyExc_ValueError}, {PyExc_TypeError}, {PyExc_IndexError},
      {PyExc_KeyError}, {PyExc_OverflowError}, {PyExc_RuntimeError}}};
    return types;
  }

  //! The library's class for the built-in exception `type`, or `type` itself (MemoryError, a class of the library).
  inline PyObject* library_type(PyObject* type) noexcept
  {
    for (const error_type& t : error_types()) {
      if (t.builtin == type) {
        PyObject* library {t.library.load(std::memory_order_acquire)};
        return library != nullptr ? library : type;
      }
    }
    return type;
  }

  //! Sets the Python error `type(message)`, the message decoded by message_text, `type` read through library_type.
  inline void set_error(PyObject  * type,
                        const char* message) noexcept
  {
    PyObject* text {message_text(message)};
    if (text != nullptr) {
      PyErr_SetObject(library_type(type), text);
      Py_DECREF(text);
    }
  }

  /*!
   * Sets the Python error of the in-flight C++ exception: a python_error as itself, a cast_error as TypeError,
   * bad_alloc as MemoryError, invalid_argument and length_error (a size past a limit) as ValueError, out_of_range as
   * IndexError, overflow_error as OverflowError, an error already set as it stands, anything else as logical.error.
   * Each built-in type but MemoryError is raised as the library's class of it (library_type), a logical.error too.
   * Called from a handler only.
   */
  inline void set_python_error()
  {
    try {
      throw;
    }
    catch (const sb::error_already_set&) {
      // The Python error stands.
    }
    catch (const python_error& raised) {
      set_error(raised.type, raised.what());
    }
    catch (const sb::cast_error& refused) {
      set_error(PyExc_TypeError, refused.what());
    }
    catch (const std::bad_alloc&) {
      PyErr_NoMemory();
    }
    catch (const std::invalid_argument& refused) {
      set_error(PyExc_ValueError, refused.what());
    }
    catch (const std::length_error& refused) {
      set_error(PyExc_ValueError, refused.what());
    }
    catch (const std::out_of_range& refused) {
      set_error(PyExc_IndexError, refused.what());
    }
    catch (const std::overflow_error& refused) {
      set_error(PyExc_OverflowError, refused.what());
    }
    catch (...) {
      sb::set_cpp_error(sciforge_module_error());
    }
  }

  /*!
   * Runs `body` and returns its value; a C++ exception becomes its Python error (set_python_error) and leaves as
   * error_already_set, which the substrate's dispatch passes through untouched. The functions bound by `def` wrap their
   * bodies in it, so that their errors carry the Python types above rather than the substrate's default.
   */
  template <class F>
  decltype(auto) translated(F && body)
  {
    try {
      return std::forward<F>(body)();
    }
    catch (const sb::error_already_set&) {
      throw;
    }
    catch (...) {
      set_python_error();
      throw sb::error_already_set {};
    }
  }

  /*!
   * Runs `body` with every std::out_of_range it throws read as an overflow: for the algorithms whose arguments were
   * checked beforehand, where that exception can only mean a sum past `std::int64_t`.
   */
  template <class F>
  decltype(auto) overflow_checked(F && body)
  {
    try {
      return std::forward<F>(body)();
    }
    catch (const std::out_of_range& overflow) {
      raise(PyExc_OverflowError, overflow.what());
    }
  }

  // ------------------------------------------------------------------------------------------------------------------
  // References.
  // ------------------------------------------------------------------------------------------------------------------

  //! An owned (strong) reference, released when it goes out of scope.
  class ref
  {
  public:

    ref() noexcept = default;

    explicit ref(PyObject* owned) noexcept : object_ {owned}
    {}

    ref(const ref&)            = delete;
    ref& operator=(const ref&) = delete;

    ref(ref&& other) noexcept : object_ {std::exchange(other.object_, nullptr)}
    {}

    ref& operator=(ref&& other) noexcept
    {
      if (this != &other) {
        Py_XDECREF(object_);
        object_ = std::exchange(other.object_, nullptr);
      }
      return *this;
    }

    ~ref()
    {
      Py_XDECREF(object_);
    }

    [[nodiscard]] PyObject* get() const noexcept
    {
      return object_;
    }

    //! Hands the reference over to the caller.
    [[nodiscard]] PyObject* release() noexcept
    {
      return std::exchange(object_, nullptr);
    }

    explicit operator bool() const noexcept { return object_ != nullptr; }

  private:

    PyObject* object_ {nullptr};
  };

  //! `object` as an owned reference; a null one (a failed Python call, its error set) throws error_already_set.
  inline ref checked(PyObject* object)
  {
    if (object == nullptr) {
      throw sb::error_already_set {};
    }
    return ref {object};
  }

  // ------------------------------------------------------------------------------------------------------------------
  // Reading arguments.
  // ------------------------------------------------------------------------------------------------------------------

  /*!
   * Calls `visit(item)` for each item of `iterable` (a borrowed reference, alive during the call), through the
   * iterator protocol: any iterable is taken, and a list another thread changes meanwhile is read safely.
   */
  template <class F>
  void for_each_item(PyObject  * iterable,
                     const char* what,
                     F&&         visit)
  {
    ref iterator {PyObject_GetIter(iterable)};
    if (!iterator) {
      if (PyErr_ExceptionMatches(PyExc_TypeError) != 0) {
        PyErr_Clear();
        raise(PyExc_TypeError, std::string {what} + " must be iterable, got " + sb::py_type_name(iterable));
      }
      throw sb::error_already_set {};
    }
    while (true) {
      ref item {PyIter_Next(iterator.get())};
      if (!item) {
        if (PyErr_Occurred() != nullptr) {
          throw sb::error_already_set {};
        }
        return;
      }
      visit(item.get());
    }
  }

  /*!
   * The integer `object` names: an int, or an object with `__index__` (a NumPy integer), but not a bool. A value past
   * `long long` saturates to its bound, which every caller's range check then refuses with its own message;
   * `overflowed`, when given, tells a saturated value from the bound itself.
   */
  inline long long read_integer(PyObject  * object,
                                const char* what,
                                bool      * overflowed = nullptr)
  {
    if (PyBool_Check(object)) {
      raise(PyExc_TypeError, std::string {what} + " must be an int, got bool");
    }
    ref       index;
    PyObject* number {object};
    if (!PyLong_Check(object)) {
      index = ref {PyNumber_Index(object)};
      if (!index) {
        if (PyErr_ExceptionMatches(PyExc_TypeError) != 0) {
          PyErr_Clear();
          raise(PyExc_TypeError, std::string {what} + " must be an int, got " + sb::py_type_name(object));
        }
        throw sb::error_already_set {};
      }
      number = index.get();
    }
    int             overflow {0};
    const long long value    {PyLong_AsLongLongAndOverflow(number, &overflow)};
    if (overflow != 0) {
      if (overflowed != nullptr) {
        *overflowed = true;
      }
      return overflow > 0 ? LLONG_MAX : LLONG_MIN;
    }
    if (value == -1 && PyErr_Occurred() != nullptr) {
      throw sb::error_already_set {};
    }
    return value;
  }

  //! A count or a size: a non-negative integer up to `limit`; ValueError otherwise.
  inline std::size_t read_count(PyObject  * object,
                                const char* what,
                                std::size_t limit)
  {
    bool            overflowed {false};
    const long long value      {read_integer(object, what, &overflowed)};
    if (value < 0) {
      raise(PyExc_ValueError, std::string {what} + " must be non-negative, got " + std::to_string(value));
    }
    if (overflowed || std::cmp_greater(value, limit)) {
      raise(PyExc_ValueError, std::string {what} + " is too large (at most " + std::to_string(limit) + ")");
    }
    return static_cast<std::size_t>(value);
  }

  //! An index below `count` (a vertex, an element): IndexError otherwise, negative indices included.
  inline std::uint32_t read_index(PyObject  * object,
                                  const char* what,
                                  std::size_t count)
  {
    const long long value {read_integer(object, what)};
    if (value < 0 || std::cmp_greater_equal(value, count)) {
      raise(PyExc_IndexError, std::string {what} + " " + std::to_string(value) + " is out of range (there are " +
            std::to_string(count) + ")");
    }
    return static_cast<std::uint32_t>(value);
  }

  //! A signed 64-bit integer (a weight): OverflowError past its range.
  inline std::int64_t read_int64(PyObject  * object,
                                 const char* what)
  {
    bool            overflowed {false};
    const long long value      {read_integer(object, what, &overflowed)};
    if (overflowed) {
      raise(PyExc_OverflowError, std::string {what} + " does not fit a signed 64-bit integer");
    }
    return static_cast<std::int64_t>(value);
  }

  //! Every item of `iterable` read by `read(item)`, in order.
  template <class T, class Read>
  std::vector<T> read_vector(PyObject  * iterable,
                             const char* what,
                             Read&&      read)
  {
    std::vector<T> out;
    for_each_item(iterable, what, [&](PyObject* item) { out.push_back(read(item)); });
    return out;
  }

  // ------------------------------------------------------------------------------------------------------------------
  // Building results.
  // ------------------------------------------------------------------------------------------------------------------

  inline ref new_int(long long value)
  {
    return checked(PyLong_FromLongLong(value));
  }

  inline ref new_uint(unsigned long long value)
  {
    return checked(PyLong_FromUnsignedLongLong(value));
  }

  inline ref new_bool(bool value)
  {
    return ref {PyBool_FromLong(value ? 1 : 0)};
  }

  inline ref new_none()
  {
    return ref {Py_NewRef(Py_None)};
  }

  //! A list of `convert(x)` (each an owned ref) for the items x of `items`.
  template <class Range, class Convert>
  ref new_list(const Range& items,
               Convert&&    convert)
  {
    ref        list {checked(PyList_New(static_cast<Py_ssize_t>(std::size(items))))};
    Py_ssize_t i    {0};
    for (const auto& item : items) {
      ref element {convert(item)};
      PyList_SetItem(list.get(), i, element.release()); // steals the element
      ++i;
    }
    return list;
  }

  //! A list of Python ints.
  template <class Range>
  ref new_int_list(const Range& items)
  {
    return new_list(items, [](auto value) { return new_int(static_cast<long long>(value)); });
  }

  //! A list of Python ints, `absent` (`no_vertex`, say) read as -1.
  template <class Range, class T>
  ref new_index_list(const Range& items,
                     T            absent)
  {
    return new_list(items, [absent](auto value) { return new_int(value == absent ? -1 : static_cast<long long>(value)); });
  }

  //! The tuple of the given owned references.
  template <class ... Refs>
  ref new_tuple(const Refs&... items)
  {
    return checked(PyTuple_Pack(static_cast<Py_ssize_t>(sizeof...(Refs)), items.get()...));
  }

  // ------------------------------------------------------------------------------------------------------------------
  // Threads.
  // ------------------------------------------------------------------------------------------------------------------

  /*!
   * Whether a computation of `work` units (vertices plus arcs, clauses plus variables, elements…) releases the GIL. A
   * release and the reacquisition cost a few microseconds and, when another thread holds the GIL, up to the switch
   * interval: below a few thousand units the computation is faster than that, and keeps it.
   */
  inline bool releases_gil(std::size_t work) noexcept
  {
    return work >= std::size_t {4096};
  }

  //! The largest count a budget, a limit or a scale takes from Python: a C++ int64's largest, or a 32-bit size_t's where
  //! that is smaller (a 32-bit Windows wheel).
  inline constexpr std::size_t largest_count {
    static_cast<std::size_t>(std::min<std::uint64_t>(LLONG_MAX, std::numeric_limits<std::size_t>::max()))};

  //! Runs `body` without the GIL when `release` holds (restored on every exit, a throw included).
  template <class F>
  decltype(auto) without_gil(bool release, F && body)
  {
    const sb::scoped_gil_release unlocked {release};
    return std::forward<F>(body)();
  }

  /*!
   * A thread running `body` on a stack of `stack_size` bytes: a POSIX thread's default is 128 KiB on musl and 512 KiB on
   * macOS, below the 1 MiB the tests run in (`make test-small-stack`). On Windows a std::thread, whose stack is the
   * executable's (2 MB for python.exe).
   */
  class worker_thread
  {
  public:

    static constexpr std::size_t stack_size {std::size_t {8} << 20U}; // reserved, committed as used

    explicit worker_thread(std::function<void()> body) : body_ {std::move(body)}
    {
#if defined(_WIN32)
      thread_ = std::thread {body_};
#else
      pthread_attr_t attributes;
      int            error {pthread_attr_init(&attributes)};
      if (error == 0) {
        error = pthread_attr_setstacksize(&attributes, stack_size);
        if (error == 0) {
          error = pthread_create(&thread_, &attributes, &run, this);
        }
        static_cast<void>(pthread_attr_destroy(&attributes));
      }
      if (error != 0) {
        throw std::system_error {error, std::generic_category(), "cannot start a thread"};
      }
#endif
    }

    worker_thread(const worker_thread&)            = delete;
    worker_thread& operator=(const worker_thread&) = delete;
    worker_thread(worker_thread&&)                 = delete;
    worker_thread& operator=(worker_thread&&)      = delete;

    ~worker_thread()
    {
#if defined(_WIN32)
      thread_.join();
#else
      static_cast<void>(pthread_join(thread_, nullptr));
#endif
    }

  private:

#if !defined(_WIN32)
    static void* run(void* self)
    {
      static_cast<worker_thread*>(self)->body_();
      return nullptr;
    }

#endif

    std::function<void()> body_;
#if defined(_WIN32)
    std::thread thread_;
#else
    pthread_t thread_ {};
#endif
  };

  /*!
   * Runs `body(stop)` (C++ alone: it touches no Python object) so that Ctrl-C stops it. When `release` holds, on a
   * thread of its own (a `worker_thread`), while this one, the GIL released, wakes every `interval` to look for a
   * signal: one sets the stop flag, `body` returns early, and the signal's exception (KeyboardInterrupt) is raised. An
   * `external` flag set (an `interrupt()` from another thread) stops `body` too, without an exception. Else here, with
   * `external` alone. For a search that cannot resume, unlike those run in slices.
   */
  template <class F>
  auto interruptible(bool                     release,
                     F&&                      body,
                     const std::atomic<bool>* external = nullptr) -> decltype(body(logical::stop_flag
  {
  }))
  {
    if (!release) {
      return std::forward<F>(body)(external);
    }
    using result_type = decltype(body(logical::stop_flag {}));
    constexpr std::chrono::milliseconds interval {10};
    std::atomic<bool>                   stop     {external != nullptr && external->load(std::memory_order_acquire)};
    std::optional<result_type>          result;
    std::exception_ptr                  failure;
    std::mutex                          guard;
    std::condition_variable             finished;
    bool                                done        {false};
    bool                                interrupted {false};
    {
      const worker_thread worker {[&] {
                                    try {
                                      result.emplace(body(&stop));
                                    }
                                    catch (...) {
                                      failure = std::current_exception();
                                    }
                                    const std::lock_guard<std::mutex> lock {guard};
                                    done = true;
                                    finished.notify_one();
                                  }};
      bool over {false};
      while (!over) {
        {
          const sb::scoped_gil_release unlocked {true};
          std::unique_lock<std::mutex> lock     {guard};
          over = finished.wait_for(lock, interval, [&] { return done; });
        }
        if (over) {
          break;
        }
        if (external != nullptr && external->load(std::memory_order_acquire)) {
          stop.store(true, std::memory_order_relaxed);
        }
        if (!interrupted && PyErr_CheckSignals() != 0) {
          interrupted = true; // the exception is set; the body stops at its next look at the flag
          stop.store(true, std::memory_order_relaxed);
        }
      }
    } // joined
    if (interrupted) {
      throw sb::error_already_set {};
    }
    if (failure) {
      std::rethrow_exception(failure);
    }
    return std::move(*result);
  }

  /*!
   * Keeps a mutable object (a solver, an enumerator) to one call at a time: the GIL does not, once released around a
   * long call, nor does a free-threaded CPython. A second call while one runs raises RuntimeError instead of racing.
   */
  class exclusive
  {
  public:

    exclusive(std::atomic<bool>& busy,
              const char       * what) : busy_ {busy}
    {
      if (busy_.exchange(true, std::memory_order_acquire)) {
        raise(PyExc_RuntimeError, std::string {what} + " is in use by another thread");
      }
    }

    exclusive(const exclusive&)            = delete;
    exclusive& operator=(const exclusive&) = delete;
    exclusive(exclusive&&)                 = delete;
    exclusive& operator=(exclusive&&)      = delete;

    ~exclusive()
    {
      busy_.store(false, std::memory_order_release);
    }

  private:

    std::atomic<bool>& busy_;
  };

  /*!
   * Holds the same flag as `exclusive` for a short critical section, a snapshot: a second caller waits for the holder
   * instead of raising, so threads sharing a model or a program never fail one another. It waits without the GIL, so
   * a holder that needs the GIL to finish always gets it.
   */
  class brief
  {
  public:

    explicit brief(std::atomic<bool>& busy) : busy_ {busy}
    {
      if (busy_.exchange(true, std::memory_order_acquire)) {
        PyThreadState* const state {PyEval_SaveThread()};
        while (busy_.load(std::memory_order_relaxed) || busy_.exchange(true, std::memory_order_acquire)) {
          std::this_thread::yield(); // read, and try the exchange only once free: no cache-line ping-pong
        }
        PyEval_RestoreThread(state);
      }
    }

    brief(const brief&)            = delete;
    brief& operator=(const brief&) = delete;
    brief(brief&&)                 = delete;
    brief& operator=(brief&&)      = delete;

    ~brief()
    {
      busy_.store(false, std::memory_order_release);
    }

  private:

    std::atomic<bool>& busy_;
  };
} // namespace logical_binding

#endif // LOGICAL_PYTHON_BINDING_HPP

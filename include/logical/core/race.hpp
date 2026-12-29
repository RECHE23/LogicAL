/*!
 * \file race.hpp
 * \brief Runs several searches of the same question on as many threads, the first definite answer stopping the
 *        others: the engine of the parallel portfolios.
 *
 *        Its one key idea: each search already polls a stop flag (`stop_flag`), so a race needs no cooperation beyond
 *        it — one shared flag, raised by the first answer, by a failure or by the caller's own flag. This header and
 *        the portfolios built on it (`sat/portfolio.hpp`, `asp/portfolio.hpp`, `csp/portfolio.hpp`) are the library's
 *        run-time-only part:
 *        threads cannot run in a constant expression. No umbrella header of `core` includes it.
 */
#ifndef LOGICAL_CORE_RACE_HPP
#define LOGICAL_CORE_RACE_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "stop.hpp"

namespace logical {

  //! \brief The outcome of a `race`.
  struct race_result
  {
    bool        answered {false}; //!< Whether some entrant answered.
    std::size_t winner   {0};     //!< The first entrant to answer (0 when none did).
  };

  namespace detail {
    // Starts entrant k's thread, running `run(k)`, into `threads`.
    using thread_start = std::function<void (std::vector<std::thread>&, const std::function<void (std::size_t)>&, std::size_t)>;

    // `race`, each entrant's thread started by `start`: a seam for tests to refuse a thread.
    inline race_result race_with(std::size_t                                        entrants,
                                 const std::function<bool(std::size_t, stop_flag)>& body,
                                 stop_flag                                          stop,
                                 const thread_start&                                start);
  } // namespace detail

  /*!
   * \brief Runs `body(k, flag)` for every entrant `k` below `entrants`, each on its own thread, until one answers.
   *
   *        `body` returns true when entrant k answered (a definite result it keeps itself), false when it gave up (a
   *        budget, or `flag` raised). The first answer raises the shared flag every body must poll; so do a failure
   *        and the caller's `stop`, which is checked every few milliseconds. With one entrant, `body(0, stop)` runs on
   *        the calling thread. When the system refuses a thread, the race goes on with the entrants already started.
   * \param entrants The number of entrants, at least 1.
   * \param body     The search, safe to call concurrently for distinct k.
   * \param stop     The caller's stop flag, or nullptr.
   * \return Whether some entrant answered, and the first that did.
   * \throws Whatever a body throws: the first such exception, rethrown once every entrant has stopped.
   * \throws std::system_error When the system refuses the first thread.
   */
  inline race_result race(std::size_t                                         entrants,
                          const std::function<bool(std::size_t, stop_flag)>&  body,
                          stop_flag                                           stop = nullptr)
  {
    return detail::race_with(entrants, body, stop,
                             [](std::vector<std::thread>& threads, const std::function<void(std::size_t)>& run, std::size_t k) {
                               threads.emplace_back(run, k);
                             });
  }

  inline race_result detail::race_with(std::size_t                                        entrants,
                                       const std::function<bool(std::size_t, stop_flag)>& body,
                                       stop_flag                                          stop,
                                       const thread_start&                                start)
  {
    if (entrants <= 1U) {
      return {.answered = body(std::size_t {0}, stop), .winner = 0};
    }
    std::atomic<bool>                      done {false};
    std::mutex                             mutex;
    std::condition_variable                finished_cv;
    std::size_t                            finished {0};
    race_result                            result {};
    std::exception_ptr                     error;
    const std::function<void(std::size_t)> run = [&](std::size_t k) {
                                                   bool               answered {false};
                                                   std::exception_ptr failure;
                                                   try {
                                                     answered = body(k, &done);
                                                   }
                                                   catch (...) {
                                                     failure = std::current_exception();
                                                   }
                                                   const std::scoped_lock lock {mutex};
                                                   if (failure && !error) {
                                                     error = failure;
                                                   }
                                                   if (answered && !result.answered) {
                                                     result = {.answered = true, .winner = k};
                                                   }
                                                   if (failure || answered) {
                                                     done.store(true, std::memory_order_relaxed);
                                                   }
                                                   ++finished;
                                                   finished_cv.notify_one();
                                                 };
    std::vector<std::thread> threads;
    threads.reserve(entrants);
    try {
      for (std::size_t k {0}; k < entrants; ++k) {
        start(threads, run, k);
      }
    }
    catch (...) {
      if (threads.empty()) {
        throw;
      }
    }
    const std::size_t started {threads.size()};
    {
      std::unique_lock lock {mutex};
      while (!finished_cv.wait_for(lock, std::chrono::milliseconds {5}, [&] { return finished == started; })) {
        if (stop_requested(stop)) {
          done.store(true, std::memory_order_relaxed);
        }
      }
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    if (error) {
      std::rethrow_exception(error);
    }
    return result;
  }
} // namespace logical

#endif // LOGICAL_CORE_RACE_HPP

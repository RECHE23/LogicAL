/*!
 * \file portfolio.hpp
 * \brief A parallel portfolio of constraint searches: several differently configured searches of the same model on as
 *        many threads, sharing the best objective found, the first definite answer ending the others.
 *
 *        Its one key idea: an objective value reached by one member is a valid bound for all, so each member only looks
 *        for solutions better than the best of the portfolio (`searcher::improve_on`), and the first member to exhaust
 *        its search proves that best optimal, whichever member found it. This header, with `core/race.hpp`, is
 *        run-time only: threads cannot run in a constant expression. Which optimal solution comes back can vary from
 *        run to run.
 */
#ifndef LOGICAL_CSP_PORTFOLIO_HPP
#define LOGICAL_CSP_PORTFOLIO_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "../core/error.hpp"
#include "../core/race.hpp"
#include "../core/stop.hpp"
#include "model.hpp"
#include "search.hpp"

namespace logical::csp {

  //! \brief The members of a portfolio whose `threads` is 0, when the hardware reports more threads than this.
  inline constexpr std::size_t automatic_portfolio_threads {4};

  //! \brief The parameters of a `portfolio`.
  struct portfolio_options
  {
    std::size_t                threads     {0};    //!< Members, one thread each; 0 means the hardware's concurrency,
                                                   //!< at most `automatic_portfolio_threads`. Ignored with `members`.
    solve_options              base        {};     //!< The first member's options; the others vary them.
    std::vector<solve_options> members;            //!< Each member's options, when given (then `base` is ignored).
    std::uint64_t              slice_nodes {256};  //!< Decisions between two exchanges of the best objective.
  };

  namespace detail {

    // What the members of a portfolio share, under `mutex`.
    struct portfolio_state
    {
      std::mutex              mutex;
      result                  best   {};                // status `satisfiable` once a solution is known
      status                  answer {status::unknown}; // the definite answer of the member that gave one
      std::vector<statistics> stats;                    // each member's, when it stopped
    };

    // Member k's search of `m` under `options`, exchanging the best objective through `state` every `slice_nodes`
    // decisions; true when it gave a definite answer (`state.answer`).
    inline bool run_portfolio_member(const model&                               m,
                                     const solve_options&                       options,
                                     std::uint64_t                              slice_nodes,
                                     stop_flag                                  flag,
                                     portfolio_state&                           state,
                                     std::size_t                                k,
                                     const std::function<void (const result&)>& on_solution)
    {
      csp::searcher s          {m, options};
      const bool    optimising {m.has_objective()};
      const bool    maximising {m.maximizing()};
      std::uint64_t published  {0}; // the member's solutions already offered
      bool          answered   {false};
      while (true) {
        const status           st   {s.run(slice_nodes, flag, true)};
        const result&          r    {s.best()};
        const std::scoped_lock lock {state.mutex};
        if (r.stats.solutions > published) {
          published = r.stats.solutions;
          // Without an objective every objective is 0, so only the first solution is kept.
          const bool better {state.best.status != status::satisfiable
                             || (maximising ? r.objective > state.best.objective : r.objective < state.best.objective)};
          if (better) {
            state.best        = r;
            state.best.status = status::satisfiable;
            if (on_solution) {
              on_solution(state.best);
            }
          }
        }
        if (s.finished()) {
          if (st == status::optimal || st == status::unsatisfiable || (st == status::satisfiable && !optimising)) {
            // An exhausted optimisation proves the portfolio's best optimal; a satisfaction search has its solution.
            if (state.best.status != status::satisfiable) {
              state.answer = status::unsatisfiable;
            }
            else {
              state.answer = optimising ? status::optimal : status::satisfiable;
            }
            answered = true;
          }
          break;
        }
        if (stop_requested(flag)) {
          break;
        }
        if (optimising && state.best.status == status::satisfiable) {
          s.improve_on(state.best.objective, state.best.values);
        }
      }
      const std::scoped_lock lock {state.mutex};
      state.stats[k] = s.stats();
      return answered;
    }
  } // namespace detail

  /*!
   * \brief Several searches of one model in parallel, sharing the best objective.
   *
   *        Unless `portfolio_options::members` lists them, member 0 runs with `base` and member k > 0 with the seed
   *        `base.seed + k` and, by k modulo 4: the base's other options (0), ten times as many failures per restart
   *        unit (1), random values (2), a tenth of them, at least 1 (3). After every `slice_nodes` decisions, and after
   *        each better solution of its own, a member publishes its best solution if it beats the portfolio's, then bounds its own search by the portfolio's
   *        best. A satisfaction model ends at the first solution; an optimisation when a member exhausts its search
   *        (the best is then optimal, or there is no solution). With one member, no thread is started.
   */
  class portfolio
  {
  public:

    /*!
     * \brief A portfolio of searches of \p m.
     * \param m       The model, which must outlive the portfolio.
     * \param options The parameters.
     * \throws std::invalid_argument If `options.slice_nodes` is 0, or as `searcher` for a member's options.
     */
    explicit portfolio(const model&             m,
                       const portfolio_options& options = {}) : model_ {&m}, slice_nodes_ {options.slice_nodes}
    {
      if (options.slice_nodes == 0) {
        throw argument_error("logical::csp::portfolio: slice_nodes must be positive");
      }
      if (!options.members.empty()) {
        members_ = options.members;
      }
      else {
        const std::size_t hardware  {std::thread::hardware_concurrency()};
        const std::size_t automatic {std::clamp<std::size_t>(hardware, 1U, automatic_portfolio_threads)};
        const std::size_t count     {options.threads != 0 ? options.threads : automatic};
        for (std::size_t k {0}; k < count; ++k) {
          members_.push_back(member_options(options.base, k));
        }
      }
      for (const solve_options& o : members_) { // the options' errors now, not on a thread
        if (o.restart_scale == 0) {
          throw argument_error("logical::csp: restart_scale must be positive");
        }
        if (o.lns_fails == 0) {
          throw argument_error("logical::csp: lns_fails must be positive");
        }
      }
    }

    //! \brief The number of members.
    [[nodiscard]] std::size_t size() const noexcept
    {
      return members_.size();
    }

    /*!
     * \brief Member \p k's options in a portfolio whose first member runs with \p base (see `portfolio`).
     */
    [[nodiscard]] static solve_options member_options(const solve_options& base,
                                                      std::size_t          k)
    {
      solve_options o {base};
      if (k == 0) {
        return o;
      }
      o.seed = base.seed + k;
      switch (k % 4U) {
        case 1U:
          o.restart_scale = base.restart_scale > unlimited / 10U ? unlimited : base.restart_scale * 10U;
          break;
        case 2U:
          o.values = value_selection::random;
          break;
        case 3U:
          o.restart_scale = std::max<std::uint64_t>(base.restart_scale / 10U, 1U);
          break;
        default:
          break;
      }
      return o;
    }

    /*!
     * \brief Searches until a member answers, every member's budget runs out, or \p stop is raised.
     * \param stop        The caller's stop flag, or nullptr.
     * \param on_solution Called with each solution better than every earlier one (status `satisfiable`), one call at
     *                    a time, on the thread of the member that found it; may be empty.
     * \return The status (`optimal` or `unsatisfiable` once a member exhausted its search, `satisfiable` for a
     *         satisfaction model's solution or a best solution without proof, `unknown` without one), the best
     *         solution and its objective, and the members' statistics added up.
     * \throws Whatever a member's search throws, once every member has stopped.
     * \throws std::system_error When the system refuses the first thread.
     */
    result solve(stop_flag                                  stop        = nullptr,
                 const std::function<void (const result&)>& on_solution = {})
    {
      detail::portfolio_state state;
      state.stats.resize(members_.size());
      const auto member {[&](std::size_t k, stop_flag flag) {
                           return detail::run_portfolio_member(*model_, members_[k], slice_nodes_, flag, state, k,
                                                               on_solution);
                         }};
      const race_result race {logical::race(members_.size(), member, stop)};
      result            out  {state.best};
      if (race.answered) {
        out.status = state.answer;
      }
      out.stats = {};
      for (const statistics& s : state.stats) {
        out.stats.nodes        += s.nodes;
        out.stats.fails        += s.fails;
        out.stats.propagations += s.propagations;
        out.stats.solutions    += s.solutions;
        out.stats.restarts     += s.restarts;
        out.stats.max_depth     = std::max(out.stats.max_depth, s.max_depth);
        out.stats.dives        += s.dives;
        out.stats.dive_fails   += s.dive_fails;
      }
      return out;
    }

  private:

    const model*               model_;
    std::uint64_t              slice_nodes_;
    std::vector<solve_options> members_;
  };
} // namespace logical::csp

#endif // LOGICAL_CSP_PORTFOLIO_HPP

/*!
 * \file portfolio.hpp
 * \brief The two optimisation strategies of the answer set solver raced on two threads: the first optimum found ends
 *        the other search.
 *
 *        Its one key idea: neither the linear nor the core-guided search wins everywhere (the core-guided one proves
 *        CrossingMinimization optima in a hundredth of a second where the linear one needs minutes, the linear one
 *        solves MarkovNL where the core-guided one does not), so running both costs a second core and takes the better
 *        of the two on each program. The searches share no clauses: each adds variables of its own (trial bounds,
 *        relaxations) whose numbers mean different things in the other. Run time only (threads), beside the
 *        `constexpr` solver it drives.
 */
#ifndef LOGICAL_ASP_PORTFOLIO_HPP
#define LOGICAL_ASP_PORTFOLIO_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "../core/race.hpp"
#include "solve.hpp"

namespace logical::asp {

  //! \brief The outcome of `minimise_race`.
  struct raced_optimum
  {
    answer_set_solver solver;                              //!< The search reported (see `minimise_race`).
    optimisation      strategy {optimisation::linear};     //!< Its strategy.
    sat::status       status   {sat::status::unknown};     //!< Its answer, as `answer_set_solver::minimise` gives it.
  };

  namespace detail {
    /*
     * The raced search to report when neither answered: the one that found an answer set during the race, the
     * cheaper if both did, the linear one (0) on a tie or when neither did. The searches run at their own speeds, so
     * after `stop` one may hold an answer set and the other none (whose empty costs would compare below any).
     */
    [[nodiscard]] inline std::size_t unanswered_report(bool                             linear_found,
                                                       bool                             guided_found,
                                                       const std::vector<std::int64_t>& linear_costs,
                                                       const std::vector<std::int64_t>& guided_costs)
    {
      return guided_found && (!linear_found || guided_costs < linear_costs) ? 1U : 0U;
    }
  } // namespace detail

  /*!
   * \brief Looks for an optimal answer set with the linear and the core-guided search at once, on two threads, each
   *        from a copy of `start`, as `answer_set_solver::minimise` with each strategy.
   *
   *        The first search to answer stops the other and is reported. When neither answers (`stop`, or both budgets
   *        spent), the one that found an answer set during the race is, the cheaper if both did (the linear one on a
   *        tie, or when neither found one).
   * \param start         The solver to optimise from (copied twice), as `minimise` would be called on it.
   * \param stop          A stop flag, or nullptr; polled every few milliseconds.
   * \param max_conflicts Each search's conflict budget, or `sat::unlimited`.
   * \return The search reported, with its strategy and answer.
   */
  inline raced_optimum minimise_race(const answer_set_solver& start,
                                     stop_flag                stop          = nullptr,
                                     std::uint64_t            max_conflicts = sat::unlimited)
  {
    std::array<answer_set_solver, 2>             searches {start, start};
    constexpr std::array<optimisation, 2>        strategies {optimisation::linear, optimisation::core_guided};
    std::array<sat::status, 2>                   answers {sat::status::unknown, sat::status::unknown};
    const auto                                   search = [&](std::size_t k, stop_flag flag) {
                                                            answers[k] = searches[k].minimise(flag, max_conflicts, strategies[k]);
                                                            return answers[k] != sat::status::unknown;
                                                          };
    const race_result                            outcome {race(searches.size(), search, stop)};
    std::size_t                                  k       {outcome.winner};
    if (!outcome.answered) {
      const std::uint64_t before {start.stats().answers};
      k = detail::unanswered_report(searches[0].stats().answers > before, searches[1].stats().answers > before,
                                    searches[0].costs(), searches[1].costs());
    }
    return {.solver = std::move(searches[k]), .strategy = strategies[k], .status = answers[k]};
  }
} // namespace logical::asp

#endif // LOGICAL_ASP_PORTFOLIO_HPP

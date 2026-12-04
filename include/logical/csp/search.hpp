/*!
 * \file search.hpp
 * \brief Solving a constraint model: depth-first search with two-way branching over the propagation engine, variable
 *        and value heuristics, Luby restarts, branch-and-bound optimisation and the enumeration of all solutions.
 *
 *        Its one key idea: the search keeps one frame per decision (the trail position before it and the decision
 *        itself) in a `std::vector`. A left branch `x = v` (or `x <= m`) pushes a frame; its refutation `x != v` (or
 *        `x > m`) is posted in the parent's state after the frame is popped, so a failure undoes to a trail position
 *        and never copies a domain. Every search runs under explicit node and failure budgets and answers `unknown`
 *        (or the best solution found) when they run out.
 *
 *        \code
 *        logical::csp::model m;
 *        const auto x {m.int_var(0, 9)};
 *        const auto y {m.int_var(0, 9)};
 *        m.add(x + y == 10);
 *        m.add(x - y >= 4);
 *        const auto r {logical::csp::solve(m)};
 *        // r.status == logical::csp::status::satisfiable, r.value(x) == 7, r.value(y) == 3
 *        \endcode
 */
#ifndef LOGICAL_CSP_SEARCH_HPP
#define LOGICAL_CSP_SEARCH_HPP

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

#include "../core/random.hpp"
#include "domain.hpp"
#include "engine.hpp"
#include "model.hpp"

namespace logical::csp {

  //! \brief The answer of a search.
  enum class status : std::uint8_t
  {
    satisfiable,   //!< A solution was found (for an optimisation: not proven optimal before the budget ran out).
    unsatisfiable, //!< No solution exists.
    unknown,       //!< The budget ran out before any solution was found.
    optimal,       //!< A solution was found and proven optimal.
  };

  //! \brief Which free variable the search branches on.
  enum class variable_selection : std::uint8_t
  {
    input_order, //!< The first free variable, in creation order.
    first_fail,  //!< The free variable with the fewest values (the first on a tie).
    dom_wdeg,    //!< The free variable with the least domain size over the weights of its constraints, a weight
                 //!< growing by one each time its constraint fails.
  };

  //! \brief Which branching the search makes on the chosen variable.
  enum class value_selection : std::uint8_t
  {
    min,    //!< `x = min(x)`, then `x != min(x)`.
    max,    //!< `x = max(x)`, then `x != max(x)`.
    split,  //!< `x <= m`, then `x > m`, `m` the middle of the bounds (rounded down).
    random, //!< `x = v`, then `x != v`, `v` drawn uniformly from the domain.
  };

  //! \brief No limit.
  inline constexpr std::uint64_t unlimited {~std::uint64_t {0}};

  //! \brief How to search, and how long.
  struct solve_options
  {
    variable_selection variables     {variable_selection::first_fail}; //!< The variable heuristic.
    value_selection    values        {value_selection::min};           //!< The value heuristic.
    std::uint64_t      seed          {0};                              //!< The seed of `value_selection::random`.
    bool               restarts      {false};                          //!< Luby restarts (ignored when enumerating every solution).
    std::uint64_t      restart_scale {100};                            //!< Failures per unit of the Luby sequence.
    std::uint64_t      max_nodes     {unlimited};                      //!< The budget of decisions.
    std::uint64_t      max_fails     {unlimited};                      //!< The budget of failures.
    std::uint64_t      max_solutions {unlimited};                      //!< The number of solutions `solve_all` stops at.
  };

  //! \brief What a search did.
  struct statistics
  {
    std::uint64_t nodes        {0}; //!< Decisions made.
    std::uint64_t fails        {0}; //!< Failed branches.
    std::uint64_t propagations {0}; //!< Propagator runs.
    std::uint64_t solutions    {0}; //!< Solutions found (improving ones, when optimising).
    std::uint64_t restarts     {0}; //!< Restarts.
    std::uint64_t max_depth    {0}; //!< The deepest stack of decisions.
  };

  //! \brief The answer of `solve`.
  struct result
  {
    ::logical::csp::status    status {::logical::csp::status::unknown}; //!< The answer.
    std::vector<std::int64_t> values;                                   //!< One value per variable, when a solution was found.
    std::int64_t              objective {0};                            //!< The objective's value at `values`, when optimising.
    statistics                stats;                                    //!< What the search did.

    /*!
     * \brief The value of \p x in the solution.
     * \throws std::out_of_range if there is no solution, or \p x is not a variable of the model.
     */
    [[nodiscard]] constexpr std::int64_t value(var x) const
    {
      if (x.id >= values.size()) {
        throw std::out_of_range("logical::csp::result::value: no solution, or not a variable of the model");
      }
      return values[x.id];
    }
  };

  //! \brief The answer of `solve_all`.
  struct enumeration
  {
    ::logical::csp::status                 status {::logical::csp::status::unknown}; //!< satisfiable if a
                                                                                     //!< solution was found.
    std::vector<std::vector<std::int64_t>> solutions;                                //!< Each solution, one value per variable.
    bool                                   exhausted {false};                        //!< Whether the whole search space was explored (every solution is listed).
    statistics                             stats;                                    //!< What the search did.
  };

  namespace detail {

    //! \brief The `index`-th term (from 0) of the Luby sequence 1 1 2 1 1 2 4 1 1 2 …
    [[nodiscard]] constexpr std::uint64_t luby(std::uint64_t index) noexcept
    {
      // Counted from 1, term i is 2^(k-1) when i = 2^k - 1, and term i - (2^(k-1) - 1) otherwise, 2^(k-1) = bit_floor(i).
      std::uint64_t i {index + 1};
      while (true) {
        const std::uint64_t half {std::bit_floor(i)};
        if (i == (2 * half) - 1) {
          return half;
        }
        i -= half - 1;
      }
    }

    //! \brief A decision: `x = value`, or `x <= value` when `split`.
    struct decision
    {
      std::uint32_t var   {0};     //!< The variable.
      bool          split {false}; //!< `x <= value` rather than `x = value`.
      std::int64_t  value {0};     //!< The value.
      std::size_t   mark  {0};     //!< The trail position before the decision.
    };

    //! \brief Where a call to `searcher::next` stopped.
    enum class step : std::uint8_t
    {
      solution,  //!< Every variable is fixed.
      exhausted, //!< No solution is left.
      limit,     //!< A budget ran out.
    };

    //! \brief A depth-first search over an engine, stopping at each solution.
    class searcher
    {
    public:

      //! \brief A search of \p m under \p options; restarts only if \p may_restart and the options ask for them.
      //! \throws std::invalid_argument if `options.restart_scale` is zero.
      constexpr searcher(const model&         m,
                         const solve_options& options,
                         bool                 may_restart)
        : engine_ {m}, options_ {options}, random_ {options.seed}, weight_(engine_.prop_count(), 1),
          restarts_ {may_restart && options.restarts}
      {
        if (options.restart_scale == 0) {
          throw std::invalid_argument("logical::csp: restart_scale must be positive");
        }
      }

      //! \brief The engine.
      [[nodiscard]] constexpr detail::engine& engine() noexcept
      {
        return engine_;
      }

      //! \brief The statistics so far.
      [[nodiscard]] constexpr statistics stats() const noexcept
      {
        statistics s {stats_};
        s.propagations = engine_.propagations();
        return s;
      }

      //! \brief Searches on from where the last call stopped (from the root on the first call).
      constexpr step next()
      {
        if (!started_) {
          started_ = true;
          if (!engine_.propagate()) {
            return step::exhausted;
          }
        }
        else if (!backtrack(false)) {
          return step::exhausted;
        }
        while (true) {
          if (stats_.nodes >= options_.max_nodes || stats_.fails >= options_.max_fails) {
            return step::limit;
          }
          if (restarts_ && since_restart_ >= options_.restart_scale * luby(stats_.restarts)) {
            restart();
          }
          const std::uint32_t x {select()};
          if (x == no_prop) {
            return step::solution;
          }
          decision d {choose(x)};
          d.mark = engine_.mark();
          frames_.push_back(d);
          ++stats_.nodes;
          stats_.max_depth = frames_.size() > stats_.max_depth ? frames_.size() : stats_.max_depth;
          apply(d, false);
          if (!settle() && !backtrack(true)) {
            return step::exhausted;
          }
        }
      }

      //! \brief The values of the current solution.
      [[nodiscard]] constexpr std::vector<std::int64_t> values() const
      {
        std::vector<std::int64_t> out(engine_.domains().var_count());
        for (std::size_t x {0}; x < out.size(); ++x) {
          out[x] = engine_.domains().min(static_cast<std::uint32_t>(x));
        }
        return out;
      }

      //! \brief Counts a solution.
      constexpr void found() noexcept
      {
        ++stats_.solutions;
      }

    private:

      // A decision or its refutation, on a variable with two values or more: neither can empty its domain.
      constexpr void apply(const decision& d,
                           bool            refute)
      {
        if (d.split) {
          (void)(refute ? engine_.restrict_min(d.var, d.value + 1) : engine_.restrict_max(d.var, d.value));
        }
        else {
          (void)(refute ? engine_.remove(d.var, d.value) : engine_.assign(d.var, d.value));
        }
      }

      // Propagates, the objective's bound queued first (it may have tightened since the state was last settled).
      constexpr bool settle()
      {
        if (engine_.objective() != no_prop) {
          engine_.enqueue(engine_.objective());
        }
        if (engine_.propagate()) {
          return true;
        }
        ++weight_[engine_.failed_prop()];
        return false;
      }

      // Pops frames, posting each one's refutation in its parent's state, until one holds; false when none is left.
      // `failed` counts the current state as a failure (rather than a solution being left).
      constexpr bool backtrack(bool failed)
      {
        while (!frames_.empty()) {
          if (failed) {
            ++stats_.fails;
            ++since_restart_;
          }
          failed = true;
          const decision d {frames_.back()};
          frames_.pop_back();
          engine_.undo(d.mark);
          apply(d, true);
          if (settle()) {
            return true;
          }
        }
        if (failed) {
          ++stats_.fails;
        }
        return false;
      }

      // Back to the root, keeping the refutations posted there. The root state was a fixed point when the first
      // decision left it; a tighter objective bound since is propagated with the next decision.
      constexpr void restart()
      {
        ++stats_.restarts;
        since_restart_ = 0;
        if (!frames_.empty()) {
          engine_.undo(frames_.front().mark);
          frames_.clear();
        }
      }

      [[nodiscard]] constexpr std::uint64_t weighted_degree(std::uint32_t x) const noexcept
      {
        std::uint64_t sum {0};
        for (const watch& w : engine_.watches(x)) {
          sum += weight_[w.prop];
        }
        return sum == 0 ? 1 : sum;
      }

      [[nodiscard]] constexpr std::uint32_t select() const noexcept
      {
        const domain_store& d    {engine_.domains()};
        std::uint32_t       best {no_prop};
        for (std::uint32_t x {0}; x < d.var_count(); ++x) {
          if (d.fixed(x)) {
            continue;
          }
          if (best == no_prop) {
            best = x;
            if (options_.variables == variable_selection::input_order) {
              return x;
            }
          }
          else if (options_.variables == variable_selection::first_fail ? d.size(x) < d.size(best)
                                                                         : d.size(x) * weighted_degree(best)
                   < d.size(best) * weighted_degree(x)) {
            best = x;
          }
        }
        return best;
      }

      [[nodiscard]] constexpr decision choose(std::uint32_t x)
      {
        const domain_store& d {engine_.domains()};
        decision            out;
        out.var = x;
        switch (options_.values) {
          case value_selection::min:
            out.value = d.min(x);
            break;
          case value_selection::max:
            out.value = d.max(x);
            break;
          case value_selection::split:
            out.split = true;
            out.value = floor_div(d.min(x) + d.max(x), 2);
            break;
          default: // value_selection::random
            out.value = d.nth(x, static_cast<std::uint32_t>(random_.below(d.size(x))));
            break;
        }
        return out;
      }

      detail::engine             engine_;
      solve_options              options_;
      splitmix64                 random_;
      std::vector<std::uint64_t> weight_;
      std::vector<decision>      frames_;
      statistics                 stats_;
      std::uint64_t              since_restart_ {0};
      bool                       restarts_      {false};
      bool                       started_       {false};
    };

    //! \brief The value of the model's objective at a solution.
    [[nodiscard]] constexpr std::int64_t objective_value(const model&                     m,
                                                         const std::vector<std::int64_t>& values)
    {
      std::int64_t sum {m.objective().constant};
      for (const term& t : m.objective().terms) {
        sum += t.coef * values[t.x.id];
      }
      return sum;
    }
  } // namespace detail

  /*!
   * \brief Solves \p m: finds a solution, or, when the model has an objective, an optimal one (by branch and bound:
   *        each solution found bounds the objective strictly for the rest of the search).
   * \param m       The model.
   * \param options The heuristics and the budgets.
   * \return The status, the best solution found, its objective value and the statistics.
   * \throws std::invalid_argument if `options.restart_scale` is zero.
   */
  [[nodiscard]] constexpr result solve(const model&         m,
                                       const solve_options& options = {})
  {
    detail::searcher search    {m, options, true};
    result           out;
    bool             incumbent {false}; // a model without variables has an empty solution
    while (true) {
      const detail::step s {search.next()};
      if (s == detail::step::solution) {
        search.found();
        out.values = search.values();
        out.status = status::satisfiable;
        incumbent  = true;
        if (!m.has_objective()) {
          break;
        }
        out.objective = detail::objective_value(m, out.values);
        const std::int64_t internal {out.objective - m.objective().constant};
        search.engine().bound_objective(m.maximizing() ? -internal - 1 : internal - 1);
        continue;
      }
      if (s == detail::step::exhausted) {
        out.status = incumbent ? status::optimal : status::unsatisfiable; // a satisfaction search stops at its
                                                                          // first solution
      }
      else {
        out.status = incumbent ? status::satisfiable : status::unknown;
      }
      break;
    }
    out.stats = search.stats();
    return out;
  }

  /*!
   * \brief Every solution of \p m (the objective, if any, ignored), up to `options.max_solutions`.
   *
   *        Restarts are not used: each solution is listed once.
   * \param m       The model.
   * \param options The heuristics, the budgets and the number of solutions to stop at.
   * \return The solutions, whether the search space was exhausted, and the statistics.
   * \throws std::invalid_argument if `options.restart_scale` is zero.
   */
  [[nodiscard]] constexpr enumeration solve_all(const model&         m,
                                                const solve_options& options = {})
  {
    detail::searcher search {m, options, false};
    enumeration      out;
    while (out.solutions.size() < options.max_solutions) {
      const detail::step s {search.next()};
      if (s == detail::step::solution) {
        search.found();
        out.solutions.push_back(search.values());
        continue;
      }
      out.exhausted = s == detail::step::exhausted;
      break;
    }
    if (!out.solutions.empty()) {
      out.status = status::satisfiable;
    }
    else {
      out.status = out.exhausted ? status::unsatisfiable : status::unknown;
    }
    out.stats  = search.stats();
    return out;
  }

  /*!
   * \brief The domains of \p m's variables after propagation at the root, before any decision (the objective
   *        ignored), or nothing if propagation alone proves the model unsatisfiable.
   * \param m The model.
   * \return One domain per variable, each in increasing order, or nothing.
   */
  [[nodiscard]] constexpr std::optional<std::vector<std::vector<std::int64_t>>> propagate(const model& m)
  {
    detail::engine e {m};
    if (!e.propagate()) {
      return std::nullopt;
    }
    std::vector<std::vector<std::int64_t>> out;
    for (std::uint32_t x {0}; x < e.domains().var_count(); ++x) {
      out.push_back(e.domains().values(x));
    }
    return out;
  }
} // namespace logical::csp

#endif // LOGICAL_CSP_SEARCH_HPP

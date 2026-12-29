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

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

#include "../core/budget.hpp"
#include "../core/random.hpp"
#include "../core/stop.hpp"
#include "domain.hpp"
#include "engine.hpp"
#include "model.hpp"

namespace logical::csp {

  using ::logical::stop_flag;
  using ::logical::stop_poll_interval;
  using ::logical::stop_requested;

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
    input_order,     //!< The first free variable, in creation order (or group order).
    first_fail,      //!< The free variable with the fewest values (the first on a tie).
    dom_wdeg,        //!< The free variable with the least domain size over conflict activity / weighted degree.
    smallest,        //!< The free variable with the least lower bound (the first on a tie).
    largest,         //!< The free variable with the greatest upper bound (the first on a tie).
    anti_first_fail, //!< The free variable with the most values (the first on a tie).
  };

  //! \brief Which branching the search makes on the chosen variable.
  enum class value_selection : std::uint8_t
  {
    min,           //!< `x = min(x)`, then `x != min(x)`.
    max,           //!< `x = max(x)`, then `x != max(x)`.
    split,         //!< `x <= m`, then `x > m`, `m` the middle of the bounds (rounded down).
    random,        //!< `x = v`, then `x != v`, `v` drawn uniformly from the domain.
    median,        //!< `x = m`, then `x != m`, `m` the median value in the domain.
    reverse_split, //!< `x > m`, then `x <= m`, `m` the middle of the bounds (rounded down).
  };

  //! \brief One ordered group of variables to branch on with its own variable and value heuristics.
  struct branch_group
  {
    std::vector<var>   vars;                                       //!< The variables in this group.
    variable_selection variables {variable_selection::first_fail}; //!< How to pick the next free variable.
    value_selection    values    {value_selection::min};           //!< How to branch on it.
  };

  using ::logical::unlimited; //!< No limit.

  //! \brief How to search, and how long.
  struct solve_options
  {
    variable_selection        variables     {variable_selection::first_fail}; //!< The variable heuristic.
    value_selection           values        {value_selection::min};           //!< The value heuristic.
    std::uint64_t             seed          {0};                              //!< The seed of `value_selection::random` and of the neighbourhoods of `lns`.
    bool                      restarts      {false};                          //!< Luby restarts (ignored when enumerating every solution).
    std::uint64_t             restart_scale {100};                            //!< Failures per unit of the Luby sequence.
    std::uint64_t             max_nodes     {unlimited};                      //!< The budget of decisions.
    std::uint64_t             max_fails     {unlimited};                      //!< The budget of failures.
    std::uint64_t             max_solutions {unlimited};                      //!< The number of solutions `solve_all` stops at.
    std::vector<branch_group> branch_groups;                                  //!< Ordered branching groups tried before remaining free variables.
    bool                      lns           {false};                          //!< Large neighbourhood search once a solution is found (optimisation with restarts).
    std::uint64_t             lns_fails     {300};                            //!< The failures of one neighbourhood dive; positive, even when `lns` is false.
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
    std::uint64_t dives        {0}; //!< Neighbourhood dives of the large neighbourhood search.
    std::uint64_t dive_fails   {0}; //!< The failures of those dives, counted in `fails` too.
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

    using ::logical::detail::luby;

    //! \brief A decision: `x = value`, or `x <= value` when `split` (`x >= value` when `upper` too).
    struct decision
    {
      std::uint32_t var          {0};     //!< The variable.
      bool          split        {false}; //!< `x <= value` rather than `x = value`.
      bool          upper        {false}; //!< With `split`: `x >= value` rather than `x <= value`.
      std::int64_t  value        {0};     //!< The value.
      std::size_t   mark         {0};     //!< The domain-store trail position before the decision.
      std::size_t   prop_mark    {0};     //!< The propagation-trail position before the decision.
      std::size_t   active_end   {0};     //!< Active unfixed variable count before the decision.
      std::size_t   active_group {0};     //!< Active branching group index before the decision.
      std::size_t   group_pos    {0};     //!< Leading cursor in `active_group` before the decision.
    };

    //! \brief Compiled canonical branching group.
    struct compiled_group
    {
      std::vector<std::uint32_t> vars;
      variable_selection         variables {variable_selection::first_fail};
      value_selection            values    {value_selection::min};
    };

    //! \brief Where a call to `searcher::next` stopped.
    enum class step : std::uint8_t
    {
      solution,  //!< Every variable is fixed.
      exhausted, //!< No solution is left.
      limit,     //!< A budget of the options ran out.
      paused,    //!< The node count reached the end of the current slice.
    };

    //! \brief A depth-first search over an engine, stopping at each solution, at the end of a slice of nodes, or when
    //!        a budget runs out, and resuming from there.
    class tree_search
    {
    public:

      //! \brief A search of \p m under \p options; restarts only if \p may_restart and the options ask for them.
      //!        Conflict-driven learning goes with restarts, but not during constant evaluation, where its bookkeeping
      //!        would spend the compiler's evaluation-step budget (a compile-time search costs what it did before it).
      //! \throws std::invalid_argument if `options.restart_scale` or `options.lns_fails` is zero.
      //! \throws std::out_of_range if a variable in `options.branch_groups` is not a variable of \p m.
      constexpr tree_search(const model&         m,
                            const solve_options& options,
                            bool                 may_restart)
        : engine_ {m}, options_ {options}, random_ {options.seed}, restarts_ {may_restart && options.restarts},
          learning_ {may_restart && !std::is_constant_evaluated()},
          lns_ {options.lns && learning_ && restarts_} // a dive leaves the complete search its nogoods only
      {
        if (options.restart_scale == 0) {
          throw std::invalid_argument("logical::csp: restart_scale must be positive");
        }
        if (options.lns_fails == 0) {
          throw std::invalid_argument("logical::csp: lns_fails must be positive");
        }
        const std::size_t n_vars {engine_.domains().var_count()};
        uses_activity_ = options_.variables == variable_selection::dom_wdeg;
        for (const branch_group& bg : options_.branch_groups) {
          uses_activity_ = uses_activity_ || bg.variables == variable_selection::dom_wdeg;
          for (const var v : bg.vars) {
            if (v.id >= n_vars) {
              throw std::out_of_range("logical::csp: branch_group variable out of range");
            }
          }
        }
        if (uses_activity_) {
          var_activity_.assign(n_vars, 0.0);
          saved_val_.assign(n_vars, 0);
          has_saved_val_.assign(n_vars, 0);
          for (std::uint32_t p {0}; p < engine_.prop_count(); ++p) {
            std::uint64_t scope {0};
            engine_.for_each_prop_var(p, [&](std::uint32_t) { ++scope; });
            if (scope > 0U) {
              const double inc {1.0 / static_cast<double>(scope)};
              engine_.for_each_prop_var(p, [&](std::uint32_t x) { var_activity_[x] += inc; });
            }
          }
          for (double& a : var_activity_) {
            if (a == 0.0) {
              a = 1.0 / 64.0;
            }
          }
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

      //! \brief Searches on from where the last call stopped (from the root on the first call), until a solution,
      //!        the end of the search, a budget, `slice_end` nodes, or the stop flag, whichever comes first.
      //!        Polls the stop flag at every node.
      constexpr step next(std::uint64_t slice_end          = unlimited,
                          stop_flag     stop               = nullptr)
      {
        if (!started_) {
          started_ = true;
          if (!engine_.propagate()) {
            return step::exhausted;
          }
          engine_.finish_root(learning_);
          const domain_store& d {engine_.domains()};
          active_vars_.reserve(d.var_count());
          for (std::uint32_t x {0}; x < d.var_count(); ++x) {
            if (engine_.canonical(x) == x && !d.fixed(x)) {
              active_vars_.push_back(x);
            }
          }
          active_end_ = active_vars_.size();
          if (!options_.branch_groups.empty()) {
            std::vector<std::uint8_t> in_group(d.var_count(), 0);
            for (const branch_group& bg : options_.branch_groups) {
              compiled_group cg;
              cg.variables = bg.variables;
              cg.values    = bg.values;
              for (const var v : bg.vars) {
                const std::uint32_t cx {engine_.canonical(v.id)};
                if (!d.fixed(cx) && in_group[cx] == 0U) {
                  in_group[cx] = 1;
                  cg.vars.push_back(cx);
                }
              }
              for (const std::uint32_t cx : cg.vars) {
                in_group[cx] = 0;
              }
              if (!cg.vars.empty()) {
                groups_.push_back(std::move(cg));
              }
            }
          }
        }
        else if (at_solution_) { // leave the solution's leaf; after a pause, the search goes on from where it was
          at_solution_ = false;
          if (learning_) {
            obj_level_ = static_cast<std::uint32_t>(frames_.size()) + 1U;
            const step r {resolve_conflicts(false)};
            if (r != step::paused) {
              return r;
            }
          }
          else if (!backtrack(false)) {
            return step::exhausted;
          }
        }
        else if (rebound_) { // a bound from elsewhere: propagated before anything else, a leaf included
          rebound_   = false;
          obj_level_ = static_cast<std::uint32_t>(frames_.size()) + 1U;
          const step r {resolve_conflicts(true)};
          if (r != step::paused) {
            return r;
          }
        }
        while (true) {
          if (stats_.nodes >= options_.max_nodes || stats_.fails >= options_.max_fails) {
            return step::limit;
          }
          if (stats_.nodes >= slice_end) {
            return step::paused;
          }
          if (stop_requested(stop)) { // at every node: one atomic load, next to a node's propagation (up to milliseconds)
            return step::paused;
          }
          if (diving_ && (stats_.fails >= dive_end_ || frames_.size() < dive_fixed_)) {
            end_dive(frames_.size() < dive_fixed_);
          }
          else if (!diving_ && restarts_ && since_restart_ >= options_.restart_scale * luby(stats_.restarts)) {
            restart();
            begin_segment();
          }
          value_selection     val_sel   {options_.values};
          bool                use_phase {false};
          decision            d         {};
          const bool          fixing    {next_fixing(d)};
          if (!fixing) {
            const std::uint32_t x {select(val_sel, use_phase)};
            if (x == no_prop) {
              save_solution_phases();
              at_solution_ = true;
              return step::solution;
            }
            d = choose(x, val_sel, use_phase);
          }
          d.mark         = engine_.mark();
          d.prop_mark    = engine_.prop_trail_mark();
          d.active_end   = active_end_;
          d.active_group = active_group_;
          d.group_pos    = group_pos_;
          frames_.push_back(d);
          if (fixing) {
            dive_fixed_ = frames_.size(); // the fixings are the frames from the root up to this one
          }
          ++stats_.nodes;
          stats_.max_depth = frames_.size() > stats_.max_depth ? frames_.size() : stats_.max_depth;
          if (learning_) {
            engine_.set_level(static_cast<std::uint32_t>(frames_.size()));
            atom_op op {atom_op::eq};
            if (d.split) {
              op = d.upper ? atom_op::ge : atom_op::le;
            }
            engine_.decide(atom {.var = d.var, .op = op, .val = d.value});
            const step r {resolve_conflicts(true)};
            if (r != step::paused) {
              return r;
            }
          }
          else {
            apply(d, false);
            if (!settle() && !backtrack(true)) {
              return step::exhausted;
            }
          }
        }
      }

      //! \brief The values of the current solution.
      [[nodiscard]] constexpr std::vector<std::int64_t> values() const
      {
        std::vector<std::int64_t> out(engine_.domains().var_count());
        for (std::size_t x {0}; x < out.size(); ++x) {
          out[x] = engine_.domains().min(engine_.canonical(static_cast<std::uint32_t>(x)));
        }
        return out;
      }

      //! \brief Marks the objective's bound as tightened away from a solution's leaf (`searcher::improve_on`): the
      //!        next call propagates it first, as it does after a solution. Only with learning, so at run time: without
      //!        it (in a constant expression), a search paused at a full assignment may still report it as a solution
      //!        that does not beat the bound, which only loosens the bound back to it. Before the first call, the root's
      //!        propagation takes the bound in, and the mark costs one empty propagation later.
      constexpr void rebound() noexcept
      {
        rebound_ = learning_;
      }

      // Takes `v`, a solution found elsewhere (one value per variable), as the best solution: the centre of the next
      // dives and the values the search tries first, as for a solution of its own.
      constexpr void adopt(const std::vector<std::int64_t>& v)
      {
        if (lns_) {
          incumbent_ = v;
        }
        if (!uses_activity_) {
          return;
        }
        for (std::uint32_t x {0}; x < engine_.domains().var_count(); ++x) {
          if (engine_.canonical(x) == x) {
            saved_val_[x]     = v[x];
            has_saved_val_[x] = 1;
          }
        }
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
        if (d.split && d.upper) {
          (void)(refute ? engine_.restrict_max(d.var, d.value - 1) : engine_.restrict_min(d.var, d.value));
        }
        else if (d.split) {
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
        if (!uses_activity_) {
          return false;
        }
        const std::uint32_t fp      {engine_.failed_prop()};
        const domain_store& d       {engine_.domains()};
        std::uint64_t       unfixed {0};
        std::uint64_t       total   {0};
        engine_.for_each_prop_var(fp, [&](std::uint32_t x) {
                                    ++total;
                                    if (!d.fixed(x)) {
                                      ++unfixed;
                                    }
                                  });
        const std::uint64_t denom {unfixed > 0U ? unfixed : total};
        const double        inc   {1.0 / static_cast<double>(denom)};
        engine_.for_each_prop_var(fp, [&](std::uint32_t x) {
                                    if (unfixed == 0U || !d.fixed(x)) {
                                      var_activity_[x] += inc;
                                    }
                                  });
        return false;
      }

      // Propagates and resolves any conflicts by 1-UIP learning and backjumping. Returns `step::paused` once a
      // consistent fixed point is reached, `step::exhausted` when proved unsatisfiable/optimal, or `step::limit`.
      constexpr step resolve_conflicts(bool count_first_fail)
      {
        bool count_fail {count_first_fail};
        while (!engine_.propagate()) {
          if (count_fail) {
            ++stats_.fails;
            ++since_restart_;
          }
          count_fail = true;
          if (frames_.empty()) {
            return step::exhausted;
          }
          const conflict_analysis ca {engine_.analyze_conflict()};
          bump_conflict_vars();
          if (ca.unsat) {
            return step::exhausted;
          }
          undo_to_level(ca.backjump_level);
          (void)engine_.assert_learnt(ca.clause_id, ca.assert_atom);
          if (stats_.fails >= options_.max_fails) {
            return step::limit;
          }
        }
        return step::paused;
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
          active_end_   = d.active_end;
          active_group_ = d.active_group;
          group_pos_    = d.group_pos;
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

      constexpr void undo_to_level(std::uint32_t target_level)
      {
        if (frames_.size() > target_level) {
          const decision& target {frames_[target_level]};
          engine_.undo_to(target.mark, target.prop_mark, target_level);
          active_end_   = target.active_end;
          active_group_ = target.active_group;
          group_pos_    = target.group_pos;
          frames_.resize(target_level);
        }
        if (target_level < obj_level_) {
          obj_level_ = target_level;
          engine_.enqueue(engine_.objective());
        }
      }

      constexpr void bump_conflict_vars() noexcept
      {
        if (!uses_activity_) {
          return;
        }
        const auto& vars    {engine_.conflict_vars()};
        bool        rescale {false};
        for (const std::uint32_t x : vars) {
          var_activity_[x] += var_inc_;
          if (var_activity_[x] > 1e20) {
            rescale = true;
          }
        }
        var_inc_ *= (1.0 / 0.95);
        if (rescale) {
          for (double& a : var_activity_) {
            a *= 1e-20;
          }
          var_inc_ *= 1e-20;
        }
      }

      // Back to the root, keeping all learnt clauses and root propagations.
      constexpr void restart()
      {
        ++stats_.restarts;
        since_restart_ = 0;
        undo_to_level(0);
        (void)engine_.propagate();
      }

      // Large neighbourhood search. Once a solution is known, dives share the failures with the complete search (Luby
      // restarts, which alone can prove optimality): the complete search gets `dive_ratio_` failures for each failure
      // of a dive, both counted from the last change of the ratio. The ratio starts at 255, so a search that dives do
      // not help loses at most 1/256 of its failures to them; a dive that finds a better solution sets it to 3 (a
      // quarter of the failures to dives), and after each 128 dives in a row without one it goes from r to 2r + 1, back
      // to 255. From the root, a dive first fixes a random part of the decision variables (those of the branching
      // groups, else all) to their values in the best solution, as decisions, then searches on for `lns_fails`
      // failures. Its nogoods are learnt under those decisions, so they hold everywhere; a proof still needs a conflict
      // at the root. The part fixed adapts: more when a dive runs out of failures (its neighbourhood is too large to
      // search), less when a nogood refutes its fixings (the neighbourhood is exhausted).
      constexpr void begin_segment()
      {
        if (!lns_ || incumbent_.empty() || dive_ratio_ * dive_spent_ > stats_.fails - share_start_ - dive_spent_) {
          return;
        }
        diving_     = true;
        dive_start_ = stats_.fails;
        dive_end_   = stats_.fails + options_.lns_fails;
        dive_fixed_ = 0;
        dive_pos_   = 0;
        dive_vars_.clear();
        const domain_store& d    {engine_.domains()};
        const auto          pick {[&](std::uint32_t x) {
                                    if (!d.fixed(x) && random_.below(1024) < fix_rate_) {
                                      dive_vars_.push_back(x);
                                    }
                                  }};
        for (const compiled_group& g : groups_) { // the branching groups name the decision variables
          for (const std::uint32_t x : g.vars) {
            pick(x);
          }
        }
        if (groups_.empty()) {
          for (const std::uint32_t x : active_vars_) {
            pick(x);
          }
        }
        ++stats_.dives;
      }

      // Ends the dive (`refuted` when a nogood undid one of its fixings), back to the root.
      constexpr void end_dive(bool refuted)
      {
        diving_            = false;
        dive_spent_       += stats_.fails - dive_start_;
        stats_.dive_fails += stats_.fails - dive_start_;
        const std::uint64_t ratio {dive_ratio_};
        if (dive_improved_) {
          dive_improved_ = false;
          stale_dives_   = 0;
          dive_ratio_    = 3U;
        }
        else if (++stale_dives_ == 128U) {
          stale_dives_ = 0;
          dive_ratio_  = std::min<std::uint64_t>((2U * dive_ratio_) + 1U, 255U);
        }
        if (dive_ratio_ != ratio) { // the share is counted from its last change
          share_start_ = stats_.fails;
          dive_spent_  = 0;
        }
        fix_rate_    = refuted ? std::max<std::uint64_t>(fix_rate_, 192U) - 64U : std::min<std::uint64_t>(fix_rate_ + 32U, 960U);
        undo_to_level(0); // not a restart: a dive begins right after one, so the Luby sequence goes on from there
        (void)engine_.propagate();
        since_restart_ = 0;
        begin_segment();
      }

      // The next fixing of a dive, as decision `d`: the first variable left to fix whose domain still holds its value
      // in the best solution; false once none is left.
      constexpr bool next_fixing(decision& d)
      {
        if (!diving_) {
          return false;
        }
        const domain_store& dom {engine_.domains()};
        while (dive_pos_ < dive_vars_.size()) {
          const std::uint32_t x {dive_vars_[dive_pos_++]};
          if (!dom.fixed(x) && dom.contains(x, incumbent_[x])) {
            d.var   = x;
            d.value = incumbent_[x];
            return true;
          }
        }
        return false;
      }

      constexpr void save_solution_phases()
      {
        if (lns_) {
          incumbent_     = values();
          dive_improved_ = diving_;
        }
        if (!uses_activity_) {
          return;
        }
        const domain_store& d {engine_.domains()};
        for (std::uint32_t x {0}; x < d.var_count(); ++x) {
          if (engine_.canonical(x) == x) {
            saved_val_[x]     = d.min(x);
            has_saved_val_[x] = 1;
          }
        }
      }

      [[nodiscard]] constexpr bool is_better(std::uint32_t      x,
                                             std::uint32_t      best,
                                             std::uint64_t      best_size,
                                             std::int64_t       best_min,
                                             std::int64_t       best_max,
                                             double             best_act,
                                             variable_selection sel,
                                             bool               tie_by_id) const noexcept
      {
        const domain_store& d {engine_.domains()};
        if (sel == variable_selection::input_order) {
          return x < best;
        }
        if (sel == variable_selection::first_fail) {
          const std::uint64_t sz {d.heuristic_size(x)};
          return sz < best_size || (tie_by_id && sz == best_size && x < best);
        }
        if (sel == variable_selection::anti_first_fail) {
          const std::uint64_t sz {d.heuristic_size(x)};
          return sz > best_size || (tie_by_id && sz == best_size && x < best);
        }
        if (sel == variable_selection::smallest) {
          const std::int64_t lo {d.min(x)};
          return lo < best_min || (tie_by_id && lo == best_min && x < best);
        }
        if (sel == variable_selection::largest) {
          const std::int64_t hi {d.max(x)};
          return hi > best_max || (tie_by_id && hi == best_max && x < best);
        }
        const std::uint64_t sz  {d.heuristic_size(x)};
        const double        act {var_activity_[x]};
        const double        lhs {static_cast<double>(sz) * best_act};
        const double        rhs {static_cast<double>(best_size) * act};
        return lhs < rhs || (tie_by_id && lhs == rhs && x < best);
      }

      [[nodiscard]] constexpr std::uint32_t select_from_pool(std::vector<std::uint32_t>& pool,
                                                             std::size_t&                end,
                                                             variable_selection          sel) noexcept
      {
        const domain_store& d         {engine_.domains()};
        std::uint32_t       best      {no_prop};
        std::uint64_t       best_size {0};
        std::int64_t        best_min  {0};
        std::int64_t        best_max  {0};
        double              best_act  {1.0};
        for (std::size_t i {0}; i < end;) {
          const std::uint32_t x {pool[i]};
          if (d.fixed(x)) {
            if (uses_activity_) {
              saved_val_[x]     = d.min(x);
              has_saved_val_[x] = 1;
            }
            --end;
            pool[i]   = pool[end];
            pool[end] = x;
            continue;
          }
          ++i;
          if (best == no_prop || is_better(x, best, best_size, best_min, best_max, best_act, sel, true)) {
            best = x;
            if (sel == variable_selection::first_fail || sel == variable_selection::anti_first_fail
                || sel == variable_selection::dom_wdeg) {
              best_size = d.heuristic_size(x);
            }
            if (sel == variable_selection::smallest) {
              best_min = d.min(x);
            }
            else if (sel == variable_selection::largest) {
              best_max = d.max(x);
            }
            else if (sel == variable_selection::dom_wdeg) {
              best_act = var_activity_[x];
            }
          }
        }
        return best;
      }

      [[nodiscard]] constexpr std::uint32_t select_from_group(const compiled_group& g,
                                                              std::size_t&          pos) noexcept
      {
        const domain_store& d {engine_.domains()};
        while (pos < g.vars.size() && d.fixed(g.vars[pos])) {
          if (uses_activity_) {
            const std::uint32_t fx {g.vars[pos]};
            saved_val_[fx]     = d.min(fx);
            has_saved_val_[fx] = 1;
          }
          ++pos;
        }
        if (pos == g.vars.size()) {
          return no_prop;
        }
        if (g.variables == variable_selection::input_order) {
          return g.vars[pos];
        }
        std::uint32_t best      {g.vars[pos]};
        std::uint64_t best_size {d.heuristic_size(best)};
        std::int64_t  best_min  {d.min(best)};
        std::int64_t  best_max  {d.max(best)};
        double        best_act  {uses_activity_ ? var_activity_[best] : 1.0};
        if (g.variables == variable_selection::first_fail && best_size == 2U) {
          return best;
        }
        for (std::size_t i {pos + 1U}; i < g.vars.size(); ++i) {
          const std::uint32_t x {g.vars[i]};
          if (d.fixed(x)) {
            if (uses_activity_) {
              saved_val_[x]     = d.min(x);
              has_saved_val_[x] = 1;
            }
            continue;
          }
          if (is_better(x, best, best_size, best_min, best_max, best_act, g.variables, false)) {
            best      = x;
            best_size = d.heuristic_size(x);
            best_min  = d.min(x);
            best_max  = d.max(x);
            best_act  = uses_activity_ ? var_activity_[x] : 1.0;
            if (g.variables == variable_selection::first_fail && best_size == 2U) {
              return best;
            }
          }
        }
        return best;
      }

      [[nodiscard]] constexpr bool should_use_phase(variable_selection vars,
                                                    value_selection    vals) const noexcept
      {
        return learning_ && vars == variable_selection::dom_wdeg && vals != value_selection::random
               && vals != value_selection::split && vals != value_selection::reverse_split;
      }

      [[nodiscard]] constexpr std::uint32_t select(value_selection& val_sel,
                                                   bool&            use_phase) noexcept
      {
        while (active_group_ < groups_.size()) {
          const compiled_group& g {groups_[active_group_]};
          const std::uint32_t   x {select_from_group(g, group_pos_)};
          if (x != no_prop) {
            val_sel   = g.values;
            use_phase = should_use_phase(g.variables, g.values);
            return x;
          }
          ++active_group_;
          group_pos_ = 0;
        }
        val_sel   = options_.values;
        use_phase = should_use_phase(options_.variables, options_.values);
        return select_from_pool(active_vars_, active_end_, options_.variables);
      }

      [[nodiscard]] constexpr decision choose(std::uint32_t   x,
                                              value_selection vals,
                                              bool            use_phase)
      {
        const domain_store& d {engine_.domains()};
        decision            out;
        out.var = x;
        if (use_phase && has_saved_val_[x] != 0U && d.contains(x, saved_val_[x])) {
          out.value = saved_val_[x];
          return out;
        }
        switch (vals) {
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
          case value_selection::reverse_split:
            out.split = true;
            out.upper = true;
            out.value = floor_div(d.min(x) + d.max(x), 2) + 1;
            break;
          case value_selection::median:
            out.value = d.nth(x, (d.size(x) - 1U) / 2U); // the exact size: heuristic_size saturates
            break;
          default:                                       // value_selection::random
            out.value = d.nth(x, random_.below(d.size(x)));
            break;
        }
        return out;
      }

      detail::engine              engine_;
      solve_options               options_;
      splitmix64                  random_;
      std::vector<double>         var_activity_;
      double                      var_inc_       {1.0};
      std::vector<std::int64_t>   saved_val_;
      std::vector<std::uint8_t>   has_saved_val_;
      std::vector<std::uint32_t>  active_vars_;
      std::size_t                 active_end_    {0};
      std::vector<compiled_group> groups_;
      std::size_t                 active_group_  {0};
      std::size_t                 group_pos_     {0};
      std::vector<decision>       frames_;
      statistics                  stats_;
      std::uint64_t               since_restart_ {0};
      std::uint32_t               obj_level_     {0};
      bool                        rebound_       {false};       // a bound from elsewhere is still to propagate
      bool                        uses_activity_ {false};
      bool                        restarts_      {false};
      bool                        learning_      {false};
      bool                        started_       {false};
      bool                        at_solution_   {false};
      bool                        lns_           {false};
      bool                        diving_        {false};
      std::vector<std::int64_t>   incumbent_;                   // the values of the best solution, by variable
      std::vector<std::uint32_t>  dive_vars_;                   // the variables the dive fixes, in order
      std::size_t                 dive_pos_      {0};           // the next of them to fix
      std::size_t                 dive_fixed_    {0};           // the frames that are fixings
      std::uint64_t               dive_start_    {0};           // the failures when the dive began
      std::uint64_t               dive_end_      {0};           // and when it ends
      std::uint64_t               share_start_   {0};           // the failures when the dives' share last changed
      std::uint64_t               dive_spent_    {0};           // the failures spent in dives since then
      std::uint64_t               fix_rate_      {512};         // the part of the variables a dive fixes, in 1/1024
      std::uint64_t               dive_ratio_    {255};         // the complete search's failures per dive failure
      std::uint64_t               stale_dives_   {0};           // dives in a row that found no better solution
      bool                        dive_improved_ {false};       // the dive found a better solution
    };

    //! \brief The former name of `tree_search`; new code uses the public `logical::csp::searcher`.
    using searcher = tree_search;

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

  //! \brief What a `searcher` is for: one solution (an optimal one when the model has an objective), or every one.
  enum class search_goal : std::uint8_t
  {
    solve,     //!< `searcher::run`.
    enumerate, //!< `searcher::next_solution` (the objective, if any, ignored; no restart).
  };

  /*!
   * \brief A search that can be run in slices: each call goes on from where the last one stopped, so that a caller
   *        can check for an interruption between slices without starting over.
   *
   *        The searcher owns everything it needs (the model is copied into its engine), and keeps the best solution
   *        and the objective bound from one slice to the next.
   *
   *        \code
   *        logical::csp::searcher s {m, options};
   *        while (!s.finished()) {
   *          (void)s.run(10000); // ten thousand decisions at most, then back to the caller
   *        }
   *        const logical::csp::result& r {s.best()};
   *        \endcode
   */
  class searcher
  {
  public:

    /*!
     * \brief A search of \p m under \p options, for \p goal.
     * \throws std::invalid_argument if `options.restart_scale` or `options.lns_fails` is zero.
     */
    constexpr explicit searcher(const model&         m,
                                const solve_options& options = {},
                                search_goal          goal    = search_goal::solve)
      : search_ {m, options, goal == search_goal::solve}, options_ {options}, goal_ {goal},
        objective_ {m.objective()}, has_objective_ {m.has_objective() && goal == search_goal::solve},
        var_count_ {m.var_count()},
        maximizing_ {m.maximizing()}
    {}

    /*!
     * \brief Searches for at most \p slice_nodes more decisions toward the answer of `solve`, with optional stop.
     * \param slice_nodes   The decisions of this call at most.
     * \param stop          The stop flag, polled at every decision.
     * \param each_solution Also returns after each better solution of an optimisation, so that every one can be
     *                      reported (the solutions a call finds otherwise leave only the last in `best()`).
     * \return `satisfiable` with a solution (for an optimisation, the best so far), `optimal`, `unsatisfiable`, or
     *         `unknown`; the answer is final once `finished()`, otherwise the slice ended (or, with \p each_solution,
     *         a better solution was found) and `run` goes on.
     * \throws std::invalid_argument if the searcher is for an enumeration.
     */
    constexpr status run(std::uint64_t slice_nodes          = unlimited,
                         stop_flag     stop                 = nullptr,
                         bool          each_solution        = false)
    {
      require(search_goal::solve, "logical::csp::searcher::run: the searcher is for an enumeration");
      // One end for the whole call: a better solution goes on within the slice, never starts a new one.
      const std::uint64_t end {slice_end(slice_nodes)};
      while (!finished_) {
        const detail::step s {search_.next(end, stop)};
        if (s == detail::step::solution) {
          search_.found();
          best_.values = search_.values();
          best_.status = status::satisfiable;
          incumbent_   = true;
          if (!has_objective_) {
            finished_ = true;
            break;
          }
          best_.objective = objective_.constant;
          for (const term& t : objective_.terms) {
            best_.objective += t.coef * best_.values[t.x.id];
          }
          outside_ = false; // a solution beats every bound the search was given
          tighten(best_.objective);
          if (each_solution) {
            break;
          }
          continue;
        }
        if (s == detail::step::exhausted) {
          finished_    = true;
          // A satisfaction search stops at its first solution; after `improve_on`, `unsatisfiable` means that no
          // solution beats the bound given.
          best_.status = incumbent_ && !outside_ ? status::optimal : status::unsatisfiable;
        }
        else if (s == detail::step::limit) {
          finished_    = true;
          best_.status = incumbent_ ? status::satisfiable : status::unknown;
        }
        else {
          // s == detail::step::paused: the slice ended, search continues
          best_.status = incumbent_ ? status::satisfiable : status::unknown;
        }
        break;
      }
      best_.stats = search_.stats();
      return best_.status;
    }

    /*!
     * \brief Searches for at most \p slice_nodes more decisions toward the next solution of an enumeration.
     * \return `satisfiable` with a new solution in `solution()`; `unsatisfiable` when every solution has been listed;
     *         `unknown` when the slice ended (the search goes on) or, once `finished()`, a budget ran out or
     *         `max_solutions` solutions were listed.
     * \throws std::invalid_argument if the searcher is for a solve.
     */
    constexpr status next_solution(std::uint64_t slice_nodes          = unlimited,
                                   stop_flag     stop                 = nullptr)
    {
      require(search_goal::enumerate, "logical::csp::searcher::next_solution: the searcher is for a solve");
      if (finished_) {
        return exhausted_ ? status::unsatisfiable : status::unknown;
      }
      if (search_.stats().solutions >= options_.max_solutions) {
        finished_ = true;
        return status::unknown;
      }
      const detail::step s {search_.next(slice_end(slice_nodes), stop)};
      if (s == detail::step::solution) {
        search_.found();
        solution_ = search_.values();
        return status::satisfiable;
      }
      finished_  = s != detail::step::paused;
      exhausted_ = s == detail::step::exhausted;
      return exhausted_ ? status::unsatisfiable : status::unknown;
    }

    /*!
     * \brief From now on, only solutions strictly better than \p objective (above it when maximising, below it
     *        otherwise): a bound known from elsewhere, such as another search of the same model (`portfolio`).
     *
     *        Does nothing without an objective, once the search is over, or when \p objective is no better than the
     *        bound the search already has. If the search then ends without a better solution, its status is
     *        `unsatisfiable`: no solution beats \p objective (which proves the solution that reached it optimal).
     *        With \p values, the solution that reached \p objective (one value per variable of the model), the
     *        search also takes it as its best solution: the centre of its next neighbourhood dives (`lns`) and the
     *        values it tries first; `best()` stays its own.
     * \param objective The objective value of a solution of the same model.
     * \param values    That solution's values, or empty.
     * \throws std::invalid_argument If \p values is neither empty nor one value per variable.
     */
    constexpr void improve_on(std::int64_t                     objective,
                              const std::vector<std::int64_t>& values = {})
    {
      if (!values.empty() && values.size() != var_count_) {
        throw std::invalid_argument("logical::csp::searcher::improve_on: one value per variable");
      }
      if (!has_objective_ || finished_ || (bounded_ && (maximizing_ ? objective <= bound_ : objective >= bound_))) {
        return;
      }
      outside_ = true;
      tighten(objective);
      search_.rebound();
      if (!values.empty()) {
        search_.adopt(values);
      }
    }

    //! \brief Whether the search is over: its answer is final.
    [[nodiscard]] constexpr bool finished() const noexcept
    {
      return finished_;
    }

    //! \brief Whether an enumeration listed every solution.
    [[nodiscard]] constexpr bool exhausted() const noexcept
    {
      return exhausted_;
    }

    //! \brief The answer of a solve so far: its status, best solution, objective and statistics.
    [[nodiscard]] constexpr const result& best() const noexcept
    {
      return best_;
    }

    //! \brief The last solution `next_solution` found.
    [[nodiscard]] constexpr const std::vector<std::int64_t>& solution() const noexcept
    {
      return solution_;
    }

    //! \brief What the search did so far.
    [[nodiscard]] constexpr statistics stats() const noexcept
    {
      return search_.stats();
    }

  private:

    constexpr void require(search_goal goal,
                           const char* message) const
    {
      if (goal_ != goal) {
        throw std::invalid_argument(message);
      }
    }

    // Bounds the objective strictly beyond `objective`, a value no worse than the current bound.
    constexpr void tighten(std::int64_t objective)
    {
      bound_   = objective;
      bounded_ = true;
      const std::int64_t internal {objective - objective_.constant};
      search_.engine().bound_objective(maximizing_ ? -internal - 1 : internal - 1);
    }

    // The node count at which the slice ends.
    [[nodiscard]] constexpr std::uint64_t slice_end(std::uint64_t slice_nodes) const noexcept
    {
      const std::uint64_t nodes {search_.stats().nodes};
      return slice_nodes >= unlimited - nodes ? unlimited : nodes + slice_nodes;
    }

    detail::tree_search       search_;
    solve_options             options_;
    search_goal               goal_;
    linear_expr               objective_;
    bool                      has_objective_;
    std::size_t               var_count_;
    bool                      maximizing_;
    result                    best_;
    std::vector<std::int64_t> solution_;
    bool                      incumbent_ {false}; // a model without variables has an empty solution
    bool                      finished_  {false};
    bool                      exhausted_ {false};
    std::int64_t              bound_     {0};     // the objective solutions must beat, once `bounded_`
    bool                      bounded_   {false};
    bool                      outside_   {false}; // `bound_` came from `improve_on`, beyond the best solution found
  };

  /*!
   * \brief Solves \p m: finds a solution, or, when the model has an objective, an optimal one (by branch and bound:
   *        each solution found bounds the objective strictly for the rest of the search). `searcher::run` in one
   *        slice.
   * \param m       The model.
   * \param options The heuristics and the budgets.
   * \return The status, the best solution found, its objective value and the statistics.
   * \throws std::invalid_argument if `options.restart_scale` or `options.lns_fails` is zero.
   */
  [[nodiscard]] constexpr result solve(const model&         m,
                                       const solve_options& options = {})
  {
    searcher s {m, options};
    (void)s.run();
    return s.best();
  }

  /*!
   * \brief Every solution of \p m (the objective, if any, ignored), up to `options.max_solutions`: `searcher`'s
   *        `next_solution` until it answers otherwise than `satisfiable`.
   *
   *        Restarts are not used: each solution is listed once.
   * \param m       The model.
   * \param options The heuristics, the budgets and the number of solutions to stop at.
   * \return The solutions, whether the search space was exhausted, and the statistics.
   * \throws std::invalid_argument if `options.restart_scale` or `options.lns_fails` is zero.
   */
  [[nodiscard]] constexpr enumeration solve_all(const model&         m,
                                                const solve_options& options = {})
  {
    searcher    s {m, options, search_goal::enumerate};
    enumeration out;
    while (s.next_solution() == status::satisfiable) {
      out.solutions.push_back(s.solution());
    }
    out.exhausted = s.exhausted();
    if (!out.solutions.empty()) {
      out.status = status::satisfiable;
    }
    else {
      out.status = out.exhausted ? status::unsatisfiable : status::unknown;
    }
    out.stats = s.stats();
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
      out.push_back(e.domains().values(e.canonical(x)));
    }
    return out;
  }
} // namespace logical::csp

#endif // LOGICAL_CSP_SEARCH_HPP

/*!
 * \file engine.hpp
 * \brief The propagation engine of the constraint solver: the model's constraints compiled into propagators, woken by
 *        domain events and run to a fixed point, with lazy clause generation (1-UIP conflict analysis, learnt atom
 *        nogoods on two watched atoms, and backtrackable propagation trail).
 *
 *        Its one key idea: a propagator is a plain record (a kind, its variables and integers in shared pools)
 *        dispatched by a `switch`, with no virtual call or function object, so that the whole engine is a literal
 *        type the compiler can run. Equivalent variables (`x == y`) are unified at compile time, Boolean clauses and
 *        learnt atom nogoods run on dedicated watched-literal lists with blocking literals, each remaining variable
 *        lists the propagators to wake and the event each waits for, and the queue has four priority bands, cheap
 *        propagators first. During conflict-driven solving, domain changes record lazy reasons on the propagation
 *        trail and conflict analysis walks backward undoing the trail to the exact state of each inference, computing
 *        a 1-UIP asserting nogood clause.
 */
#ifndef LOGICAL_CSP_ENGINE_HPP
#define LOGICAL_CSP_ENGINE_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <numeric>
#include <vector>

#include "../core/bitset.hpp"
#include "../graph/basic_graph.hpp"
#include "../graph/matching.hpp"
#include "domain.hpp"
#include "model.hpp"

namespace logical::csp::detail {

  //! \brief The kind of a propagator.
  enum class prop_kind : std::uint8_t
  {
    linear_le,            //!< `Σ a·x <= rhs`.
    linear_eq,            //!< `Σ a·x == rhs` (bounds consistency).
    linear_eq_domain,     //!< `Σ a·x == rhs` (domain consistency for binary/ternary linear equalities).
    linear_ne,            //!< `Σ a·x != rhs`.
    reified_linear,       //!< `b ↔ (Σ a·x rel rhs)` or `b → (…)`.
    all_different_value,  //!< all_different by value elimination.
    all_different_domain, //!< all_different by Régin's filtering.
    all_different_bounds, //!< all_different by Hall intervals.
    element,              //!< `y = values[x - rhs]`.
    var_element,          //!< `y = xs[x - rhs]`.
    table,                //!< Compact-table.
    clause,               //!< A clause over Booleans.
    minimum,              //!< `y = min(xs)`.
    maximum,              //!< `y = max(xs)`.
    abs,                  //!< `y = |x|`.
    times,                //!< `z = x·y`.
  };

  //! \brief The events a watch waits for, as a mask over a change: any removal, a bound move, fixing.
  inline constexpr std::uint8_t on_domain    {1};
  inline constexpr std::uint8_t on_bounds    {2};
  inline constexpr std::uint8_t on_fix       {4};
  //! \brief The watches a bound move wakes, and those fixing wakes: each event includes the weaker ones.
  inline constexpr std::uint8_t bound_events {3};
  inline constexpr std::uint8_t fix_events   {7};

  //! \brief No propagator.
  inline constexpr std::uint32_t no_prop {~std::uint32_t {0}};

  //! \brief Atomic domain relation used in lazy clause generation.
  enum class atom_op : std::uint8_t
  {
    ge, //!< `var >= val`.
    le, //!< `var <= val`.
    eq, //!< `var == val`.
    ne, //!< `var != val`.
  };

  //! \brief An atomic constraint on one canonical variable.
  struct atom
  {
    std::uint32_t var {0};
    atom_op       op  {atom_op::eq};
    std::int64_t  val {0};

    [[nodiscard]] constexpr bool operator==(const atom& o) const noexcept
    {
      return var == o.var && op == o.op && val == o.val;
    }
  };

  //! \brief What produced a domain reduction on the propagation trail.
  enum class reason_kind : std::uint8_t
  {
    decision,      //!< A branching decision.
    propagator,    //!< A model propagator in `props_`.
    learnt_clause, //!< A learnt nogood clause in `learnts_`.
  };

  //! \brief One recorded domain reduction on the propagation trail for lazy conflict explanation.
  struct trail_event
  {
    std::uint32_t var            {0};
    atom_op       op             {atom_op::eq};
    std::int64_t  val            {0};
    std::uint32_t level          {0};
    reason_kind   rkind          {reason_kind::decision};
    std::uint32_t reason_id      {no_prop};
    std::uint32_t aux            {0};
    std::size_t   store_before   {0};
    std::size_t   store_after    {0};
    std::int64_t  old_min        {0};
    std::int64_t  old_max        {0};
    std::uint32_t prev_var_event {no_prop};
  };

  //! \brief Header of one learnt disjunctive nogood clause whose literals live in `learnt_pool_[begin, begin + size)`.
  struct learnt_header
  {
    std::size_t   begin    {0};
    std::uint32_t size     {0};
    std::uint32_t lbd      {0};
    double        activity {0.0};
    bool          glue     {false};
    bool          deleted  {false};
  };

  //! \brief Watcher for an integer or Boolean atom inside a learnt clause.
  struct atom_watch
  {
    std::uint32_t clause_id {0};
    bool          is_binary {false};
    atom          watched   {};
    atom          blocker   {};
  };

  //! \brief Result of 1-UIP conflict analysis.
  struct conflict_analysis
  {
    bool          unsat          {false};   //!< True if conflict resolved to level 0 (problem unsatisfiable).
    std::uint32_t backjump_level {0};       //!< Target decision level to backjump to.
    std::uint32_t clause_id      {no_prop}; //!< Learnt clause index (`no_prop` for a root unit).
    atom          assert_atom    {};        //!< The asserting UIP literal to enforce at `backjump_level`.
  };

  //! \brief One propagator: its kind and the ranges of its variables and integers in the engine's pools.
  struct propagator
  {
    prop_kind     kind       {prop_kind::linear_le};     //!< What it filters.
    relation      rel        {relation::less_equal};     //!< The comparison (linear kinds).
    reification   mode       {reification::equivalence}; //!< The tie to `b` (reified linear).
    std::uint8_t  band       {0};                        //!< Its priority band, 0 (cheapest, first) to 3.
    bool          idempotent {false};                    //!< Whether one run reaches its own fixed point (no self-wake).
    std::uint32_t b          {0};                        //!< The Boolean of a reified linear constraint.
    std::uint32_t aux        {0};                        //!< Index into auxiliary data (`tables_` or `elements_`).
    std::size_t   state      {0};                        //!< First word or slot of state.
    std::int64_t  rhs        {0};                        //!< The right-hand side (linear kinds; element offset; objective bound).
    std::size_t   vars_begin {0};                        //!< Its first variable in the engine's pool.
    std::size_t   vars_end   {0};                        //!< One past its last variable.
    std::size_t   data_begin {0};                        //!< Its first integer (coefficient, offset, value, polarity) in the pool.
    std::size_t   data_end   {0};                        //!< One past its last integer.
  };

  //! \brief A propagator waiting on a variable for some events.
  struct watch
  {
    std::uint32_t prop   {0}; //!< The propagator.
    std::uint8_t  events {0}; //!< `on_domain`, `on_bounds` or `on_fix`.
  };

  //! \brief A clause watcher indexed by a falsified Boolean literal, carrying the other watched literal as blocker.
  struct lit_watch
  {
    std::uint32_t prop    {0}; //!< The clause propagator.
    std::uint32_t blocker {0}; //!< Cached other watched literal `(var << 1) | polarity`.
  };

  //! \brief Column mapping from domain values to support-bitset row indices in a compact-table propagator.
  struct table_column
  {
    bool                       dense {true};
    std::int64_t               low   {0};
    std::int64_t               high  {0};
    std::vector<std::uint32_t> dense_rows;
    std::vector<std::int64_t>  sparse_vals;
    std::vector<std::uint32_t> sparse_rows;
  };

  //! \brief The data of a compact-table propagator.
  struct table_data
  {
    std::size_t                words           {0};
    std::size_t                kept            {0};
    std::size_t                live_begin      {0};
    std::size_t                limit_state     {0};
    std::size_t                last_size_begin {0};
    std::vector<table_column>  cols;
    std::vector<std::uint64_t> supports;
    std::vector<std::size_t>   active;
    std::vector<std::size_t>   residue;
  };

  //! \brief Pre-sorted `(value, 0-based index)` pairs for an `element` propagator.
  struct element_data
  {
    std::vector<std::pair<std::int64_t, std::int64_t>> pairs;
  };

  //! \brief Whether a constraint holds, fails or is open under the current domains.
  enum class truth : std::uint8_t
  {
    open,  //!< Either way, depending on the free variables.
    holds, //!< Entailed.
    fails, //!< Disentailed.
  };

  /*!
   * \brief The domains of a model's variables and its constraints as propagators, with the queue that runs them and
   *        optional lazy clause generation.
   */
  class engine
  {
  public:

    //! \brief Compiles \p m: unifies equivalent variables, compiles each constraint into a propagator, and queues all.
    constexpr explicit engine(const model& m)
      : store_ {m.domains()}, watches_(m.var_count()), lit_watches_(m.var_count() * 2U),
        learnt_bool_watches_(m.var_count() * 2U),
        learnt_int_watches_ {std::vector<std::vector<atom_watch>>(m.var_count()),
                             std::vector<std::vector<atom_watch>>(m.var_count()),
                             std::vector<std::vector<atom_watch>>(m.var_count()),
                             std::vector<std::vector<atom_watch>>(m.var_count())},
        learnt_int_queued_(m.var_count() * 4U, 0), int_watch_mask_(m.var_count(), 0), rep_(m.var_count()),
        is_bool_(m.var_count(), 0),
        var_event_head_(m.var_count(), no_prop), root_min_(m.var_count(), 0), root_max_(m.var_count(), 0),
        conflict_var_mark_(m.var_count(), 0), in_conflict_mark_(m.var_count(), 0), min_mark_(m.var_count(), 0)
    {
      for (std::uint32_t x {0}; x < m.var_count(); ++x) {
        rep_[x] = x;
      }
      unify_equivalences(m);
      for (std::uint32_t x {0}; x < m.var_count(); ++x) {
        if (rep_[x] == x && store_.min(x) >= 0 && store_.max(x) <= 1) {
          is_bool_[x] = 1;
        }
      }
      for (const constraint& c : m.constraints()) {
        compile(c);
      }
      if (m.has_objective()) {
        constraint c;
        c.kind = constraint_kind::linear;
        c.rel  = relation::less_equal;
        c.rhs  = linear_limit;
        for (const term& t : m.objective().terms) {
          c.vars.push_back(t.x.id);
          c.data.push_back(m.maximizing() ? -t.coef : t.coef);
        }
        const constraint remapped {remap_linear(c)};
        objective_ = add_prop(remapped, prop_kind::linear_le, 1, true);
        watch_all(objective_, on_bounds);
      }
      queued_.assign(props_.size(), 1);
    }

    //! \brief The domains.
    [[nodiscard]] constexpr const domain_store& domains() const noexcept
    {
      return store_;
    }

    //! \brief The canonical representative of variable `x` after equivalence merging.
    [[nodiscard]] constexpr std::uint32_t canonical(std::uint32_t x) const noexcept
    {
      return rep_[x];
    }

    //! \brief The number of propagators.
    [[nodiscard]] constexpr std::size_t prop_count() const noexcept
    {
      return props_.size();
    }

    //! \brief The number of propagator runs so far.
    [[nodiscard]] constexpr std::uint64_t propagations() const noexcept
    {
      return propagations_;
    }

    //! \brief The propagator whose run failed last, or `no_prop` before any failure.
    [[nodiscard]] constexpr std::uint32_t failed_prop() const noexcept
    {
      return failed_;
    }

    //! \brief The propagators watching `x`, with their events.
    [[nodiscard]] constexpr const std::vector<watch>& watches(std::uint32_t x) const noexcept
    {
      return watches_[x];
    }

    //! \brief Calls `fn(x)` for every variable in propagator `p`'s scope (including `p.b` for reified linear).
    template <typename Fn>
    constexpr void for_each_prop_var(std::uint32_t p,
                                     Fn            fn) const
    {
      const propagator& prop {props_[p]};
      for (std::size_t i {prop.vars_begin}; i < prop.vars_end; ++i) {
        fn(vars_[i]);
      }
      if (prop.kind == prop_kind::reified_linear) {
        fn(prop.b);
      }
    }

    //! \brief The variables touched during the most recent conflict analysis.
    [[nodiscard]] constexpr const std::vector<std::uint32_t>& conflict_vars() const noexcept
    {
      return conflict_vars_;
    }

    //! \brief The objective's propagator (`Σ c·x <= bound`), or `no_prop`.
    [[nodiscard]] constexpr std::uint32_t objective() const noexcept
    {
      return objective_;
    }

    //! \brief Tightens the objective to `Σ c·x <= bound` for the rest of the search (never undone) and queues it.
    constexpr void bound_objective(std::int64_t bound)
    {
      props_[objective_].rhs = bound;
      enqueue(objective_);
    }

    //! \brief Snapshots root bounds after initial propagation and enables lazy clause recording when `enable` is true.
    constexpr void finish_root(bool enable_learning) noexcept
    {
      for (std::uint32_t x {0}; x < store_.var_count(); ++x) {
        if (rep_[x] == x) {
          root_min_[x] = store_.min(x);
          root_max_[x] = store_.max(x);
        }
      }
      recording_ = enable_learning;
    }

    //! \brief Sets the current search decision level.
    constexpr void set_level(std::uint32_t level) noexcept
    {
      decision_level_ = level;
    }

    //! \brief The current position of the propagation trail.
    [[nodiscard]] constexpr std::size_t prop_trail_mark() const noexcept
    {
      return prop_trail_.size();
    }

    //! \brief Records and applies a branching decision atom at the current decision level.
    constexpr void decide(atom a)
    {
      cur_rkind_ = reason_kind::decision;
      cur_rid_   = no_prop;
      (void)enforce_atom(a, 0);
    }

    //! \brief Enforces the asserting literal of a newly learnt clause (or root unit when `cid == no_prop`).
    constexpr bool assert_learnt(std::uint32_t cid,
                                 atom          a)
    {
      cur_rkind_ = cid == no_prop ? reason_kind::decision : reason_kind::learnt_clause;
      cur_rid_   = cid;
      return enforce_atom(a, 0);
    }

    //! \brief Undoes the propagation trail back to `prop_pos` and the domain store back to `store_pos`, setting level.
    constexpr void undo_to(std::size_t   store_pos,
                           std::size_t   prop_pos,
                           std::uint32_t level) noexcept
    {
      for (std::size_t i {prop_trail_.size()}; i > prop_pos; --i) {
        const trail_event& e {prop_trail_[i - 1U]};
        var_event_head_[e.var] = e.prev_var_event;
      }
      prop_trail_.resize(prop_pos);
      store_.undo(store_pos);
      decision_level_ = level;
      clear_queues();
    }

    //! \brief Queues propagator `p` unless it is queued already.
    constexpr void enqueue(std::uint32_t p)
    {
      if (queued_[p] == 0U) {
        queued_[p] = 1;
        const std::uint8_t band {props_[p].band};
        queue_[band].push_back(p);
        active_bands_ |= static_cast<std::uint8_t>(1U << band);
      }
    }

    //! \brief Runs the queued propagators and watched clauses to a fixed point; false on failure.
    constexpr bool propagate()
    {
      if (root_unsat_) {
        clear_queues();
        return false;
      }
      while (true) {
        if (clause_head_ < clause_queue_.size()) {
          if (!propagate_clauses()) {
            clear_queues();
            return false;
          }
          continue;
        }
        if (active_learnts_ > 0U
            && (learnt_bool_head_ < learnt_bool_queue_.size() || learnt_int_head_ < learnt_int_queue_.size())) {
          if (!propagate_learnts()) {
            clear_queues();
            return false;
          }
          continue;
        }
        if (active_bands_ == 0U) {
          return true;
        }
        const auto          band {static_cast<std::size_t>(std::countr_zero(active_bands_))};
        const std::uint32_t p    {queue_[band][head_[band]++]};
        if (head_[band] == queue_[band].size()) {
          queue_[band].clear();
          head_[band]    = 0;
          active_bands_ &= static_cast<std::uint8_t>(~(1U << band));
        }
        queued_[p]     = 0;
        current_       = p;
        cur_rkind_     = reason_kind::propagator;
        cur_rid_       = p;
        fail_has_atom_ = false;
        ++propagations_;
        const bool ok {run(props_[p])};
        current_ = no_prop;
        if (!ok) {
          failed_ = p;
          if (!fail_has_atom_) {
            fail_rkind_ = reason_kind::propagator;
            fail_rid_   = p;
          }
          clear_queues();
          return false;
        }
      }
    }

    //! \brief Performs 1-UIP conflict analysis on the current conflict, learns the resulting nogood clause, and
    //!        returns the backjump level and asserting atom (or `unsat` when resolved to level 0).
    [[nodiscard]] constexpr conflict_analysis analyze_conflict()
    {
      conflict_vars_.clear();
      ++conflict_stamp_;
      cur_atoms_.clear();
      prev_atoms_.clear();
      std::uint32_t analyze_level {decision_level_};

      // Extract initial conflict antecedents (all currently TRUE in `store_`).
      raw_lits_.clear();
      if (fail_has_atom_) {
        raw_lits_.push_back(negate_canon(fail_atom_));
        explain_reason(fail_rkind_, fail_rid_, fail_aux_, fail_atom_, fail_atom_, raw_lits_);
      }
      else {
        explain_direct_conflict(fail_rkind_, fail_rid_, fail_aux_, raw_lits_);
      }
      if (fail_rkind_ == reason_kind::learnt_clause) {
        bump_learnt_activity(fail_rid_);
      }
      for (const atom a : raw_lits_) {
        add_conflict_atom(a, analyze_level);
      }

      // Walk backward along `prop_trail_`, undoing each event before explaining it so `store_` matches the exact
      // state when the event was inferred.
      while (true) {
        if (cur_atoms_.empty()) {
          if (prev_atoms_.empty()) {
            return conflict_analysis {.unsat = true};
          }
          std::uint32_t max_lvl {0};
          for (const prev_atom& pa : prev_atoms_) {
            max_lvl = std::max(max_lvl, pa.level);
          }
          analyze_level = max_lvl;
          std::size_t write {0};
          for (std::size_t i {0}; i < prev_atoms_.size(); ++i) {
            if (prev_atoms_[i].level == analyze_level) {
              cur_atoms_.push_back(prev_atoms_[i].a);
            }
            else {
              prev_atoms_[write++] = prev_atoms_[i];
            }
          }
          prev_atoms_.resize(write);
          std::size_t target {prop_trail_.size()};
          while (prop_trail_[target - 1U].level > analyze_level) {
            --target;
          }
          undo_events_to(target);
        }
        if (cur_atoms_.size() == 1U) {
          break;
        }
        {
          std::size_t target {prop_trail_.size()};
          while (prop_trail_[target - 1U].rkind != reason_kind::decision
                 && in_conflict_mark_[prop_trail_[target - 1U].var] != conflict_stamp_) {
            --target;
          }
          undo_events_to(target);
        }
        const trail_event e {prop_trail_[prop_trail_.size() - 1U]};
        var_event_head_[e.var] = e.prev_var_event;
        prop_trail_.pop_back();
        store_.undo(e.store_before);
        if (e.rkind == reason_kind::decision) {
          // Every non-decision event at `analyze_level` has been resolved, so every atom in `cur_atoms_` is on `e.var`.
          // Since `cur_atoms_.size() >= 2` and `add_conflict_atom` keeps `cur_atoms_` subsumption-free under
          // `atom_implies`, no `eq` atom (nor any `le`/`ge` atom when `e.op == le`/`ge`) can remain alongside another
          // atom on `e.var`; `e` implies every remaining atom directly without bridging literals.
          cur_atoms_.clear();
          cur_atoms_.push_back(canon_atom(atom {.var = e.var, .op = e.op, .val = e.val}));
          break;
        }

        triggered_.clear();
        std::size_t keep {0};
        for (std::size_t i {0}; i < cur_atoms_.size(); ++i) {
          const atom a {cur_atoms_[i]};
          if (a.var == e.var && atom_truth(a) != truth::holds) {
            triggered_.push_back(a);
          }
          else {
            cur_atoms_[keep++] = a;
          }
        }
        cur_atoms_.resize(keep);
        if (triggered_.empty()) {
          continue;
        }
        if (is_bool_[e.var] != 0U) {
          in_conflict_mark_[e.var] = 0;
        }

        if (e.rkind == reason_kind::learnt_clause) {
          bump_learnt_activity(e.reason_id);
        }
        mark_conflict_var(e.var);

        raw_lits_.clear();
        std::size_t matched_count {0};
        atom        target_for_e  {.var = e.var, .op = e.op, .val = e.val};
        for (const atom trig : triggered_) {
          if (trig.op == atom_op::eq && e.op != atom_op::eq) {
            const atom g {.var = trig.var, .op = atom_op::ge, .val = trig.val};
            const atom l {.var = trig.var, .op = atom_op::le, .val = trig.val};
            if (atom_truth(g) == truth::holds) {
              raw_lits_.push_back(g);
            }
            else {
              bridge_event_to_atom(e, g, raw_lits_);
              ++matched_count;
              target_for_e = g;
            }
            if (atom_truth(l) == truth::holds) {
              raw_lits_.push_back(l);
            }
            else {
              bridge_event_to_atom(e, l, raw_lits_);
              ++matched_count;
              target_for_e = l;
            }
          }
          else {
            bridge_event_to_atom(e, trig, raw_lits_);
            ++matched_count;
            target_for_e = trig;
          }
        }
        const atom e_atom {.var = e.var, .op = e.op, .val = e.val};
        const bool can_lift {matched_count == 1U && target_for_e.op == e.op
                             && ((e.op == atom_op::ge && target_for_e.val <= e.val)
                                 || (e.op == atom_op::le && target_for_e.val >= e.val))};
        explain_reason(e.rkind, e.reason_id, e.aux, e_atom, can_lift ? target_for_e : e_atom, raw_lits_);
        for (const atom b : raw_lits_) {
          add_conflict_atom(b, analyze_level);
        }
      }

      const atom uip         {cur_atoms_[0]};
      const atom assert_lit  {negate_canon(uip)};
      mark_conflict_var(uip.var);

      if (!prev_atoms_.empty()) {
        minimize_conflict_atoms();
      }

      if (prev_atoms_.empty()) {
        decay_learnt_activity();
        return conflict_analysis {.unsat = false, .backjump_level = 0, .clause_id = no_prop, .assert_atom = assert_lit};
      }

      // Find the second-highest decision level (`bj_level`) and place one of its literals in slot 1.
      std::uint32_t bj_level {0};
      std::size_t   bj_idx   {0};
      for (std::size_t i {0}; i < prev_atoms_.size(); ++i) {
        if (prev_atoms_[i].level > bj_level) {
          bj_level = prev_atoms_[i].level;
          bj_idx   = i;
        }
      }
      if (bj_idx != 0U) {
        std::swap(prev_atoms_[0], prev_atoms_[bj_idx]);
      }

      // Compute LBD (distinct decision levels in the learnt clause) in O(|prev_atoms_|).
      if (level_mark_.size() <= decision_level_) {
        level_mark_.resize(decision_level_ + 1U, 0);
      }
      ++lbd_stamp_;
      std::uint32_t lbd {1};
      for (const prev_atom& pa : prev_atoms_) {
        if (level_mark_[pa.level] != lbd_stamp_) {
          level_mark_[pa.level] = lbd_stamp_;
          ++lbd;
        }
      }

      if (active_learnts_ >= reduce_limit_) {
        reduce_learnts();
      }
      const std::size_t pool_begin {learnt_pool_.size()};
      const auto        sz         {static_cast<std::uint32_t>(1U + prev_atoms_.size())};
      learnt_pool_.push_back(assert_lit);
      for (const prev_atom& pa : prev_atoms_) {
        learnt_pool_.push_back(negate_canon(pa.a));
      }
      const bool is_glue {sz == 2U || (lbd <= 2U && sz <= 10U)};
      const auto cid     {static_cast<std::uint32_t>(learnts_.size())};
      learnts_.push_back(learnt_header {
        .begin    = pool_begin,
        .size     = sz,
        .lbd      = lbd,
        .activity = clause_inc_,
        .glue     = is_glue,
        .deleted  = false,
      });
      ++active_learnts_;
      const bool bin {sz == 2U};
      attach_learnt_watch(cid, bin, learnt_pool_[pool_begin], learnt_pool_[pool_begin + 1U]);
      attach_learnt_watch(cid, bin, learnt_pool_[pool_begin + 1U], learnt_pool_[pool_begin]);

      decay_learnt_activity();
      return conflict_analysis {.unsat = false, .backjump_level = bj_level, .clause_id = cid, .assert_atom = assert_lit};
    }

    //! \brief Removes `v` from `x`'s domain, waking its watchers; false if the domain would empty.
    constexpr bool remove(std::uint32_t x,
                          std::int64_t  v,
                          std::uint32_t aux = 0)
    {
      const change c {store_.remove(x, v)};
      return c == change::none || finish_change(x, atom_op::ne, v, aux, c == change::failed ? 0U : store_.mark() - 1U, c);
    }

    //! \brief Removes from `x`'s domain every value below `lo`; false if the domain would empty.
    constexpr bool restrict_min(std::uint32_t x,
                                std::int64_t  lo,
                                std::uint32_t aux = 0)
    {
      const std::size_t mb {store_.mark()};
      const change      c  {store_.restrict_min(x, lo)};
      return c == change::none || finish_change(x, atom_op::ge, lo, aux, mb, c);
    }

    //! \brief Removes from `x`'s domain every value above `hi`; false if the domain would empty.
    constexpr bool restrict_max(std::uint32_t x,
                                std::int64_t  hi,
                                std::uint32_t aux = 0)
    {
      const std::size_t mb {store_.mark()};
      const change      c  {store_.restrict_max(x, hi)};
      return c == change::none || finish_change(x, atom_op::le, hi, aux, mb, c);
    }

    //! \brief Reduces `x`'s domain to `{v}`; false if `v` is not in it.
    constexpr bool assign(std::uint32_t x,
                          std::int64_t  v,
                          std::uint32_t aux = 0)
    {
      const std::size_t mb {store_.mark()};
      const change      c  {store_.assign(x, v)};
      return c == change::none || finish_change(x, atom_op::eq, v, aux, mb, c);
    }

    //! \brief The current position of the trail.
    [[nodiscard]] constexpr std::size_t mark() const noexcept
    {
      return store_.mark();
    }

    //! \brief Restores the domains to a trail position.
    constexpr void undo(std::size_t position) noexcept
    {
      store_.undo(position);
    }

  private:

    struct prev_atom
    {
      atom          a     {};
      std::uint32_t level {0};
    };

    // ---------------------------------------------------------------------------------------------------------------
    // Atomic helpers
    // ---------------------------------------------------------------------------------------------------------------

    [[nodiscard]] constexpr atom canon_atom(atom a) const noexcept
    {
      if (is_bool_[a.var] != 0U) {
        if (a.op == atom_op::ge && a.val == 1) {
          return atom {.var = a.var, .op = atom_op::eq, .val = 1};
        }
        if (a.op == atom_op::le && a.val == 0) {
          return atom {.var = a.var, .op = atom_op::eq, .val = 0};
        }
        if (a.op == atom_op::ne && a.val == 0) {
          return atom {.var = a.var, .op = atom_op::eq, .val = 1};
        }
        if (a.op == atom_op::ne && a.val == 1) {
          return atom {.var = a.var, .op = atom_op::eq, .val = 0};
        }
      }
      return a;
    }

    [[nodiscard]] constexpr atom negate_canon(atom a) const noexcept
    {
      switch (a.op) {
        case atom_op::ge:
          return canon_atom(atom {.var = a.var, .op = atom_op::le, .val = a.val - 1});
        case atom_op::le:
          return canon_atom(atom {.var = a.var, .op = atom_op::ge, .val = a.val + 1});
        case atom_op::eq:
          return canon_atom(atom {.var = a.var, .op = atom_op::ne, .val = a.val});
        default: // atom_op::ne
          return canon_atom(atom {.var = a.var, .op = atom_op::eq, .val = a.val});
      }
    }

    [[nodiscard]] constexpr truth atom_truth(atom a) const noexcept
    {
      switch (a.op) {
        case atom_op::ge:
          if (store_.min(a.var) >= a.val) {
            return truth::holds;
          }
          return store_.max(a.var) < a.val ? truth::fails : truth::open;
        case atom_op::le:
          if (store_.max(a.var) <= a.val) {
            return truth::holds;
          }
          return store_.min(a.var) > a.val ? truth::fails : truth::open;
        case atom_op::eq:
          if (store_.fixed(a.var) && store_.min(a.var) == a.val) {
            return truth::holds;
          }
          return !store_.contains(a.var, a.val) ? truth::fails : truth::open;
        default: // atom_op::ne
          if (!store_.contains(a.var, a.val)) {
            return truth::holds;
          }
          return store_.fixed(a.var) ? truth::fails : truth::open;
      }
    }

    constexpr bool enforce_atom(atom          a,
                                std::uint32_t aux)
    {
      switch (a.op) {
        case atom_op::ge:
          return restrict_min(a.var, a.val, aux);
        case atom_op::le:
          return restrict_max(a.var, a.val, aux);
        case atom_op::eq:
          return assign(a.var, a.val, aux);
        default: // atom_op::ne
          return remove(a.var, a.val, aux);
      }
    }

    // Whether true atom `strong` logically implies true atom `weak` on the same variable.
    [[nodiscard]] static constexpr bool atom_implies(atom strong,
                                                     atom weak) noexcept
    {
      if (strong == weak || strong.op == atom_op::eq) {
        return true;
      }
      if (strong.op == atom_op::ge) {
        if (weak.op == atom_op::ge) {
          return strong.val >= weak.val;
        }
        return weak.op == atom_op::ne && weak.val < strong.val;
      }
      if (strong.op == atom_op::le) {
        if (weak.op == atom_op::le) {
          return strong.val <= weak.val;
        }
        return weak.op == atom_op::ne && weak.val > strong.val;
      }
      return false;
    }

    [[nodiscard]] static constexpr bool is_unit_diff(std::int64_t a0,
                                                     std::int64_t a1) noexcept
    {
      return (a0 == 1 && a1 == -1) || (a0 == -1 && a1 == 1);
    }

    // Exact decision level at which an atom (currently TRUE in `store_`) became true (0 if already true at root).
    [[nodiscard]] constexpr std::uint32_t level_of_atom(atom a) const noexcept
    {
      if (a.op == atom_op::eq) {
        const std::uint32_t head {var_event_head_[a.var]};
        return head == no_prop ? 0U : prop_trail_[head].level;
      }
      if (a.op == atom_op::ge) {
        std::uint32_t idx {var_event_head_[a.var]};
        while (idx != no_prop) {
          const trail_event& e {prop_trail_[idx]};
          if (e.old_min < a.val) {
            return e.level;
          }
          idx = e.prev_var_event;
        }
        return 0U;
      }
      if (a.op == atom_op::le) {
        std::uint32_t idx {var_event_head_[a.var]};
        while (idx != no_prop) {
          const trail_event& e {prop_trail_[idx]};
          if (e.old_max > a.val) {
            return e.level;
          }
          idx = e.prev_var_event;
        }
        return 0U;
      }
      // atom_op::ne
      if (a.val < root_min_[a.var] || a.val > root_max_[a.var]) {
        return 0U;
      }
      std::uint32_t idx {var_event_head_[a.var]};
      while (idx != no_prop) {
        const trail_event& e {prop_trail_[idx]};
        if (e.op == atom_op::ne) {
          if (e.val == a.val) {
            return e.level;
          }
        }
        else if (store_.trail_had_value(e.store_before, e.store_after, a.var, a.val)) {
          return e.level;
        }
        idx = e.prev_var_event;
      }
      return 0U;
    }

    constexpr void undo_events_to(std::size_t new_pos) noexcept
    {
      if (new_pos < prop_trail_.size()) {
        const std::size_t store_pos {prop_trail_[new_pos].store_before};
        for (std::size_t i {prop_trail_.size()}; i > new_pos; --i) {
          const trail_event& ev {prop_trail_[i - 1U]};
          var_event_head_[ev.var] = ev.prev_var_event;
        }
        prop_trail_.resize(new_pos);
        store_.undo(store_pos);
      }
    }

    constexpr void mark_conflict_var(std::uint32_t x)
    {
      if (conflict_var_mark_[x] != conflict_stamp_) {
        conflict_var_mark_[x] = conflict_stamp_;
        conflict_vars_.push_back(x);
      }
    }

    // Inserts a TRUE antecedent atom into the conflict conjunction (O(1) fast path when variable is fresh or Boolean).
    constexpr void add_conflict_atom(atom          raw,
                                     std::uint32_t analyze_level)
    {
      const atom          a   {canon_atom(raw)};
      const std::uint32_t lvl {level_of_atom(a)};
      if (lvl == 0U) {
        return;
      }
      mark_conflict_var(a.var);
      if (in_conflict_mark_[a.var] != conflict_stamp_) {
        in_conflict_mark_[a.var] = conflict_stamp_;
        if (lvl == analyze_level) {
          cur_atoms_.push_back(a);
        }
        else {
          prev_atoms_.push_back(prev_atom {.a = a, .level = lvl});
        }
        return;
      }
      if (is_bool_[a.var] != 0U) {
        return;
      }
      for (const atom cur : cur_atoms_) {
        if (cur.var == a.var && atom_implies(cur, a)) {
          return;
        }
      }
      for (const prev_atom& pa : prev_atoms_) {
        if (pa.a.var == a.var && atom_implies(pa.a, a)) {
          return;
        }
      }
      if (a.op != atom_op::ne) {
        std::size_t cw {0};
        for (std::size_t i {0}; i < cur_atoms_.size(); ++i) {
          if (cur_atoms_[i].var != a.var || !atom_implies(a, cur_atoms_[i])) {
            cur_atoms_[cw++] = cur_atoms_[i];
          }
        }
        cur_atoms_.resize(cw);
        std::size_t pw {0};
        for (std::size_t i {0}; i < prev_atoms_.size(); ++i) {
          if (prev_atoms_[i].a.var != a.var || !atom_implies(a, prev_atoms_[i].a)) {
            prev_atoms_[pw++] = prev_atoms_[i];
          }
        }
        prev_atoms_.resize(pw);
      }
      if (lvl == analyze_level) {
        cur_atoms_.push_back(a);
      }
      else {
        prev_atoms_.push_back(prev_atom {.a = a, .level = lvl});
      }
    }

    // Iterative recursive clause minimization (Sörensson & Biere): removes Boolean literals in `prev_atoms_` whose
    // clause-only derivation depends exclusively on level-0 facts and other literals already in `prev_atoms_`.
    constexpr bool is_bool_lit_redundant(std::uint32_t root_var)
    {
      min_stack_.clear();
      min_seen_.clear();
      min_stack_.push_back(root_var);
      const auto fail = [&]() {
                          for (const std::uint32_t s : min_seen_) {
                            min_mark_[s] = min_stamp_ + 1U;
                          }
                          return false;
                        };
      const auto push_ant = [&](std::uint32_t av) {
                              const std::uint32_t aidx {var_event_head_[av]};
                              if (aidx == no_prop || min_mark_[av] == min_stamp_) {
                                return true;
                              }
                              const std::uint32_t lv {prop_trail_[aidx].level};
                              if (min_mark_[av] == min_stamp_ + 1U || level_mark_[lv] != lbd_stamp_) {
                                return false;
                              }
                              min_mark_[av] = min_stamp_;
                              min_seen_.push_back(av);
                              min_stack_.push_back(av);
                              return true;
                            };
      while (!min_stack_.empty()) {
        const std::uint32_t v {min_stack_.back()};
        min_stack_.pop_back();
        const trail_event&  e {prop_trail_[var_event_head_[v]]};
        if (e.rkind == reason_kind::decision) {
          return fail();
        }
        if (e.rkind == reason_kind::propagator) {
          const propagator& p {props_[e.reason_id]};
          if (p.kind != prop_kind::clause) {
            return fail();
          }
          for (std::size_t k {0}; k < arity(p); ++k) {
            const std::uint32_t av {var_at(p, k)};
            if (av != v && !push_ant(av)) {
              return fail();
            }
          }
        }
        else {
          const learnt_header& lc {learnts_[e.reason_id]};
          for (std::uint32_t k {0}; k < lc.size; ++k) {
            const std::uint32_t av {learnt_pool_[lc.begin + k].var};
            if (av != v && (is_bool_[av] == 0U || !push_ant(av))) {
              return fail();
            }
          }
        }
      }
      return true;
    }

    constexpr void minimize_conflict_atoms()
    {
      bool any_bool {false};
      for (const prev_atom& pa : prev_atoms_) {
        if (is_bool_[pa.a.var] != 0U) {
          any_bool = true;
          break;
        }
      }
      if (!any_bool) {
        return;
      }
      min_stamp_ += 2U;
      if (level_mark_.size() <= decision_level_) {
        level_mark_.resize(decision_level_ + 1U, 0);
      }
      ++lbd_stamp_;
      for (const prev_atom& pa : prev_atoms_) {
        level_mark_[pa.level] = lbd_stamp_;
        if (is_bool_[pa.a.var] != 0U) {
          min_mark_[pa.a.var] = min_stamp_;
        }
      }
      std::size_t write {0};
      for (std::size_t i {0}; i < prev_atoms_.size(); ++i) {
        const prev_atom pa {prev_atoms_[i]};
        if (is_bool_[pa.a.var] != 0U && is_bool_lit_redundant(pa.a.var)) {
          continue;
        }
        prev_atoms_[write++] = pa;
      }
      prev_atoms_.resize(write);
    }

    // Collects every interior value in `[lo, hi)` removed from `x` at decision level > 0. Every caller passes
    // `[lo, hi)` within `[store_.min(x), store_.max(x) + 1)`: since the current bounds survived every active event on
    // `x`'s trail, only `ne` events can have removed a value in `[lo, hi)`.
    constexpr void collect_removed_in_range(std::uint32_t      x,
                                            std::int64_t       lo,
                                            std::int64_t       hi,
                                            std::vector<atom>& out) const
    {
      if (lo >= hi) {
        return;
      }
      std::uint32_t idx {var_event_head_[x]};
      while (idx != no_prop) {
        const trail_event& ev {prop_trail_[idx]};
        if (ev.op == atom_op::ne && ev.val >= lo && ev.val < hi) {
          out.push_back(atom {.var = x, .op = atom_op::ne, .val = ev.val});
        }
        idx = ev.prev_var_event;
      }
    }

    // Adds any bridging antecedents needed so `e.atom ∧ bridge => trig` in the state BEFORE `e` (`store_`).
    constexpr void bridge_event_to_atom(const trail_event& e,
                                        atom               trig,
                                        std::vector<atom>& out) const
    {
      if (trig.op == atom_op::ge) {
        if (e.op == atom_op::ge) {
          if (e.val < trig.val) {
            collect_removed_in_range(e.var, e.val, trig.val, out);
          }
        }
        else if (e.op == atom_op::ne) {
          out.push_back(atom {.var = e.var, .op = atom_op::ge, .val = e.val});
          collect_removed_in_range(e.var, e.val + 1, trig.val, out);
        }
      }
      else if (trig.op == atom_op::le) {
        if (e.op == atom_op::le) {
          if (e.val > trig.val) {
            collect_removed_in_range(e.var, trig.val + 1, e.val + 1, out);
          }
        }
        else if (e.op == atom_op::ne) {
          out.push_back(atom {.var = e.var, .op = atom_op::le, .val = e.val});
          collect_removed_in_range(e.var, trig.val + 1, e.val, out);
        }
      }
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Learnt clause management & propagation
    // ---------------------------------------------------------------------------------------------------------------

    constexpr void attach_learnt_watch(std::uint32_t cid,
                                       bool          is_binary,
                                       atom          watched,
                                       atom          blocker)
    {
      if (is_bool_[watched.var] != 0U) {
        learnt_bool_watches_[encode_lit(watched.var, watched.val)].push_back(
          atom_watch {.clause_id = cid, .is_binary = is_binary, .watched = watched, .blocker = blocker});
      }
      else {
        const auto op_idx {static_cast<std::size_t>(watched.op)};
        learnt_int_watches_[op_idx][watched.var].push_back(
          atom_watch {.clause_id      = cid, .is_binary = is_binary, .watched = watched, .blocker = blocker});
        int_watch_mask_[watched.var] |= static_cast<std::uint8_t>(1U << op_idx);
      }
    }

    constexpr void queue_int_watch(std::uint32_t x,
                                   std::uint32_t op_idx)
    {
      const std::uint32_t key {(x << 2U) | op_idx};
      if (learnt_int_queued_[key] == 0U) {
        learnt_int_queued_[key] = 1;
        learnt_int_queue_.push_back(key);
      }
    }

    constexpr void bump_learnt_activity(std::uint32_t cid) noexcept
    {
      learnts_[cid].activity += clause_inc_;
      if (learnts_[cid].activity > 1e20) {
        for (learnt_header& lc : learnts_) {
          lc.activity *= 1e-20;
        }
        clause_inc_ *= 1e-20;
      }
    }

    constexpr void decay_learnt_activity() noexcept
    {
      clause_inc_ *= (1.0 / 0.99);
    }

    constexpr void reduce_learnts()
    {
      reduce_limit_ += 300U;
      locked_learnts_.assign(learnts_.size(), 0);
      for (const trail_event& e : prop_trail_) {
        if (e.rkind == reason_kind::learnt_clause) {
          locked_learnts_[e.reason_id] = 1;
        }
      }
      reduce_candidates_.clear();
      for (std::uint32_t cid {0}; cid < learnts_.size(); ++cid) {
        const learnt_header& lc {learnts_[cid]};
        if (!lc.deleted && !lc.glue && locked_learnts_[cid] == 0U) {
          reduce_candidates_.push_back(cid);
        }
      }
      if (reduce_candidates_.size() < 2U) {
        return;
      }
      std::ranges::sort(reduce_candidates_, [&](std::uint32_t a, std::uint32_t b) {
                          return learnts_[a].lbd != learnts_[b].lbd ? learnts_[a].lbd > learnts_[b].lbd
                                                  : learnts_[a].activity < learnts_[b].activity;
                        });
      const std::size_t drop_count {reduce_candidates_.size() / 2U};
      for (std::size_t i {0}; i < drop_count; ++i) {
        learnt_header& lc {learnts_[reduce_candidates_[i]]};
        lc.deleted  = true;
        dead_lits_ += lc.size;
        lc.size     = 0;
        --active_learnts_;
      }
      for (std::vector<atom_watch>& list : learnt_bool_watches_) {
        std::size_t w {0};
        for (std::size_t i {0}; i < list.size(); ++i) {
          if (!learnts_[list[i].clause_id].deleted) {
            list[w++] = list[i];
          }
        }
        list.resize(w);
      }
      for (auto& op_lists : learnt_int_watches_) {
        for (std::vector<atom_watch>& list : op_lists) {
          std::size_t w {0};
          for (std::size_t i {0}; i < list.size(); ++i) {
            if (!learnts_[list[i].clause_id].deleted) {
              list[w++] = list[i];
            }
          }
          list.resize(w);
        }
      }
      if (learnt_pool_.size() > 4096U && dead_lits_ * 2U > learnt_pool_.size()) {
        std::size_t dst {0};
        for (learnt_header& lc : learnts_) {
          if (!lc.deleted) {
            const std::size_t src {lc.begin};
            lc.begin = dst;
            for (std::uint32_t k {0}; k < lc.size; ++k) {
              learnt_pool_[dst++] = learnt_pool_[src + k];
            }
          }
        }
        learnt_pool_.resize(dst);
        dead_lits_ = 0;
      }
    }

    constexpr bool propagate_learnt_list(std::vector<atom_watch>& list,
                                         std::uint8_t             watch_kind,
                                         std::uint32_t            owner_var)
    {
      const std::int64_t fixed_val {watch_kind == 3U ? store_.min(owner_var) : 0};
      std::size_t        write     {0};
      std::size_t        read      {0};
      const auto         keep = [&](const atom_watch& entry, std::size_t cur) {
                                  if (write != cur) {
                                    list[write] = entry;
                                  }
                                  ++write;
                                };
      while (read < list.size()) {
        const std::size_t cur {read++};
        atom_watch        w   {list[cur]};
        if (watch_kind == 0U) {
          if (store_.max(owner_var) >= w.watched.val) {
            keep(w, cur);
            continue;
          }
        }
        else if (watch_kind == 1U) {
          if (store_.min(owner_var) <= w.watched.val) {
            keep(w, cur);
            continue;
          }
        }
        else if (watch_kind == 2U) {
          if (store_.contains(owner_var, w.watched.val)) {
            keep(w, cur);
            continue;
          }
        }
        else if (watch_kind == 3U) {
          if (fixed_val != w.watched.val) {
            keep(w, cur);
            continue;
          }
        }
        const truth blk_st {atom_truth(w.blocker)};
        if (blk_st == truth::holds) {
          keep(w, cur);
          continue;
        }
        if (w.is_binary) {
          keep(w, cur);
          ++propagations_;
          if (blk_st == truth::fails) {
            while (read < list.size()) {
              list[write++] = list[read++];
            }
            list.resize(write);
            fail_has_atom_ = false;
            fail_rkind_    = reason_kind::learnt_clause;
            fail_rid_      = w.clause_id;
            return false;
          }
          cur_rkind_ = reason_kind::learnt_clause;
          cur_rid_   = w.clause_id;
          (void)enforce_atom(w.blocker, 0);
          continue;
        }
        const learnt_header& lc {learnts_[w.clause_id]};
        ++propagations_;
        const std::size_t base  {lc.begin};
        if (learnt_pool_[base] != w.watched) {
          std::swap(learnt_pool_[base], learnt_pool_[base + 1U]);
        }
        const atom  other    {learnt_pool_[base + 1U]};
        const truth other_st {atom_truth(other)};
        if (other_st == truth::holds) {
          w.blocker     = other;
          list[write++] = w;
          continue;
        }
        bool moved {false};
        for (std::uint32_t k {2}; k < lc.size; ++k) {
          if (atom_truth(learnt_pool_[base + k]) != truth::fails) {
            std::swap(learnt_pool_[base], learnt_pool_[base + k]);
            const atom new_w {learnt_pool_[base]};
            if (watch_kind < 4U && new_w.var == owner_var && static_cast<std::uint8_t>(new_w.op) == watch_kind) {
              list[write++] = atom_watch {.clause_id = w.clause_id, .is_binary = false, .watched = new_w, .blocker = other};
            }
            else {
              attach_learnt_watch(w.clause_id, false, new_w, other);
            }
            moved = true;
            break;
          }
        }
        if (moved) {
          continue;
        }
        keep(w, cur);
        if (other_st == truth::fails) {
          while (read < list.size()) {
            list[write++] = list[read++];
          }
          list.resize(write);
          fail_has_atom_ = false;
          fail_rkind_    = reason_kind::learnt_clause;
          fail_rid_      = w.clause_id;
          return false;
        }
        cur_rkind_ = reason_kind::learnt_clause;
        cur_rid_   = w.clause_id;
        (void)enforce_atom(other, 0);
      }
      list.resize(write);
      return true;
    }

    constexpr bool propagate_learnts()
    {
      while (learnt_bool_head_ < learnt_bool_queue_.size() || learnt_int_head_ < learnt_int_queue_.size()) {
        if (learnt_bool_head_ < learnt_bool_queue_.size()) {
          const std::uint32_t false_lit {learnt_bool_queue_[learnt_bool_head_++]};
          if (!propagate_learnt_list(learnt_bool_watches_[false_lit], 4U, false_lit >> 1U)) {
            return false;
          }
        }
        else {
          const std::uint32_t key    {learnt_int_queue_[learnt_int_head_++]};
          learnt_int_queued_[key] = 0;
          const std::uint32_t x      {key >> 2U};
          const auto          op_idx {static_cast<std::uint8_t>(key & 3U)};
          auto&               list   {learnt_int_watches_[op_idx][x]};
          if (!propagate_learnt_list(list, op_idx, x)) {
            return false;
          }
          if (list.empty()) {
            int_watch_mask_[x] &= static_cast<std::uint8_t>(~(1U << op_idx));
          }
        }
      }
      learnt_bool_queue_.clear();
      learnt_bool_head_ = 0;
      learnt_int_queue_.clear();
      learnt_int_head_ = 0;
      return true;
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Lazy propagator explanations
    // ---------------------------------------------------------------------------------------------------------------

    constexpr void explain_linear_le_conflict(const propagator&  p,
                                              std::int64_t       sign,
                                              std::int64_t       c,
                                              std::vector<atom>& out) const
    {
      const std::size_t n   {arity(p)};
      std::int64_t      low {0};
      for (std::size_t i {0}; i < n; ++i) {
        const std::int64_t k {sign * data_at(p, i)};
        low += k * (k > 0 ? store_.min(var_at(p, i)) : store_.max(var_at(p, i)));
      }
      std::int64_t excess {low - c - 1};
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x {var_at(p, i)};
        const std::int64_t  k {sign * data_at(p, i)};
        if (k > 0) {
          const std::int64_t lo    {store_.min(x)};
          const std::int64_t rlo   {root_min_[x]};
          const std::int64_t slack {lo > rlo && excess > 0 ? std::min(lo - rlo, excess / k) : 0};
          excess -= slack * k;
          if (lo - slack > rlo) {
            out.push_back(atom {.var = x, .op = atom_op::ge, .val = lo - slack});
          }
        }
        else {
          const std::int64_t m     {-k};
          const std::int64_t hi    {store_.max(x)};
          const std::int64_t rhi   {root_max_[x]};
          const std::int64_t slack {hi < rhi && excess > 0 ? std::min(rhi - hi, excess / m) : 0};
          excess -= slack * m;
          if (hi + slack < rhi) {
            out.push_back(atom {.var = x, .op = atom_op::le, .val = hi + slack});
          }
        }
      }
    }

    constexpr void explain_linear_le_prop(const propagator&  p,
                                          std::int64_t       sign,
                                          std::int64_t       c,
                                          atom               target,
                                          std::vector<atom>& out) const
    {
      const std::size_t n         {arity(p)};
      std::int64_t      low_other {0};
      std::int64_t      k_target  {0};
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x {var_at(p, i)};
        const std::int64_t  k {sign * data_at(p, i)};
        if (x == target.var) {
          k_target = k;
        }
        else {
          low_other += k * (k > 0 ? store_.min(x) : store_.max(x));
        }
      }
      // `k_target > 0` proves `x <= req`; `k_target < 0` proves `x >= req`.
      std::int64_t excess {0};
      if (k_target > 0) {
        excess = low_other + (k_target * (target.val + 1)) - c - 1;
      }
      else {
        excess = low_other + (k_target * (target.val - 1)) - c - 1;
      }
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x {var_at(p, i)};
        if (x == target.var) {
          continue;
        }
        const std::int64_t k {sign * data_at(p, i)};
        if (k > 0) {
          const std::int64_t lo    {store_.min(x)};
          const std::int64_t rlo   {root_min_[x]};
          const std::int64_t slack {lo > rlo && excess > 0 ? std::min(lo - rlo, excess / k) : 0};
          excess -= slack * k;
          if (lo - slack > rlo) {
            out.push_back(atom {.var = x, .op = atom_op::ge, .val = lo - slack});
          }
        }
        else {
          const std::int64_t m     {-k};
          const std::int64_t hi    {store_.max(x)};
          const std::int64_t rhi   {root_max_[x]};
          const std::int64_t slack {hi < rhi && excess > 0 ? std::min(rhi - hi, excess / m) : 0};
          excess -= slack * m;
          if (hi + slack < rhi) {
            out.push_back(atom {.var = x, .op = atom_op::le, .val = hi + slack});
          }
        }
      }
    }

    constexpr void explain_linear_eq_dom(const propagator&  p,
                                         std::uint32_t      aux,
                                         std::int64_t       removed_val,
                                         std::vector<atom>& out) const
    {
      const std::size_t n {arity(p)};
      const std::size_t i {aux - 2U};
      if (n == 2U) {
        const std::size_t  j   {1U - i};
        const std::int64_t rem {p.rhs - (data_at(p, i) * removed_val)};
        const std::int64_t aj  {data_at(p, j)};
        if (rem % aj == 0) {
          out.push_back(atom {.var = var_at(p, j), .op = atom_op::ne, .val = rem / aj});
        }
        return;
      }
      std::size_t j {i == 0U ? 1U : 0U};
      std::size_t m {3U - i - j};
      if (store_.size(var_at(p, m)) < store_.size(var_at(p, j))) {
        std::swap(j, m);
      }
      const std::uint32_t xj  {var_at(p, j)};
      const std::uint32_t xm  {var_at(p, m)};
      const std::int64_t  ai  {data_at(p, i)};
      const std::int64_t  aj  {data_at(p, j)};
      const std::int64_t  am  {data_at(p, m)};
      const std::int64_t  loj {store_.min(xj)};
      const std::int64_t  hij {store_.max(xj)};
      const std::int64_t  lom {store_.min(xm)};
      const std::int64_t  him {store_.max(xm)};
      out.push_back(atom {.var = xj, .op = atom_op::ge, .val = loj});
      out.push_back(atom {.var = xj, .op = atom_op::le, .val = hij});
      collect_removed_in_range(xj, loj, hij + 1, out);
      bool used_lo_m {false};
      bool used_hi_m {false};
      for (std::int64_t vj {loj}; vj <= hij; vj = store_.next(xj, vj)) {
        const std::int64_t rem {p.rhs - (ai * removed_val) - (aj * vj)};
        if (rem % am != 0) {
          continue;
        }
        const std::int64_t vm {rem / am};
        if (vm < lom) {
          used_lo_m = true;
        }
        else if (vm > him) {
          used_hi_m = true;
        }
        else {
          out.push_back(atom {.var = xm, .op = atom_op::ne, .val = vm});
        }
      }
      if (used_lo_m) {
        out.push_back(atom {.var = xm, .op = atom_op::ge, .val = lom});
      }
      if (used_hi_m) {
        out.push_back(atom {.var = xm, .op = atom_op::le, .val = him});
      }
    }

    constexpr void explain_disjoint(std::uint32_t      x,
                                    std::uint32_t      y,
                                    std::vector<atom>& out) const
    {
      if (store_.max(x) < store_.min(y)) {
        out.push_back(atom {.var = x, .op = atom_op::le, .val = store_.max(x)});
        out.push_back(atom {.var = y, .op = atom_op::ge, .val = store_.max(x) + 1});
        return;
      }
      if (store_.max(y) < store_.min(x)) {
        out.push_back(atom {.var = y, .op = atom_op::le, .val = store_.max(y)});
        out.push_back(atom {.var = x, .op = atom_op::ge, .val = store_.max(y) + 1});
        return;
      }
      const std::int64_t lo {std::max(store_.min(x), store_.min(y))};
      const std::int64_t hi {std::min(store_.max(x), store_.max(y))};
      out.push_back(atom {.var = x, .op = atom_op::ge, .val = store_.min(x)});
      out.push_back(atom {.var = x, .op = atom_op::le, .val = store_.max(x)});
      out.push_back(atom {.var = y, .op = atom_op::ge, .val = store_.min(y)});
      out.push_back(atom {.var = y, .op = atom_op::le, .val = store_.max(y)});
      for (std::int64_t v {lo}; v <= hi; ++v) {
        if (store_.contains(x, v)) {
          out.push_back(atom {.var = y, .op = atom_op::ne, .val = v});
        }
        else {
          out.push_back(atom {.var = x, .op = atom_op::ne, .val = v});
        }
      }
    }

    constexpr void explain_reified_truth(const propagator&  p,
                                         bool               b_val,
                                         std::vector<atom>& out) const
    {
      const std::size_t n {arity(p)};
      if (p.rel == relation::less_equal) {
        if (!b_val) {
          explain_linear_le_conflict(p, 1, p.rhs, out);
        }
        else {
          explain_linear_le_conflict(p, -1, -p.rhs - 1, out);
        }
        return;
      }
      // `eq_holds` true means we need to explain why `Σ a·x == rhs` holds; false means why it fails.
      const bool eq_holds {(p.rel == relation::equal) == b_val};
      if (eq_holds) {
        for (std::size_t i {0}; i < n; ++i) {
          const std::uint32_t x {var_at(p, i)};
          out.push_back(atom {.var = x, .op = atom_op::eq, .val = store_.min(x)});
        }
        return;
      }
      if (n == 1U) {
        out.push_back(atom {.var = var_at(p, 0), .op = atom_op::ne, .val = p.rhs / data_at(p, 0)});
        return;
      }
      if (n == 2U && p.rhs == 0 && is_unit_diff(data_at(p, 0), data_at(p, 1))) {
        explain_disjoint(var_at(p, 0), var_at(p, 1), out);
        return;
      }
      std::int64_t low       {0};
      std::int64_t high      {0};
      std::int64_t fixed_sum {0};
      std::size_t  last      {0};
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x {var_at(p, i)};
        const std::int64_t  a {data_at(p, i)};
        low  += a * (a > 0 ? store_.min(x) : store_.max(x));
        high += a * (a > 0 ? store_.max(x) : store_.min(x));
        if (store_.fixed(x)) {
          fixed_sum += a * store_.min(x);
        }
        else {
          last = i;
        }
      }
      if (p.rhs < low) {
        explain_linear_le_conflict(p, 1, p.rhs, out);
      }
      else if (p.rhs > high) {
        explain_linear_le_conflict(p, -1, -p.rhs, out);
      }
      else {
        // `linear_truth` only reports `equal == fails` within `[low, high]` when exactly one variable is unfixed.
        for (std::size_t i {0}; i < n; ++i) {
          if (i != last) {
            out.push_back(atom {.var = var_at(p, i), .op = atom_op::eq, .val = store_.min(var_at(p, i))});
          }
        }
        const std::int64_t rest {p.rhs - fixed_sum};
        const std::int64_t a    {data_at(p, last)};
        if (rest % a == 0) {
          out.push_back(atom {.var = var_at(p, last), .op = atom_op::ne, .val = rest / a});
        }
      }
    }

    constexpr void explain_all_different_bounds(const propagator&  p,
                                                bool               is_conflict,
                                                std::uint32_t      pos,
                                                atom               e_atom,
                                                std::vector<atom>& out)
    {
      const std::size_t n {arity(p)};
      low_bounds_.resize(n);
      high_bounds_.resize(n);
      for (std::size_t i {0}; i < n; ++i) {
        low_bounds_[i]  = store_.min(var_at(p, i)) + data_at(p, i);
        high_bounds_[i] = store_.max(var_at(p, i)) + data_at(p, i);
      }
      const auto emit_hall = [&](std::int64_t a, std::int64_t b, std::size_t skip) {
                               for (std::size_t i {0}; i < n; ++i) {
                                 if (i != skip && low_bounds_[i] >= a && high_bounds_[i] <= b) {
                                   const std::uint32_t x {var_at(p, i)};
                                   const std::int64_t  o {data_at(p, i)};
                                   out.push_back(atom {.var = x, .op = atom_op::ge, .val = a - o});
                                   out.push_back(atom {.var = x, .op = atom_op::le, .val = b - o});
                                 }
                               }
                             };
      if (is_conflict) {
        order_.resize(n);
        for (std::size_t i {0}; i < n; ++i) {
          order_[i] = static_cast<std::uint32_t>(i);
        }
        std::ranges::sort(order_, [&](std::uint32_t a, std::uint32_t b) { return high_bounds_[a] < high_bounds_[b]; });
        for (std::size_t s {0}; ; ++s) {
          const std::int64_t a      {low_bounds_[s]};
          std::int64_t       inside {0};
          for (const std::uint32_t j : order_) {
            if (low_bounds_[j] < a) {
              continue;
            }
            ++inside;
            const std::int64_t b {high_bounds_[j]};
            if (inside > b - a + 1) {
              emit_hall(a, b, n);
              return;
            }
          }
        }
      }
      // Bound move on position `pos`: find a Hall interval [a, b] forcing `e_atom`.
      const std::int64_t o_pos {data_at(p, pos)};
      if (e_atom.op == atom_op::ge) {
        const std::int64_t b  {e_atom.val - 1 + o_pos};
        const std::int64_t lo {low_bounds_[pos]};
        for (std::size_t s {0}; ; ++s) {
          const std::int64_t a {low_bounds_[s]};
          if (a > lo) {
            continue;
          }
          std::int64_t inside {0};
          for (std::size_t i {0}; i < n; ++i) {
            if (i != pos && low_bounds_[i] >= a && high_bounds_[i] <= b) {
              ++inside;
            }
          }
          if (inside >= b - a + 1) {
            out.push_back(atom {.var = e_atom.var, .op = atom_op::ge, .val = a - o_pos});
            emit_hall(a, b, pos);
            return;
          }
        }
      }
      const std::int64_t a  {e_atom.val + 1 + o_pos};
      const std::int64_t hi {high_bounds_[pos]};
      for (std::size_t s {0}; ; ++s) {
        const std::int64_t b {high_bounds_[s]};
        if (b < hi) {
          continue;
        }
        std::int64_t inside {0};
        for (std::size_t i {0}; i < n; ++i) {
          if (i != pos && low_bounds_[i] >= a && high_bounds_[i] <= b) {
            ++inside;
          }
        }
        if (inside >= b - a + 1) {
          out.push_back(atom {.var = e_atom.var, .op = atom_op::le, .val = b - o_pos});
          emit_hall(a, b, pos);
          return;
        }
      }
    }

    // Minimal Hall-set explanation for Régin's `all_different_domain` (matching failure or non-peel value removal).
    constexpr void explain_all_different_domain(const propagator&  p,
                                                std::uint32_t      pos,
                                                std::int64_t       removed_val,
                                                std::vector<atom>& out)
    {
      const std::size_t n {arity(p)};
      cells_.clear();
      adjacency_begin_.assign(n + 1U, 0);
      for (std::size_t i {0}; i < n; ++i) {
        store_.append_values(var_at(p, i), data_at(p, i), cells_);
        adjacency_begin_[i + 1U] = cells_.size();
      }
      index_values(n);
      const std::size_t m {values_.size()};
      left_mate_.assign(n, graph::no_vertex);
      rows_.resize(n);
      for (std::size_t i {0}; i < n; ++i) {
        rows_[i].assign(adjacency_.begin() + static_cast<std::ptrdiff_t>(adjacency_begin_[i]),
                        adjacency_.begin() + static_cast<std::ptrdiff_t>(adjacency_begin_[i + 1U]));
      }
      const graph::bipartite_matching matching  {graph::hopcroft_karp(n, m, rows_, left_mate_)};
      std::uint32_t                   start_pos {graph::no_vertex};
      if (matching.size < n) {
        for (std::size_t i {0}; ; ++i) {
          if (matching.left_mate[i] == graph::no_vertex) {
            start_pos = static_cast<std::uint32_t>(i);
            break;
          }
        }
      }
      else {
        const std::int64_t  sv {removed_val + data_at(p, pos)};
        const std::uint32_t j  {value_index(sv)};
        start_pos = matching.right_mate[j];
      }
      // BFS from `start_pos` through `pos -> D(pos)+o_pos -> right_mate[val]` finds the minimal Hall set (S, H).
      peeled_.assign(n, 0);
      reached_.assign(m, 0);
      stack_.clear();
      peeled_[start_pos] = 1;
      stack_.push_back(start_pos);
      while (!stack_.empty()) {
        const std::uint32_t u {stack_.back()};
        stack_.pop_back();
        for (std::size_t e {adjacency_begin_[u]}; e < adjacency_begin_[u + 1U]; ++e) {
          const std::uint32_t j {adjacency_[e]};
          if (reached_[j] == 0U) {
            reached_[j] = 1;
            const std::uint32_t nxt {matching.right_mate[j]};
            if (peeled_[nxt] == 0U) {
              peeled_[nxt] = 1;
              stack_.push_back(nxt);
            }
          }
        }
      }
      for (std::size_t i {0}; i < n; ++i) {
        if (peeled_[i] == 0U) {
          continue;
        }
        const std::uint32_t x  {var_at(p, i)};
        const std::int64_t  lo {store_.min(x)};
        const std::int64_t  hi {store_.max(x)};
        out.push_back(atom {.var = x, .op = atom_op::ge, .val = lo});
        out.push_back(atom {.var = x, .op = atom_op::le, .val = hi});
        collect_removed_in_range(x, lo, hi + 1, out);
      }
    }

    // Greedily covers all killed tuples of a `table` propagator using bounds and holes of other columns.
    constexpr void explain_table(const propagator&  p,
                                 bool               is_conflict,
                                 std::size_t        skip_col,
                                 std::int64_t       removed_val,
                                 std::vector<atom>& out)
    {
      const table_data& d {tables_[p.aux]};
      explain_rem_.assign(d.words, 0);
      if (is_conflict) {
        for (std::size_t w {0}; w < d.words; ++w) {
          const std::size_t left {d.kept - (w * 64U)};
          explain_rem_[w] = left >= 64U ? ~std::uint64_t {0} : (std::uint64_t {1} << left) - 1U;
        }
      }
      else {
        const std::uint32_t row  {table_row(d.cols[skip_col], removed_val)};
        const std::size_t   base {static_cast<std::size_t>(row) * d.words};
        for (std::size_t w {0}; w < d.words; ++w) {
          explain_rem_[w] = d.supports[base + w];
        }
      }
      explain_alive_.assign(d.words, 0);
      for (std::size_t k {0}; k < arity(p); ++k) {
        if (!is_conflict && k == skip_col) {
          continue;
        }
        bool any_rem {false};
        for (std::size_t w {0}; w < d.words; ++w) {
          if (explain_rem_[w] != 0U) {
            any_rem = true;
            break;
          }
        }
        if (!any_rem) {
          break;
        }
        const std::uint32_t x {var_at(p, k)};
        std::ranges::fill(explain_alive_, 0);
        for (std::int64_t v {store_.min(x)}; v <= store_.max(x); v = store_.next(x, v)) {
          const std::uint32_t row  {table_row(d.cols[k], v)};
          const std::size_t   base {static_cast<std::size_t>(row) * d.words};
          for (std::size_t w {0}; w < d.words; ++w) {
            explain_alive_[w] |= d.supports[base + w];
          }
        }
        bool kills_any {false};
        for (std::size_t w {0}; w < d.words; ++w) {
          if ((explain_rem_[w] & ~explain_alive_[w]) != 0U) {
            kills_any = true;
            break;
          }
        }
        if (!kills_any) {
          continue;
        }
        const std::int64_t lo {store_.min(x)};
        const std::int64_t hi {store_.max(x)};
        bool               used_lo {false};
        bool               used_hi {false};
        const auto         visit_val = [&](std::int64_t v, std::uint32_t row) {
                                         if (store_.contains(x, v)) {
                                           return;
                                         }
                                         const std::size_t base {static_cast<std::size_t>(row) * d.words};
                                         bool              hits {false};
                                         for (std::size_t w {0}; w < d.words; ++w) {
                                           if ((explain_rem_[w] & d.supports[base + w]) != 0U) {
                                             hits             = true;
                                             explain_rem_[w] &= ~d.supports[base + w];
                                           }
                                         }
                                         if (!hits) {
                                           return;
                                         }
                                         if (v < lo) {
                                           used_lo = true;
                                         }
                                         else if (v > hi) {
                                           used_hi = true;
                                         }
                                         else {
                                           out.push_back(atom {.var = x, .op = atom_op::ne, .val = v});
                                         }
                                       };
        const table_column& col {d.cols[k]};
        if (col.dense) {
          for (std::size_t i {0}; i < col.dense_rows.size(); ++i) {
            if (col.dense_rows[i] != no_prop) {
              visit_val(col.low + static_cast<std::int64_t>(i), col.dense_rows[i]);
            }
          }
        }
        else {
          for (std::size_t i {0}; i < col.sparse_vals.size(); ++i) {
            visit_val(col.sparse_vals[i], col.sparse_rows[i]);
          }
        }
        if (used_lo) {
          out.push_back(atom {.var = x, .op = atom_op::ge, .val = lo});
        }
        if (used_hi) {
          out.push_back(atom {.var = x, .op = atom_op::le, .val = hi});
        }
      }
    }

    constexpr void explain_reason(reason_kind        rkind,
                                  std::uint32_t      rid,
                                  std::uint32_t      aux,
                                  atom               e_atom,
                                  atom               target,
                                  std::vector<atom>& out)
    {
      if (rkind == reason_kind::learnt_clause) {
        const learnt_header& lc {learnts_[rid]};
        for (std::uint32_t k {0}; k < lc.size; ++k) {
          const atom lit {learnt_pool_[lc.begin + k]};
          if (atom_truth(lit) == truth::fails) {
            out.push_back(negate_canon(lit));
          }
        }
        return;
      }
      const propagator& p {props_[rid]};
      switch (p.kind) {
        case prop_kind::clause:
          for (std::size_t k {0}; k < arity(p); ++k) {
            const std::uint32_t x   {var_at(p, k)};
            const std::int64_t  pol {data_at(p, k)};
            if (lit_truth(encode_lit(x, pol)) == truth::fails) {
              out.push_back(atom {.var = x, .op = atom_op::eq, .val = 1 - pol});
            }
          }
          return;
        case prop_kind::linear_le:
          explain_linear_le_prop(p, 1, p.rhs, target, out);
          return;
        case prop_kind::linear_eq:
          explain_linear_le_prop(p, aux == 0U ? 1 : -1, aux == 0U ? p.rhs : -p.rhs, target, out);
          return;
        case prop_kind::linear_eq_domain:
          if (aux < 2U) {
            explain_linear_le_prop(p, aux == 0U ? 1 : -1, aux == 0U ? p.rhs : -p.rhs, target, out);
          }
          else {
            explain_linear_eq_dom(p, aux, e_atom.val, out);
          }
          return;
        case prop_kind::linear_ne:
          for (std::size_t i {0}; i < arity(p); ++i) {
            const std::uint32_t x {var_at(p, i)};
            if (x != e_atom.var) {
              out.push_back(atom {.var = x, .op = atom_op::eq, .val = store_.min(x)});
            }
          }
          return;
        case prop_kind::reified_linear: {
            if (aux == 4U) {
              explain_reified_truth(p, e_atom.val != 0, out);
              return;
            }
            const bool neg   {aux >= 2U};
            out.push_back(atom {.var = p.b, .op = atom_op::eq, .val = neg ? 0 : 1});
            relation eff_rel {p.rel};
            if (neg) {
              if (eff_rel == relation::less_equal) {
                explain_linear_le_prop(p, -1, -p.rhs - 1, target, out);
                return;
              }
              eff_rel = eff_rel == relation::equal ? relation::not_equal : relation::equal;
            }
            if (eff_rel == relation::less_equal) {
              explain_linear_le_prop(p, 1, p.rhs, target, out);
            }
            else if (eff_rel == relation::equal) {
              if (arity(p) == 2U && p.rhs == 0 && is_unit_diff(data_at(p, 0), data_at(p, 1))) {
                const std::uint32_t other {e_atom.var == var_at(p, 0) ? var_at(p, 1) : var_at(p, 0)};
                out.push_back(atom {.var = other, .op = e_atom.op, .val = e_atom.val});
              }
              else {
                const std::int64_t sign {(aux & 1U) == 0U ? 1 : -1};
                explain_linear_le_prop(p, sign, sign * p.rhs, target, out);
              }
            }
            else {
              for (std::size_t i {0}; i < arity(p); ++i) {
                const std::uint32_t x {var_at(p, i)};
                if (x != e_atom.var) {
                  out.push_back(atom {.var = x, .op = atom_op::eq, .val = store_.min(x)});
                }
              }
            }
            return;
          }
        case prop_kind::all_different_value:
          out.push_back(atom {.var = var_at(p, aux), .op = atom_op::eq, .val = store_.min(var_at(p, aux))});
          return;
        case prop_kind::all_different_domain: {
            const std::size_t n {arity(p)};
            if (aux < n) {
              out.push_back(atom {.var = var_at(p, aux), .op = atom_op::eq, .val = store_.min(var_at(p, aux))});
            }
            else {
              explain_all_different_domain(p, static_cast<std::uint32_t>(aux - n), e_atom.val, out);
            }
            return;
          }
        case prop_kind::all_different_bounds:
          explain_all_different_bounds(p, false, aux, e_atom, out);
          return;
        case prop_kind::element: {
            const std::uint32_t x {var_at(p, 0)};
            const std::uint32_t y {var_at(p, 1)};
            if (aux == 1U) {
              out.push_back(atom {.var = x, .op = atom_op::eq, .val = store_.min(x)});
            }
            else if (aux == 2U) {
              out.push_back(atom {.var = y, .op = atom_op::ne, .val = data_at(p, static_cast<std::size_t>(e_atom.val - p.rhs))});
            }
            else {
              const auto& pairs {elements_[p.aux].pairs};
              for (const auto& [val, idx] : pairs) {
                if (val == e_atom.val) {
                  out.push_back(atom {.var = x, .op = atom_op::ne, .val = idx + p.rhs});
                }
              }
            }
            return;
          }
        case prop_kind::var_element: {
            const std::uint32_t idx {var_at(p, 0)};
            const std::uint32_t y   {var_at(p, 1)};
            if (aux == 1U) {
              const std::int64_t  i     {store_.min(idx)};
              const std::uint32_t elem  {var_at(p, 2U + static_cast<std::size_t>(i - p.rhs))};
              out.push_back(atom {.var = idx, .op = atom_op::eq, .val = i});
              const std::uint32_t other {e_atom.var == y ? elem : y};
              out.push_back(atom {.var = other, .op = e_atom.op, .val = e_atom.val});
            }
            else if (aux == 2U) {
              const std::uint32_t elem {var_at(p, 2U + static_cast<std::size_t>(e_atom.val - p.rhs))};
              explain_disjoint(y, elem, out);
            }
            else {
              const std::int64_t lo_idx {store_.min(idx)};
              const std::int64_t hi_idx {store_.max(idx)};
              out.push_back(atom {.var = idx, .op = atom_op::ge, .val = lo_idx});
              out.push_back(atom {.var = idx, .op = atom_op::le, .val = hi_idx});
              collect_removed_in_range(idx, lo_idx, hi_idx + 1, out);
              for (std::int64_t i {lo_idx}; i <= hi_idx; ++i) {
                if (!store_.contains(idx, i)) {
                  continue;
                }
                const std::uint32_t elem {var_at(p, 2U + static_cast<std::size_t>(i - p.rhs))};
                if (aux == 3U) {
                  out.push_back(atom {.var = elem, .op = atom_op::ge, .val = e_atom.val});
                }
                else if (aux == 4U) {
                  out.push_back(atom {.var = elem, .op = atom_op::le, .val = e_atom.val});
                }
                else {
                  out.push_back(atom {.var = elem, .op = atom_op::ne, .val = e_atom.val});
                }
              }
            }
            return;
          }
        case prop_kind::table:
          explain_table(p, false, aux, e_atom.val, out);
          return;
        case prop_kind::minimum:
        case prop_kind::maximum: {
            const bool          mirror {p.kind == prop_kind::maximum};
            const std::uint32_t y      {var_at(p, 0)};
            if (aux == 0U) {
              for (std::size_t i {1}; i < arity(p); ++i) {
                const std::uint32_t x {var_at(p, i)};
                out.push_back(atom {.var = x, .op = mirror ? atom_op::le : atom_op::ge, .val = e_atom.val});
              }
            }
            else if (aux == 1U) {
              for (std::size_t i {1}; ; ++i) {
                const std::uint32_t x {var_at(p, i)};
                if (mirror ? store_.min(x) >= e_atom.val : store_.max(x) <= e_atom.val) {
                  out.push_back(atom {.var = x, .op = mirror ? atom_op::ge : atom_op::le, .val = e_atom.val});
                  break;
                }
              }
            }
            else if (aux == 2U) {
              out.push_back(atom {.var = y, .op = mirror ? atom_op::le : atom_op::ge, .val = e_atom.val});
            }
            else {
              const std::int64_t y_lim {mirror ? store_.min(y) : store_.max(y)};
              out.push_back(atom {.var = y, .op = mirror ? atom_op::ge : atom_op::le, .val = y_lim});
              for (std::size_t i {1}; i < arity(p); ++i) {
                const std::uint32_t x {var_at(p, i)};
                if (x == e_atom.var) {
                  continue;
                }
                out.push_back(atom {.var = x, .op = mirror ? atom_op::le : atom_op::ge, .val = mirror ? y_lim - 1 : y_lim + 1});
              }
            }
            return;
          }
        case prop_kind::abs: {
            const std::uint32_t y {var_at(p, 0)};
            const std::uint32_t x {var_at(p, 1)};
            const std::int64_t  v {e_atom.val};
            if (aux == 1U) {
              out.push_back(atom {.var = x, .op = atom_op::ne, .val = v});
              if (v != 0) {
                out.push_back(atom {.var = x, .op = atom_op::ne, .val = -v});
              }
            }
            else if (aux == 3U) { // y <= v from -v <= x <= v
              out.push_back(atom {.var = x, .op = atom_op::ge, .val = -v});
              out.push_back(atom {.var = x, .op = atom_op::le, .val = v});
            }
            else if (aux == 4U) { // y >= v from x >= v
              out.push_back(atom {.var = x, .op = atom_op::ge, .val = v});
            }
            else if (aux == 5U) { // y >= v from x <= -v
              out.push_back(atom {.var = x, .op = atom_op::le, .val = -v});
            }
            else if (aux == 6U) { // x <= v from y <= v
              out.push_back(atom {.var = y, .op = atom_op::le, .val = v});
            }
            else if (aux == 7U) { // x >= v from y <= -v
              out.push_back(atom {.var = y, .op = atom_op::le, .val = -v});
            }
            else if (aux == 8U) { // x >= v from y >= v and x > -v
              out.push_back(atom {.var = y, .op = atom_op::ge, .val = v});
              out.push_back(atom {.var = x, .op = atom_op::ge, .val = 1 - v});
            }
            else if (aux == 9U) { // x <= v from y >= -v and x < -v
              out.push_back(atom {.var = y, .op = atom_op::ge, .val = -v});
              out.push_back(atom {.var = x, .op = atom_op::le, .val = -v - 1});
            }
            else {
              out.push_back(atom {.var = y, .op = atom_op::ne, .val = e_atom.val < 0 ? -e_atom.val : e_atom.val});
            }
            return;
          }
        default: { // prop_kind::times
            const std::uint32_t z {var_at(p, 0)};
            const std::uint32_t x {var_at(p, 1)};
            const std::uint32_t y {var_at(p, 2)};
            if (aux != 0U) {
              const std::uint32_t b_var {(aux & 3U) == 1U ? x : y};
              const std::uint32_t v_var {(aux & 3U) == 1U ? y : x};
              const std::uint32_t sub   {aux >> 2U};
              if (sub == 0U) {
                out.push_back(atom {.var = b_var, .op = atom_op::eq, .val = 0});
              }
              else if (sub == 1U) {
                out.push_back(atom {.var = b_var, .op = atom_op::eq, .val = 1});
                const std::uint32_t other {e_atom.var == z ? v_var : z};
                out.push_back(atom {.var = other, .op = e_atom.op, .val = e_atom.val});
              }
              else if (sub == 2U) {
                out.push_back(atom {.var = z, .op = atom_op::ne, .val = 0});
              }
              else if (sub == 3U) {
                explain_disjoint(z, v_var, out);
              }
              else if (sub == 4U) {
                out.push_back(atom {.var = v_var, .op = atom_op::ge, .val = store_.min(v_var)});
              }
              else {
                out.push_back(atom {.var = v_var, .op = atom_op::le, .val = store_.max(v_var)});
              }
              return;
            }
            for (const std::uint32_t v : {z, x, y}) {
              out.push_back(atom {.var = v, .op = atom_op::ge, .val = store_.min(v)});
              out.push_back(atom {.var = v, .op = atom_op::le, .val = store_.max(v)});
            }
            return;
          }
      }
    }

    constexpr void explain_direct_conflict(reason_kind        rkind,
                                           std::uint32_t      rid,
                                           std::uint32_t      aux,
                                           std::vector<atom>& out)
    {
      if (rkind == reason_kind::learnt_clause) {
        const learnt_header& lc {learnts_[rid]};
        for (std::uint32_t k {0}; k < lc.size; ++k) {
          out.push_back(negate_canon(learnt_pool_[lc.begin + k]));
        }
        return;
      }
      const propagator& p {props_[rid]};
      switch (p.kind) {
        case prop_kind::clause:
          for (std::size_t k {0}; k < arity(p); ++k) {
            out.push_back(atom {.var = var_at(p, k), .op = atom_op::eq, .val = 1 - data_at(p, k)});
          }
          return;
        case prop_kind::linear_le:
          explain_linear_le_conflict(p, 1, p.rhs, out);
          return;
        case prop_kind::linear_eq:
        case prop_kind::linear_eq_domain:
          explain_linear_le_conflict(p, aux == 0U ? 1 : -1, aux == 0U ? p.rhs : -p.rhs, out);
          return;
        case prop_kind::linear_ne:
          for (std::size_t i {0}; i < arity(p); ++i) {
            out.push_back(atom {.var = var_at(p, i), .op = atom_op::eq, .val = store_.min(var_at(p, i))});
          }
          return;
        case prop_kind::reified_linear: {
            const bool neg   {aux >= 2U};
            out.push_back(atom {.var = p.b, .op = atom_op::eq, .val = neg ? 0 : 1});
            relation eff_rel {p.rel};
            if (neg) {
              if (eff_rel == relation::less_equal) {
                explain_linear_le_conflict(p, -1, -p.rhs - 1, out);
                return;
              }
              eff_rel = eff_rel == relation::equal ? relation::not_equal : relation::equal;
            }
            if (eff_rel == relation::less_equal) {
              explain_linear_le_conflict(p, 1, p.rhs, out);
            }
            else if (eff_rel == relation::equal) {
              const std::int64_t sign {(aux & 1U) == 0U ? 1 : -1};
              explain_linear_le_conflict(p, sign, sign * p.rhs, out);
            }
            else {
              for (std::size_t i {0}; i < arity(p); ++i) {
                out.push_back(atom {.var = var_at(p, i), .op = atom_op::eq, .val = store_.min(var_at(p, i))});
              }
            }
            return;
          }
        case prop_kind::all_different_bounds:
          explain_all_different_bounds(p, true, 0, atom {}, out);
          return;
        case prop_kind::all_different_domain:
          explain_all_different_domain(p, 0, 0, out);
          return;
        case prop_kind::table:
          explain_table(p, true, 0, 0, out);
          return;
        case prop_kind::minimum:
        case prop_kind::maximum: {
            const bool          mirror {p.kind == prop_kind::maximum};
            const std::uint32_t y      {var_at(p, 0)};
            const std::int64_t  y_lim  {mirror ? store_.min(y) : store_.max(y)};
            out.push_back(atom {.var = y, .op = mirror ? atom_op::ge : atom_op::le, .val = y_lim});
            for (std::size_t i {1}; i < arity(p); ++i) {
              out.push_back(atom {.var = var_at(p, i), .op = mirror ? atom_op::le : atom_op::ge,
                                  .val = mirror ? y_lim - 1 : y_lim + 1});
            }
            return;
          }
        default: { // prop_kind::times (`product_factor` direct failure)
            for (std::size_t i {0}; i < 3U; ++i) {
              const std::uint32_t v {var_at(p, i)};
              out.push_back(atom {.var = v, .op = atom_op::ge, .val = store_.min(v)});
              out.push_back(atom {.var = v, .op = atom_op::le, .val = store_.max(v)});
            }
            return;
          }
      }
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Equivalence unification & compilation
    // ---------------------------------------------------------------------------------------------------------------

    [[nodiscard]] constexpr std::uint32_t find_rep(std::uint32_t x) noexcept
    {
      std::uint32_t r {x};
      while (rep_[r] != r) {
        r = rep_[r];
      }
      while (rep_[x] != r) {
        const std::uint32_t next {rep_[x]};
        rep_[x] = r;
        x       = next;
      }
      return r;
    }

    constexpr void unify_equivalences(const model& m)
    {
      for (const constraint& c : m.constraints()) {
        if (c.kind == constraint_kind::linear && c.rel == relation::equal && c.rhs == 0 && c.vars.size() == 2U
            && is_unit_diff(c.data[0], c.data[1])) {
          const std::uint32_t rx {find_rep(c.vars[0])};
          const std::uint32_t ry {find_rep(c.vars[1])};
          if (rx == ry) {
            continue;
          }
          const std::uint32_t keep {rx < ry ? rx : ry};
          const std::uint32_t drop {rx < ry ? ry : rx};
          rep_[drop] = keep;
          if (store_.restrict_min(keep, store_.min(drop)) == change::failed
              || store_.restrict_max(keep, store_.max(drop)) == change::failed) {
            root_unsat_ = true;
          }
          else {
            for (std::int64_t v {store_.min(keep)}; v <= store_.max(keep); v = store_.next(keep, v)) {
              if (!store_.contains(drop, v) && store_.remove(keep, v) == change::failed) {
                root_unsat_ = true;
                break;
              }
            }
          }
        }
      }
      for (std::uint32_t x {0}; x < rep_.size(); ++x) {
        rep_[x] = find_rep(x);
      }
    }

    [[nodiscard]] constexpr constraint remap_linear(const constraint& c) const
    {
      constraint out {c};
      if (c.kind == constraint_kind::reified_linear) {
        out.b = rep_[c.b];
      }
      out.vars.clear();
      out.data.clear();
      std::vector<std::pair<std::uint32_t, std::int64_t>> pairs;
      pairs.reserve(c.vars.size());
      for (std::size_t i {0}; i < c.vars.size(); ++i) {
        pairs.emplace_back(rep_[c.vars[i]], c.data[i]);
      }
      std::ranges::sort(pairs, [](const auto& a, const auto& b) { return a.first < b.first; });
      for (std::size_t i {0}; i < pairs.size();) {
        std::int64_t coef {0};
        std::size_t  j    {i};
        for (; j < pairs.size() && pairs[j].first == pairs[i].first; ++j) {
          coef += pairs[j].second;
        }
        if (coef != 0) {
          out.vars.push_back(pairs[i].first);
          out.data.push_back(coef);
        }
        i = j;
      }
      // An equality whose coefficients' gcd does not divide the constant has no integer solution: it becomes 0 = 1.
      // Bounds reasoning alone would find that out by shrinking the domains a few values at a time, which over wide
      // domains is millions of steps.
      // A disequality in the same case always holds: it becomes 0 != 1. Either way every remaining equality or
      // disequality of one term has a coefficient dividing its constant, which `linear_truth` relies on.
      if (out.rel != relation::less_equal && !out.vars.empty()) {
        std::int64_t g {0};
        for (const std::int64_t a : out.data) {
          g = std::gcd(g, a);
        }
        if (g > 1 && out.rhs % g != 0) { // a gcd of 1 divides every constant
          out.vars.clear();
          out.data.clear();
          out.rhs = 1;
        }
      }
      return out;
    }

    [[nodiscard]] constexpr constraint remap_vars(const constraint& c) const
    {
      constraint out {c};
      for (std::uint32_t& x : out.vars) {
        x = rep_[x];
      }
      return out;
    }

    constexpr std::uint32_t add_prop(const constraint& c,
                                     prop_kind         kind,
                                     std::uint8_t      band,
                                     bool              idempotent)
    {
      propagator p;
      p.kind       = kind;
      p.rel        = c.rel;
      p.mode       = c.mode;
      p.band       = band;
      p.idempotent = idempotent && !aliased(c.vars);
      p.b          = c.b;
      p.rhs        = c.rhs;
      p.vars_begin = vars_.size();
      vars_.insert(vars_.end(), c.vars.begin(), c.vars.end());
      p.vars_end   = vars_.size();
      p.data_begin = data_.size();
      data_.insert(data_.end(), c.data.begin(), c.data.end());
      p.data_end   = data_.size();
      const auto id {static_cast<std::uint32_t>(props_.size())};
      props_.push_back(p);
      queue_[band].push_back(id);
      active_bands_ |= static_cast<std::uint8_t>(1U << band);
      return id;
    }

    [[nodiscard]] static constexpr bool aliased(std::vector<std::uint32_t> vars)
    {
      std::ranges::sort(vars);
      return std::ranges::adjacent_find(vars) != vars.end();
    }

    constexpr void watch_all(std::uint32_t p,
                             std::uint8_t  events)
    {
      for (std::size_t i {props_[p].vars_begin}; i < props_[p].vars_end; ++i) {
        watches_[vars_[i]].push_back(watch {.prop = p, .events = events});
      }
    }

    [[nodiscard]] static constexpr std::uint32_t encode_lit(std::uint32_t var,
                                                            std::int64_t  pol) noexcept
    {
      return (var << 1U) | static_cast<std::uint32_t>(pol != 0 ? 1U : 0U);
    }

    constexpr void compile(const constraint& raw)
    {
      switch (raw.kind) {
        case constraint_kind::linear: {
            const constraint c {remap_linear(raw)};
            if (c.vars.empty() && c.rel == relation::equal && c.rhs == 0) {
              return;
            }
            if (c.rel == relation::less_equal) {
              watch_all(add_prop(c, prop_kind::linear_le, 1, true), on_bounds);
            }
            else if (c.rel == relation::equal) {
              const bool binary_scaled {c.vars.size() == 2U
                                        && (c.data[0] < -1 || c.data[0] > 1 || c.data[1] < -1 || c.data[1] > 1)};
              const bool domain_small  {c.level == consistency::domain && (c.vars.size() == 2U || c.vars.size() == 3U)};
              if (binary_scaled || domain_small) {
                watch_all(add_prop(c, prop_kind::linear_eq_domain, c.vars.size() == 2U ? 1 : 2, false), on_domain);
              }
              else {
                watch_all(add_prop(c, prop_kind::linear_eq, 1, false), on_bounds);
              }
            }
            else {
              watch_all(add_prop(c, prop_kind::linear_ne, 0, false), on_fix);
            }
            break;
          }
        case constraint_kind::reified_linear: {
            const constraint    c {remap_linear(raw)};
            const std::uint32_t p {add_prop(c, prop_kind::reified_linear, 1, false)};
            watch_all(p, c.rel == relation::less_equal ? on_bounds : on_domain);
            watches_[c.b].push_back(watch {.prop = p, .events = on_fix});
            break;
          }
        case constraint_kind::all_different: {
            const constraint c {remap_vars(raw)};
            // Domain consistency matches variables to values: over a wide domain, tens of millions of values. There
            // the constraint keeps bounds consistency (Hall intervals), whose cost does not grow with the domains.
            const bool any_wide {std::ranges::any_of(c.vars, [this](std::uint32_t x) { return store_.wide(x); })};
            if (c.level == consistency::domain && !any_wide) {
              const std::uint32_t p {add_prop(c, prop_kind::all_different_domain, 3, true)};
              props_[p].state = regin_mates_.size();
              regin_mates_.resize(regin_mates_.size() + c.vars.size(), 0);
              watch_all(p, on_domain);
            }
            else if (c.level != consistency::value) {
              watch_all(add_prop(c, prop_kind::all_different_bounds, 2, false), on_bounds);
            }
            else {
              const std::uint32_t p {add_prop(c, prop_kind::all_different_value, 0, false)};
              props_[p].state = store_.add_state((c.vars.size() + 63U) / 64U);
              watch_all(p, on_fix);
            }
            break;
          }
        case constraint_kind::element:
          compile_element(remap_vars(raw));
          break;
        case constraint_kind::var_element:
          watch_all(add_prop(remap_vars(raw), prop_kind::var_element, 2, false), on_domain);
          break;
        case constraint_kind::table:
          compile_table(remap_vars(raw));
          break;
        case constraint_kind::clause:
          compile_clause(remap_vars(raw));
          break;
        case constraint_kind::minimum:
          watch_all(add_prop(remap_vars(raw), prop_kind::minimum, 1, false), on_bounds);
          break;
        case constraint_kind::maximum:
          watch_all(add_prop(remap_vars(raw), prop_kind::maximum, 1, false), on_bounds);
          break;
        case constraint_kind::abs:
          watch_all(add_prop(remap_vars(raw), prop_kind::abs, 1, true), on_domain);
          break;
        default: { // constraint_kind::times
            const constraint c        {remap_vars(raw)};
            const bool       has_bool {(store_.min(c.vars[1]) >= 0 && store_.max(c.vars[1]) <= 1)
                                       || (store_.min(c.vars[2]) >= 0 && store_.max(c.vars[2]) <= 1)};
            watch_all(add_prop(c, prop_kind::times, 1, false), has_bool ? on_domain : on_bounds);
            break;
          }
      }
    }

    constexpr void compile_element(const constraint& c)
    {
      element_data ed;
      ed.pairs.reserve(c.data.size());
      for (std::size_t i {0}; i < c.data.size(); ++i) {
        ed.pairs.emplace_back(c.data[i], static_cast<std::int64_t>(i));
      }
      std::ranges::sort(ed.pairs);
      // A wide result keeps only the array's values, at the root and in one change (as a table's columns do).
      if (store_.wide(c.vars[1])) {
        std::vector<std::int64_t> array_values;
        for (const auto& pair : ed.pairs) {
          if (array_values.empty() || array_values.back() != pair.first) {
            array_values.push_back(pair.first);
          }
        }
        if (store_.restrict_to_values(c.vars[1], array_values) == change::failed) {
          root_unsat_ = true;
        }
      }
      const std::uint32_t p {add_prop(c, prop_kind::element, 2, true)};
      props_[p].aux = static_cast<std::uint32_t>(elements_.size());
      elements_.push_back(std::move(ed));
      watch_all(p, on_domain);
    }

    constexpr void compile_clause(const constraint& raw)
    {
      constraint c;
      c.kind = constraint_kind::clause;
      bool satisfied {false};
      for (std::size_t i {0}; i < raw.vars.size(); ++i) {
        const std::uint32_t x   {raw.vars[i]};
        const std::int64_t  pol {raw.data[i]};
        const truth         t   {lit_truth(encode_lit(x, pol))};
        if (t == truth::holds) {
          satisfied = true;
          break;
        }
        if (t == truth::fails) {
          continue;
        }
        bool seen {false};
        for (std::size_t j {0}; j < c.vars.size(); ++j) {
          if (c.vars[j] == x) {
            if (c.data[j] != pol) {
              satisfied = true;
            }
            seen = true;
            break;
          }
        }
        if (satisfied) {
          break;
        }
        if (!seen) {
          c.vars.push_back(x);
          c.data.push_back(pol);
        }
      }
      if (satisfied) {
        return;
      }
      const std::uint32_t p {add_prop(c, prop_kind::clause, 0, true)};
      props_[p].state = clause_watch_.size();
      clause_watch_.push_back(0);
      clause_watch_.push_back(c.vars.size() > 1U ? 1U : 0U);
      if (c.vars.size() >= 2U) {
        const std::uint32_t lit0 {encode_lit(c.vars[0], c.data[0])};
        const std::uint32_t lit1 {encode_lit(c.vars[1], c.data[1])};
        lit_watches_[lit0].push_back(lit_watch {.prop = p, .blocker = lit1});
        lit_watches_[lit1].push_back(lit_watch {.prop = p, .blocker = lit0});
      }
    }

    constexpr void compile_table(const constraint& c)
    {
      const std::size_t arity {c.vars.size()};
      std::size_t       kept  {0};
      std::vector<bool> valid(c.data.size() / arity, false);
      for (std::size_t t {0}; t < valid.size(); ++t) {
        bool ok {true};
        for (std::size_t k {0}; k < arity; ++k) {
          ok = ok && store_.contains(c.vars[k], c.data[(t * arity) + k]);
        }
        valid[t] = ok;
        kept    += ok ? 1U : 0U;
      }
      table_data d;
      d.words = (kept + 63U) / 64U;
      d.kept  = kept;
      d.cols.resize(arity);
      std::size_t total_rows {0};
      if (kept > 0U) {
        std::vector<std::int64_t> col_vals;
        for (std::size_t k {0}; k < arity; ++k) {
          col_vals.clear();
          col_vals.reserve(kept);
          for (std::size_t t {0}; t < valid.size(); ++t) {
            if (valid[t]) {
              col_vals.push_back(c.data[(t * arity) + k]);
            }
          }
          std::ranges::sort(col_vals);
          const auto dup          {std::ranges::unique(col_vals)};
          col_vals.erase(dup.begin(), dup.end());
          // A wide domain keeps only its column's values, here at the root and in one change: the propagator
          // then scans as many values as the table has, never the millions of a wide domain one by one.
          if (store_.wide(c.vars[k]) && store_.restrict_to_values(c.vars[k], col_vals) == change::failed) {
            root_unsat_ = true;
          }
          table_column&      col  {d.cols[k]};
          const std::int64_t lo   {col_vals.front()};
          const std::int64_t hi   {col_vals.back()};
          const auto         span {static_cast<std::uint64_t>(hi - lo) + 1U}; // past a 32-bit std::size_t
          if (span <= (4U * col_vals.size()) + 64U) {
            col.dense = true;
            col.low   = lo;
            col.high  = hi;
            col.dense_rows.assign(static_cast<std::size_t>(span), no_prop);
            for (const std::int64_t v : col_vals) {
              col.dense_rows[static_cast<std::size_t>(v - lo)] = static_cast<std::uint32_t>(total_rows++);
            }
          }
          else {
            col.dense       = false;
            col.sparse_vals = col_vals;
            col.sparse_rows.reserve(col_vals.size());
            for (std::size_t idx {0}; idx < col_vals.size(); ++idx) {
              col.sparse_rows.push_back(static_cast<std::uint32_t>(total_rows++));
            }
          }
        }
        d.supports.assign(total_rows * d.words, 0);
        d.residue.assign(total_rows, 0);
        std::size_t bit {0};
        for (std::size_t t {0}; t < valid.size(); ++t) {
          if (!valid[t]) {
            continue;
          }
          for (std::size_t k {0}; k < arity; ++k) {
            const std::uint32_t row {table_row(d.cols[k], c.data[(t * arity) + k])};
            d.supports[(static_cast<std::size_t>(row) * d.words) + (bit / 64U)] |= std::uint64_t {1} << (bit % 64U);
          }
          ++bit;
        }
        d.live_begin      = store_.add_state(d.words);
        d.limit_state     = store_.add_state(1);
        d.last_size_begin = store_.add_state(arity);
        d.active.resize(d.words);
        for (std::size_t w {0}; w < d.words; ++w) {
          d.active[w] = w;
          const std::size_t left {kept - (w * 64U)};
          store_.set_state(d.live_begin + w, left >= 64U ? ~std::uint64_t {0} : (std::uint64_t {1} << left) - 1U);
        }
        store_.set_state(d.limit_state, d.words);
      }
      constraint without_tuples {c};
      without_tuples.data.clear();
      const std::uint32_t p     {add_prop(without_tuples, prop_kind::table, 3, true)};
      props_[p].aux = static_cast<std::uint32_t>(tables_.size());
      tables_.push_back(std::move(d));
      watch_all(p, on_domain);
    }

    [[nodiscard]] static constexpr std::uint32_t table_row(const table_column& col,
                                                           std::int64_t        v) noexcept
    {
      if (col.dense) {
        if (v < col.low || v > col.high) {
          return no_prop;
        }
        return col.dense_rows[static_cast<std::size_t>(v - col.low)];
      }
      const auto it {std::ranges::lower_bound(col.sparse_vals, v)};
      if (it == col.sparse_vals.end() || *it != v) {
        return no_prop;
      }
      return col.sparse_rows[static_cast<std::size_t>(it - col.sparse_vals.begin())];
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Propagation
    // ---------------------------------------------------------------------------------------------------------------

    constexpr void clear_queues() noexcept
    {
      if (clause_head_ < clause_queue_.size()) {
        clause_queue_.clear();
        clause_head_ = 0;
      }
      if (learnt_bool_head_ < learnt_bool_queue_.size()) {
        learnt_bool_queue_.clear();
        learnt_bool_head_ = 0;
      }
      if (learnt_int_head_ < learnt_int_queue_.size()) {
        for (std::size_t i {learnt_int_head_}; i < learnt_int_queue_.size(); ++i) {
          learnt_int_queued_[learnt_int_queue_[i]] = 0;
        }
        learnt_int_queue_.clear();
        learnt_int_head_ = 0;
      }
      while (active_bands_ != 0U) {
        const auto k {static_cast<std::size_t>(std::countr_zero(active_bands_))};
        active_bands_ &= static_cast<std::uint8_t>(active_bands_ - 1U);
        for (std::size_t i {head_[k]}; i < queue_[k].size(); ++i) {
          queued_[queue_[k][i]] = 0;
        }
        queue_[k].clear();
        head_[k] = 0;
      }
    }

    constexpr bool finish_change(std::uint32_t x,
                                 atom_op       op,
                                 std::int64_t  val,
                                 std::uint32_t aux,
                                 std::size_t   mark_before,
                                 change        c)
    {
      if (c == change::failed) {
        if (recording_ && decision_level_ > 0U) {
          fail_has_atom_ = true;
          fail_atom_     = atom {.var = x, .op = op, .val = val};
          fail_rkind_    = cur_rkind_;
          fail_rid_      = cur_rid_;
          fail_aux_      = aux;
        }
        return false;
      }
      const trail_entry& saved {store_.trail_at(mark_before)};
      if (recording_) {
        if (decision_level_ == 0U) {
          root_min_[x] = store_.min(x);
          root_max_[x] = store_.max(x);
        }
        else {
          const auto idx {static_cast<std::uint32_t>(prop_trail_.size())};
          prop_trail_.push_back(trail_event {
            .var            = x,
            .op             = op,
            .val            = val,
            .level          = decision_level_,
            .rkind          = cur_rkind_,
            .reason_id      = cur_rid_,
            .aux            = aux,
            .store_before   = mark_before,
            .store_after    = store_.mark(),
            .old_min        = saved.min,
            .old_max        = saved.max,
            .prev_var_event = var_event_head_[x],
          });
          var_event_head_[x] = idx;
        }
      }
      std::uint8_t mask {on_domain};
      if (c != change::domain) {
        mask = c == change::fixed ? fix_events : bound_events;
      }
      if (is_bool_[x] != 0U) {
        const std::uint32_t false_lit {encode_lit(x, store_.min(x) == 0 ? 1 : 0)};
        if (!lit_watches_[false_lit].empty()) {
          clause_queue_.push_back(false_lit);
        }
        if (active_learnts_ > 0U && !learnt_bool_watches_[false_lit].empty()) {
          learnt_bool_queue_.push_back(false_lit);
        }
      }
      else if (active_learnts_ > 0U) {
        const std::uint8_t wm {int_watch_mask_[x]};
        if (wm != 0U) {
          if ((wm & 1U) != 0U && store_.max(x) < saved.max) {
            queue_int_watch(x, 0U);
          }
          if ((wm & 2U) != 0U && store_.min(x) > saved.min) {
            queue_int_watch(x, 1U);
          }
          if ((wm & 4U) != 0U) {
            queue_int_watch(x, 2U);
          }
          if ((wm & 8U) != 0U && c == change::fixed) {
            queue_int_watch(x, 3U);
          }
        }
      }
      for (const watch& w : watches_[x]) {
        if ((w.events & mask) != 0 && (w.prop != current_ || !props_[w.prop].idempotent)) {
          enqueue(w.prop);
        }
      }
      return true;
    }

    [[nodiscard]] constexpr std::uint32_t var_at(const propagator& p,
                                                 std::size_t       i) const noexcept
    {
      return vars_[p.vars_begin + i];
    }

    [[nodiscard]] constexpr std::int64_t data_at(const propagator& p,
                                                 std::size_t       i) const noexcept
    {
      return data_[p.data_begin + i];
    }

    [[nodiscard]] static constexpr std::size_t arity(const propagator& p) noexcept
    {
      return p.vars_end - p.vars_begin;
    }

    [[nodiscard]] constexpr truth lit_truth(std::uint32_t lit) const noexcept
    {
      const std::uint32_t x {lit >> 1U};
      if (!store_.fixed(x)) {
        return truth::open;
      }
      return store_.min(x) == static_cast<std::int64_t>(lit & 1U) ? truth::holds : truth::fails;
    }

    constexpr bool propagate_clauses()
    {
      while (clause_head_ < clause_queue_.size()) {
        const std::uint32_t     false_lit {clause_queue_[clause_head_++]};
        std::vector<lit_watch>& list      {lit_watches_[false_lit]};
        std::size_t             write     {0};
        std::size_t             read      {0};
        while (read < list.size()) {
          lit_watch w {list[read++]};
          if (lit_truth(w.blocker) == truth::holds) {
            list[write++] = w;
            continue;
          }
          const propagator& p {props_[w.prop]};
          ++propagations_;
          std::size_t s0      {clause_watch_[p.state]};
          std::size_t s1      {clause_watch_[p.state + 1U]};
          if (encode_lit(var_at(p, s0), data_at(p, s0)) != false_lit) {
            std::swap(s0, s1);
            clause_watch_[p.state]      = s0;
            clause_watch_[p.state + 1U] = s1;
          }
          const std::uint32_t other_lit {encode_lit(var_at(p, s1), data_at(p, s1))};
          const truth         other_st  {lit_truth(other_lit)};
          if (other_st == truth::holds) {
            w.blocker     = other_lit;
            list[write++] = w;
            continue;
          }
          const std::size_t n     {arity(p)};
          bool              moved {false};
          for (std::size_t k {0}; k < n; ++k) {
            if (k != s0 && k != s1) {
              const std::uint32_t cand {encode_lit(var_at(p, k), data_at(p, k))};
              if (lit_truth(cand) != truth::fails) {
                clause_watch_[p.state]                        = k;
                lit_watches_[cand].push_back(lit_watch {.prop = w.prop, .blocker = other_lit});
                moved                                         = true;
                break;
              }
            }
          }
          if (moved) {
            continue;
          }
          list[write++] = w;
          if (other_st == truth::fails) {
            while (read < list.size()) {
              list[write++] = list[read++];
            }
            list.resize(write);
            failed_        = w.prop;
            fail_has_atom_ = false;
            fail_rkind_    = reason_kind::propagator;
            fail_rid_      = w.prop;
            return false;
          }
          cur_rkind_ = reason_kind::propagator;
          cur_rid_   = w.prop;
          (void)assign(other_lit >> 1U, static_cast<std::int64_t>(other_lit & 1U), 0);
        }
        list.resize(write);
      }
      clause_queue_.clear();
      clause_head_ = 0;
      return true;
    }

    constexpr bool run(const propagator& p)
    {
      switch (p.kind) {
        case prop_kind::linear_le:
          return linear_le(p, 1, p.rhs, 0);
        case prop_kind::linear_eq:
          return linear_eq(p, p.rhs, 0);
        case prop_kind::linear_eq_domain:
          return linear_eq_domain(p);
        case prop_kind::linear_ne:
          return linear_ne(p, 0);
        case prop_kind::reified_linear:
          return reified(p);
        case prop_kind::all_different_value:
          return all_different_value(p);
        case prop_kind::all_different_domain:
          return all_different_domain(p);
        case prop_kind::all_different_bounds:
          return all_different_bounds(p);
        case prop_kind::element:
          return element(p);
        case prop_kind::var_element:
          return var_element(p);
        case prop_kind::table:
          return table(p);
        case prop_kind::clause:
          return clause_initial(p);
        case prop_kind::minimum:
          return extremum(p, false);
        case prop_kind::maximum:
          return extremum(p, true);
        case prop_kind::abs:
          return absolute(p);
        default: // prop_kind::times
          return times(p);
      }
    }

    constexpr bool clause_initial(const propagator& p)
    {
      const std::size_t n {arity(p)};
      if (n == 0U) {
        return false;
      }
      std::size_t open_count {0};
      std::size_t open_pos   {0};
      for (std::size_t k {0}; k < n; ++k) {
        const truth t {lit_truth(encode_lit(var_at(p, k), data_at(p, k)))};
        if (t == truth::holds) {
          return true;
        }
        if (t == truth::open) {
          ++open_count;
          open_pos = k;
        }
      }
      if (open_count == 0U) {
        return false;
      }
      if (open_count == 1U) {
        (void)assign(var_at(p, open_pos), data_at(p, open_pos), 0);
      }
      return true;
    }

    constexpr bool linear_le(const propagator& p,
                             std::int64_t      sign,
                             std::int64_t      c,
                             std::uint32_t     aux)
    {
      const std::size_t n        {arity(p)};
      std::int64_t      low      {0};
      std::int64_t      max_span {0};
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x    {var_at(p, i)};
        const std::int64_t  k    {sign * data_at(p, i)};
        const std::int64_t  lo_x {store_.min(x)};
        const std::int64_t  hi_x {store_.max(x)};
        const std::int64_t  ak   {k > 0 ? k : -k};
        const std::int64_t  span {ak * (hi_x - lo_x)};
        low     += k * (k > 0 ? lo_x : hi_x);
        max_span = span > max_span ? span : max_span;
      }
      if (low > c) {
        fail_aux_ = aux;
        return false;
      }
      const std::int64_t total_slack {c - low};
      if (total_slack >= max_span) {
        return true;
      }
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x    {var_at(p, i)};
        const std::int64_t  k    {sign * data_at(p, i)};
        const std::int64_t  lo_x {store_.min(x)};
        const std::int64_t  hi_x {store_.max(x)};
        const std::int64_t  ak   {k > 0 ? k : -k};
        if (total_slack >= ak * (hi_x - lo_x)) {
          continue;
        }
        const std::int64_t delta {ak == 1 ? total_slack : total_slack / ak};
        if (k > 0) {
          (void)restrict_max(x, lo_x + delta, aux);
        }
        else {
          (void)restrict_min(x, hi_x - delta, aux);
        }
      }
      return true;
    }

    constexpr bool linear_eq(const propagator& p,
                             std::int64_t      c,
                             std::uint32_t     aux_base)
    {
      const std::size_t n        {arity(p)};
      std::int64_t      low      {0};
      std::int64_t      high     {0};
      std::int64_t      max_span {0};
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x    {var_at(p, i)};
        const std::int64_t  a    {data_at(p, i)};
        const std::int64_t  lo_x {store_.min(x)};
        const std::int64_t  hi_x {store_.max(x)};
        const std::int64_t  aa   {a > 0 ? a : -a};
        const std::int64_t  span {aa * (hi_x - lo_x)};
        if (a > 0) {
          low  += a * lo_x;
          high += a * hi_x;
        }
        else {
          low  += a * hi_x;
          high += a * lo_x;
        }
        max_span = span > max_span ? span : max_span;
      }
      if (low > c) {
        fail_aux_ = aux_base;
        return false;
      }
      if (high < c) {
        fail_aux_ = aux_base + 1U;
        return false;
      }
      const std::int64_t slack_hi {c - low};
      const std::int64_t slack_lo {high - c};
      if (slack_hi >= max_span && slack_lo >= max_span) {
        return true;
      }
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x    {var_at(p, i)};
        const std::int64_t  a    {data_at(p, i)};
        const std::int64_t  lo_x {store_.min(x)};
        const std::int64_t  hi_x {store_.max(x)};
        const std::int64_t  aa   {a > 0 ? a : -a};
        const std::int64_t  span {aa * (hi_x - lo_x)};
        if (slack_hi < span) {
          const std::int64_t delta {aa == 1 ? slack_hi : slack_hi / aa};
          if (a > 0) {
            (void)restrict_max(x, lo_x + delta, aux_base);
          }
          else {
            (void)restrict_min(x, hi_x - delta, aux_base);
          }
        }
        if (slack_lo < span) {
          const std::int64_t delta {aa == 1 ? slack_lo : slack_lo / aa};
          if (a > 0) {
            if (!restrict_min(x, hi_x - delta, aux_base + 1U)) {
              return false;
            }
          }
          else if (!restrict_max(x, lo_x + delta, aux_base + 1U)) {
            return false;
          }
        }
      }
      return true;
    }

    constexpr bool linear_eq_domain(const propagator& p)
    {
      if (!linear_eq(p, p.rhs, 0)) {
        return false;
      }
      const std::size_t n {arity(p)};
      if (n == 2U) {
        const std::uint32_t x0 {var_at(p, 0)};
        const std::uint32_t x1 {var_at(p, 1)};
        if (store_.size(x0) > 1024U || store_.size(x1) > 1024U) {
          return true;
        }
        const std::int64_t a0 {data_at(p, 0)};
        const std::int64_t a1 {data_at(p, 1)};
        for (std::int64_t v {store_.min(x0)}; v <= store_.max(x0); v = store_.next(x0, v)) {
          const std::int64_t rem {p.rhs - (a0 * v)};
          if ((rem % a1 != 0 || !store_.contains(x1, rem / a1)) && !remove(x0, v, 2U)) {
            return false;
          }
        }
        for (std::int64_t v {store_.min(x1)}; v <= store_.max(x1); v = store_.next(x1, v)) {
          const std::int64_t rem {p.rhs - (a1 * v)};
          if (rem % a0 != 0 || !store_.contains(x0, rem / a0)) {
            (void)remove(x1, v, 3U);
          }
        }
        return true;
      }
      std::array<std::size_t, 3> idx {0, 1, 2};
      if (store_.size(var_at(p, idx[0])) > store_.size(var_at(p, idx[1]))) {
        std::swap(idx[0], idx[1]);
      }
      if (store_.size(var_at(p, idx[1])) > store_.size(var_at(p, idx[2]))) {
        std::swap(idx[1], idx[2]);
      }
      if (store_.size(var_at(p, idx[0])) > store_.size(var_at(p, idx[1]))) {
        std::swap(idx[0], idx[1]);
      }
      const std::uint32_t x0 {var_at(p, idx[0])};
      const std::uint32_t x1 {var_at(p, idx[1])};
      const std::uint32_t x2 {var_at(p, idx[2])};
      // Enumerated pairs of the two smallest domains, checked against the largest, which a wide domain may leave
      // too large to list: bounds then (linear_eq above) suffice.
      if (store_.size(x1) > 1024U || store_.size(x0) * store_.size(x1) > 1024U // sizes ordered: x0's <= x1's
          || (store_.wide(x2) && store_.size(x2) > wide_scan_limit)) {
        return true;
      }
      const auto s0 {static_cast<std::size_t>(store_.size(x0))};
      const auto s1 {static_cast<std::size_t>(store_.size(x1))};
      const auto s2 {static_cast<std::size_t>(store_.size(x2))};
      lin_dom_vals_[0].clear();
      lin_dom_vals_[1].clear();
      lin_dom_vals_[2].clear();
      store_.append_values(x0, 0, lin_dom_vals_[0]);
      store_.append_values(x1, 0, lin_dom_vals_[1]);
      store_.append_values(x2, 0, lin_dom_vals_[2]);
      lin_dom_sup_[0].assign(s0, 0);
      lin_dom_sup_[1].assign(s1, 0);
      lin_dom_sup_[2].assign(s2, 0);
      const std::int64_t a0 {data_at(p, idx[0])};
      const std::int64_t a1 {data_at(p, idx[1])};
      const std::int64_t a2 {data_at(p, idx[2])};
      for (std::size_t i0 {0}; i0 < s0; ++i0) {
        const std::int64_t r0 {p.rhs - (a0 * lin_dom_vals_[0][i0])};
        for (std::size_t i1 {0}; i1 < s1; ++i1) {
          const std::int64_t rem {r0 - (a1 * lin_dom_vals_[1][i1])};
          if (rem % a2 == 0) {
            const std::int64_t v2 {rem / a2};
            if (store_.contains(x2, v2)) {
              lin_dom_sup_[0][i0] = 1;
              lin_dom_sup_[1][i1] = 1;
              const auto it {std::ranges::lower_bound(lin_dom_vals_[2], v2)};
              lin_dom_sup_[2][static_cast<std::size_t>(it - lin_dom_vals_[2].begin())] = 1;
            }
          }
        }
      }
      for (std::size_t k {0}; k < 3U; ++k) {
        const std::uint32_t x   {var_at(p, idx[k])};
        const auto          aux {static_cast<std::uint32_t>(2U + idx[k])};
        for (std::size_t i {0}; i < lin_dom_vals_[k].size(); ++i) {
          if (lin_dom_sup_[k][i] == 0U && !remove(x, lin_dom_vals_[k][i], aux)) {
            return false;
          }
        }
      }
      return true;
    }

    constexpr bool linear_ne(const propagator& p,
                             std::uint32_t     aux)
    {
      std::int64_t fixed_sum  {0};
      std::size_t  free_count {0};
      std::size_t  last       {0};
      for (std::size_t i {0}; i < arity(p); ++i) {
        const std::uint32_t x {var_at(p, i)};
        if (store_.fixed(x)) {
          fixed_sum += data_at(p, i) * store_.min(x);
        }
        else {
          ++free_count;
          if (free_count > 1U) {
            return true;
          }
          last = i;
        }
      }
      if (free_count == 0U) {
        if (fixed_sum == p.rhs) {
          fail_aux_ = aux;
          return false;
        }
        return true;
      }
      const std::int64_t rest {p.rhs - fixed_sum};
      if (rest % data_at(p, last) == 0) {
        (void)remove(var_at(p, last), rest / data_at(p, last), aux);
      }
      return true;
    }

    constexpr bool enforce(const propagator& p,
                           relation          rel,
                           bool              negated)
    {
      const std::uint32_t aux_base {negated ? 2U : 0U};
      if (negated) {
        if (rel == relation::less_equal) {
          return linear_le(p, -1, -p.rhs - 1, aux_base);
        }
        rel = rel == relation::equal ? relation::not_equal : relation::equal;
      }
      if (rel == relation::less_equal) {
        return linear_le(p, 1, p.rhs, aux_base);
      }
      if (rel == relation::equal) {
        if (arity(p) == 2U && p.rhs == 0 && is_unit_diff(data_at(p, 0), data_at(p, 1))) {
          return sync_equal(var_at(p, 0), var_at(p, 1), aux_base);
        }
        return linear_eq(p, p.rhs, aux_base);
      }
      return linear_ne(p, aux_base);
    }

    [[nodiscard]] constexpr truth linear_truth(const propagator& p) const
    {
      const std::size_t n {arity(p)};
      if (n == 1U) {
        const std::uint32_t x {var_at(p, 0)};
        const std::int64_t  a {data_at(p, 0)};
        if (p.rel == relation::less_equal) {
          const std::int64_t low  {a * (a > 0 ? store_.min(x) : store_.max(x))};
          const std::int64_t high {a * (a > 0 ? store_.max(x) : store_.min(x))};
          if (high <= p.rhs) {
            return truth::holds;
          }
          return low > p.rhs ? truth::fails : truth::open;
        }
        const bool possible {store_.contains(x, p.rhs / a)}; // a divides rhs: the gcd normalisation saw to it
        truth      eq_t     {truth::open};
        if (!possible) {
          eq_t = truth::fails;
        }
        else if (store_.fixed(x)) {
          eq_t = truth::holds;
        }
        if (p.rel == relation::equal || eq_t == truth::open) {
          return eq_t;
        }
        return eq_t == truth::holds ? truth::fails : truth::holds;
      }
      if (n == 2U && p.rel != relation::less_equal && p.rhs == 0 && is_unit_diff(data_at(p, 0), data_at(p, 1))) {
        const std::uint32_t x    {var_at(p, 0)};
        const std::uint32_t y    {var_at(p, 1)};
        truth               eq_t {truth::open};
        if (store_.disjoint(x, y)) {
          eq_t = truth::fails;
        }
        else if (store_.fixed(x) && store_.fixed(y)) {
          eq_t = truth::holds;
        }
        if (p.rel == relation::equal || eq_t == truth::open) {
          return eq_t;
        }
        return eq_t == truth::holds ? truth::fails : truth::holds;
      }
      std::int64_t low        {0};
      std::int64_t high       {0};
      std::int64_t fixed_sum  {0};
      std::size_t  free_count {0};
      std::size_t  last       {0};
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t x {var_at(p, i)};
        const std::int64_t  a {data_at(p, i)};
        low  += a * (a > 0 ? store_.min(x) : store_.max(x));
        high += a * (a > 0 ? store_.max(x) : store_.min(x));
        if (store_.fixed(x)) {
          fixed_sum += a * store_.min(x);
        }
        else {
          ++free_count;
          last = i;
        }
      }
      if (p.rel == relation::less_equal) {
        if (high <= p.rhs) {
          return truth::holds;
        }
        return low > p.rhs ? truth::fails : truth::open;
      }
      truth equal {truth::open};
      if (free_count == 0U) {
        equal = fixed_sum == p.rhs ? truth::holds : truth::fails;
      }
      else if (p.rhs < low || p.rhs > high) {
        equal = truth::fails;
      }
      else if (free_count == 1U) {
        const std::int64_t rest {p.rhs - fixed_sum};
        const std::int64_t a    {data_at(p, last)};
        equal = (rest % a != 0 || !store_.contains(var_at(p, last), rest / a)) ? truth::fails : truth::open;
      }
      if (p.rel == relation::equal || equal == truth::open) {
        return equal;
      }
      return equal == truth::holds ? truth::fails : truth::holds;
    }

    constexpr bool reified(const propagator& p)
    {
      if (store_.fixed(p.b)) {
        if (store_.min(p.b) == 1) {
          return enforce(p, p.rel, false);
        }
        return p.mode == reification::implication || enforce(p, p.rel, true);
      }
      const truth t {linear_truth(p)};
      if (t == truth::fails) {
        (void)assign(p.b, 0, 4);
      }
      else if (t == truth::holds && p.mode == reification::equivalence) {
        (void)assign(p.b, 1, 4);
      }
      return true;
    }

    constexpr bool sync_equal(std::uint32_t a,
                              std::uint32_t b,
                              std::uint32_t aux)
    {
      if (!restrict_min(a, store_.min(b), aux) || !restrict_max(a, store_.max(b), aux)) {
        return false;
      }
      (void)restrict_min(b, store_.min(a), aux);
      if (!restrict_max(b, store_.max(a), aux)) {
        return false;
      }
      if (store_.size(a) <= 64U) {
        for (std::int64_t v {store_.min(a)}; v <= store_.max(a); v = store_.next(a, v)) {
          if (!store_.contains(b, v) && !remove(a, v, aux)) {
            return false;
          }
        }
      }
      if (store_.size(b) <= 64U) {
        for (std::int64_t v {store_.min(b)}; v <= store_.max(b); v = store_.next(b, v)) {
          if (!store_.contains(a, v) && !remove(b, v, aux)) {
            return false;
          }
        }
      }
      return true;
    }

    constexpr bool all_different_value(const propagator& p)
    {
      const std::size_t n {arity(p)};
      for (std::size_t base {0}; base < n; base += 64U) {
        const std::size_t word {p.state + (base / 64U)};
        std::uint64_t     done {store_.state(word)};
        const std::size_t end  {base + 64U < n ? base + 64U : n};
        for (std::size_t i {base}; i < end; ++i) {
          const std::uint64_t bit {std::uint64_t {1} << (i - base)};
          if ((done & bit) != 0U) {
            continue;
          }
          const std::uint32_t x {vars_[p.vars_begin + i]};
          if (!store_.fixed(x)) {
            continue;
          }
          done |= bit;
          store_.set_state(word, done);
          const std::int64_t v {store_.min(x) + data_[p.data_begin + i]};
          for (std::size_t j {0}; j < n; ++j) {
            if (j != i && !remove(vars_[p.vars_begin + j], v - data_[p.data_begin + j], static_cast<std::uint32_t>(i))) {
              return false;
            }
          }
        }
      }
      return true;
    }

    constexpr bool all_different_domain(const propagator& p)
    {
      const std::size_t n {arity(p)};
      while (true) {
        peeled_.assign(n, 0);
        stack_.clear();
        for (std::size_t i {0}; i < n; ++i) {
          if (store_.fixed(var_at(p, i))) {
            peeled_[i] = 1;
            stack_.push_back(static_cast<std::uint32_t>(i));
          }
        }
        while (!stack_.empty()) {
          const std::uint32_t i {stack_.back()};
          stack_.pop_back();
          const std::int64_t v  {store_.min(var_at(p, i)) + data_at(p, i)};
          for (std::size_t j {0}; j < n; ++j) {
            if (j == i) {
              continue;
            }
            const std::uint32_t y {var_at(p, j)};
            if (!remove(y, v - data_at(p, j), i)) {
              return false;
            }
            if (peeled_[j] == 0U && store_.fixed(y)) {
              peeled_[j] = 1;
              stack_.push_back(static_cast<std::uint32_t>(j));
            }
          }
        }
        unfixed_.clear();
        for (std::size_t i {0}; i < n; ++i) {
          if (peeled_[i] == 0U) {
            unfixed_.push_back(static_cast<std::uint32_t>(i));
          }
        }
        const std::size_t total_unfixed {unfixed_.size()};
        if (total_unfixed <= 1U) {
          return true;
        }
        large_.clear();
        {
          std::size_t w {0};
          for (std::size_t i {0}; i < total_unfixed; ++i) {
            const std::uint32_t pos {unfixed_[i]};
            if (store_.size(var_at(p, pos)) >= total_unfixed) {
              large_.push_back(pos);
            }
            else {
              unfixed_[w++] = pos;
            }
          }
          unfixed_.resize(w);
        }
        while (!unfixed_.empty()) {
          const std::size_t cur_s {unfixed_.size()};
          std::size_t       w     {0};
          for (std::size_t i {0}; i < cur_s; ++i) {
            const std::uint32_t pos {unfixed_[i]};
            if (store_.size(var_at(p, pos)) > cur_s) {
              large_.push_back(pos);
            }
            else {
              unfixed_[w++] = pos;
            }
          }
          if (w == cur_s) {
            break;
          }
          unfixed_.resize(w);
        }
        const std::size_t k {unfixed_.size()};
        if (k == 0U) {
          return true;
        }
        cells_.clear();
        adjacency_begin_.assign(k + 1U, 0);
        for (std::size_t u {0}; u < k; ++u) {
          const std::uint32_t pos {unfixed_[u]};
          store_.append_values(var_at(p, pos), data_at(p, pos), cells_);
          adjacency_begin_[u + 1U] = cells_.size();
        }
        index_values(k);
        const std::size_t m {values_.size()};
        left_mate_.assign(k, graph::no_vertex);
        right_mate_.assign(m, graph::no_vertex);
        for (std::size_t u {0}; u < k; ++u) {
          const std::uint32_t pos  {unfixed_[u]};
          const std::int64_t  hint {regin_mates_[p.state + pos]};
          const auto          j    {value_index(hint)};
          if (j < m && values_[j] == hint && right_mate_[j] == graph::no_vertex
              && store_.contains(var_at(p, pos), hint - data_at(p, pos))) {
            left_mate_[u]  = j;
            right_mate_[j] = static_cast<std::uint32_t>(u);
          }
        }
        bool complete {true};
        for (std::size_t u {0}; u < k; ++u) {
          for (std::size_t e {adjacency_begin_[u]}; e < adjacency_begin_[u + 1U] && left_mate_[u] == graph::no_vertex;
               ++e) {
            if (right_mate_[adjacency_[e]] == graph::no_vertex) {
              left_mate_[u]              = adjacency_[e];
              right_mate_[adjacency_[e]] = static_cast<std::uint32_t>(u);
            }
          }
          complete = complete && left_mate_[u] != graph::no_vertex;
        }
        if (!complete) {
          rows_.resize(k);
          for (std::size_t u {0}; u < k; ++u) {
            rows_[u].assign(adjacency_.begin() + static_cast<std::ptrdiff_t>(adjacency_begin_[u]),
                            adjacency_.begin() + static_cast<std::ptrdiff_t>(adjacency_begin_[u + 1U]));
          }
          graph::bipartite_matching matching {graph::hopcroft_karp(k, m, rows_, left_mate_)};
          if (matching.size < k) {
            return false;
          }
          left_mate_  = std::move(matching.left_mate);
          right_mate_ = std::move(matching.right_mate);
        }
        for (std::size_t u {0}; u < k; ++u) {
          regin_mates_[p.state + unfixed_[u]] = values_[left_mate_[u]];
        }
        to_begin_.assign(m + 1U, 0);
        for (std::size_t u {0}; u < k; ++u) {
          for (std::size_t e {adjacency_begin_[u]}; e < adjacency_begin_[u + 1U]; ++e) {
            to_begin_[adjacency_[e] + 1U] += left_mate_[u] == adjacency_[e] ? 0U : 1U;
          }
        }
        for (std::size_t j {0}; j < m; ++j) {
          to_begin_[j + 1U] += to_begin_[j];
        }
        to_positions_.assign(to_begin_[m], 0);
        cursor_.assign(to_begin_.begin(), to_begin_.end() - 1);
        for (std::size_t u {0}; u < k; ++u) {
          for (std::size_t e {adjacency_begin_[u]}; e < adjacency_begin_[u + 1U]; ++e) {
            if (left_mate_[u] != adjacency_[e]) {
              to_positions_[cursor_[adjacency_[e]]++] = static_cast<std::uint32_t>(u);
            }
          }
        }
        reached_.assign(m, 0);
        stack_.clear();
        std::size_t reached_matched {0};
        for (std::size_t j {0}; j < m; ++j) {
          if (right_mate_[j] == graph::no_vertex) {
            reached_[j] = 1;
            stack_.push_back(static_cast<std::uint32_t>(j));
          }
        }
        while (!stack_.empty()) {
          const std::uint32_t j {stack_.back()};
          stack_.pop_back();
          for (std::size_t e {to_begin_[j]}; e < to_begin_[j + 1U]; ++e) {
            const std::uint32_t mate {left_mate_[to_positions_[e]]};
            if (reached_[mate] == 0U) {
              reached_[mate] = 1;
              ++reached_matched;
              stack_.push_back(mate);
            }
          }
        }
        if (reached_matched == k) {
          return true;
        }
        residual_components(k, m);
        for (std::size_t u {0}; u < k; ++u) {
          const std::uint32_t pos {unfixed_[u]};
          for (std::size_t e {adjacency_begin_[u]}; e < adjacency_begin_[u + 1U]; ++e) {
            const std::uint32_t j {adjacency_[e]};
            if (left_mate_[u] != j && reached_[j] == 0U && label_[u] != label_[k + j]
                && !remove(var_at(p, pos), values_[j] - data_at(p, pos), static_cast<std::uint32_t>(n + pos))) {
              return false;
            }
          }
        }
        bool changed_large {false};
        for (std::size_t j {0}; j < m; ++j) {
          if (reached_[j] != 0U) {
            continue;
          }
          for (const std::uint32_t pos : large_) {
            const std::uint32_t y {var_at(p, pos)};
            const std::int64_t  v {values_[j] - data_at(p, pos)};
            if (store_.contains(y, v)) {
              changed_large = true;
              if (!remove(y, v, static_cast<std::uint32_t>(n + pos))) {
                return false;
              }
            }
          }
        }
        if (!changed_large) {
          return true;
        }
      }
    }

    constexpr void residual_components(std::size_t k,
                                       std::size_t m)
    {
      const std::size_t total {k + m};
      index_.assign(total, graph::no_vertex);
      low_.assign(total, 0);
      label_.assign(total, graph::no_vertex);
      on_stack_.assign(total, 0);
      stack_.clear();
      frames_.clear();
      std::uint32_t counter    {0};
      std::uint32_t components {0};
      const auto    successor = [&](std::uint32_t v, std::size_t idx) -> std::uint32_t {
                                  if (v < k) {
                                    return idx == 0U ? static_cast<std::uint32_t>(k + left_mate_[v]) : graph::no_vertex;
                                  }
                                  const std::size_t e {to_begin_[v - k] + idx};
                                  return e < to_begin_[v - k + 1U] ? to_positions_[e] : graph::no_vertex;
                                };
      for (std::size_t root {0}; root < total; ++root) {
        if (index_[root] != graph::no_vertex) {
          continue;
        }
        if (root < k ? reached_[left_mate_[root]] != 0U : reached_[root - k] != 0U) {
          continue;
        }
        frames_.emplace_back(static_cast<std::uint32_t>(root), 0);
        while (!frames_.empty()) {
          const std::uint32_t v {frames_.back().first};
          if (index_[v] == graph::no_vertex) {
            index_[v]    = counter;
            low_[v]      = counter;
            ++counter;
            stack_.push_back(v);
            on_stack_[v] = 1;
          }
          const std::uint32_t w {successor(v, frames_.back().second)};
          if (w != graph::no_vertex) {
            ++frames_.back().second;
            if (w < k ? reached_[left_mate_[w]] != 0U : reached_[w - k] != 0U) {
              continue;
            }
            if (index_[w] == graph::no_vertex) {
              frames_.emplace_back(w, 0);
            }
            else if (on_stack_[w] != 0U) {
              low_[v] = std::min(low_[v], index_[w]);
            }
            continue;
          }
          frames_.pop_back();
          if (low_[v] == index_[v]) {
            while (true) {
              const std::uint32_t top {stack_.back()};
              stack_.pop_back();
              on_stack_[top] = 0;
              label_[top]    = components;
              if (top == v) {
                break;
              }
            }
            ++components;
          }
          if (!frames_.empty()) {
            const std::uint32_t parent {frames_.back().first};
            low_[parent] = std::min(low_[parent], low_[v]);
          }
        }
      }
    }

    constexpr bool all_different_bounds(const propagator& p)
    {
      const std::size_t n {arity(p)};
      low_bounds_.resize(n);
      high_bounds_.resize(n);
      order_.resize(n);
      for (std::size_t i {0}; i < n; ++i) {
        low_bounds_[i]  = store_.min(var_at(p, i)) + data_at(p, i);
        high_bounds_[i] = store_.max(var_at(p, i)) + data_at(p, i);
        order_[i]       = static_cast<std::uint32_t>(i);
      }
      std::ranges::sort(order_, [&](std::uint32_t a, std::uint32_t b) { return high_bounds_[a] < high_bounds_[b]; });
      halls_.clear();
      for (std::size_t s {0}; s < n; ++s) {
        const std::int64_t a      {low_bounds_[s]};
        std::int64_t       inside {0};
        for (const std::uint32_t j : order_) {
          if (low_bounds_[j] < a) {
            continue;
          }
          ++inside;
          const std::int64_t b {high_bounds_[j]};
          if (inside > b - a + 1) {
            return false;
          }
          if (inside == b - a + 1) {
            halls_.emplace_back(a, b);
          }
        }
      }
      for (const auto& [a, b] : halls_) {
        for (std::size_t k {0}; k < n; ++k) {
          const std::int64_t lo {low_bounds_[k]};
          const std::int64_t hi {high_bounds_[k]};
          if (lo >= a && hi <= b) {
            continue;
          }
          const std::uint32_t x   {var_at(p, k)};
          const auto          pos {static_cast<std::uint32_t>(k)};
          if ((lo >= a && lo <= b && !restrict_min(x, b + 1 - data_at(p, k), pos))
              || (hi >= a && hi <= b && !restrict_max(x, a - 1 - data_at(p, k), pos))) {
            return false;
          }
        }
      }
      return true;
    }

    constexpr void index_values(std::size_t n)
    {
      values_.clear();
      adjacency_.assign(cells_.size(), 0);
      std::int64_t low  {cells_.front()};
      std::int64_t high {cells_.front()};
      for (std::size_t i {0}; i < n; ++i) {
        low  = std::min(low, cells_[adjacency_begin_[i]]);
        high = std::max(high, cells_[adjacency_begin_[i + 1U] - 1U]);
      }
      const auto range {static_cast<std::uint64_t>(high - low) + 1U}; // past a 32-bit std::size_t
      if (range <= (4U * cells_.size()) + 64U) {
        slot_.assign(static_cast<std::size_t>(range), graph::no_vertex);
        for (const std::int64_t v : cells_) {
          slot_[static_cast<std::size_t>(v - low)] = 0;
        }
        for (std::size_t k {0}; k < range; ++k) {
          if (slot_[k] == 0U) {
            slot_[k] = static_cast<std::uint32_t>(values_.size());
            values_.push_back(low + static_cast<std::int64_t>(k));
          }
        }
        for (std::size_t e {0}; e < cells_.size(); ++e) {
          adjacency_[e] = slot_[static_cast<std::size_t>(cells_[e] - low)];
        }
        return;
      }
      values_ = cells_;
      std::ranges::sort(values_);
      const auto repeated {std::ranges::unique(values_)};
      values_.erase(repeated.begin(), repeated.end());
      for (std::size_t e {0}; e < cells_.size(); ++e) {
        adjacency_[e] = value_index(cells_[e]);
      }
    }

    [[nodiscard]] constexpr std::uint32_t value_index(std::int64_t v) const
    {
      return static_cast<std::uint32_t>(std::ranges::lower_bound(values_, v) - values_.begin());
    }

    constexpr bool element(const propagator& p)
    {
      const std::uint32_t x     {var_at(p, 0)};
      const std::uint32_t y     {var_at(p, 1)};
      const auto          count {static_cast<std::int64_t>(p.data_end - p.data_begin)};
      if (!restrict_min(x, p.rhs, 0) || !restrict_max(x, p.rhs + count - 1, 0)) {
        return false;
      }
      if (store_.fixed(x)) {
        return assign(y, data_at(p, static_cast<std::size_t>(store_.min(x) - p.rhs)), 1);
      }
      for (std::int64_t i {store_.min(x)}; i <= store_.max(x); i = store_.next(x, i)) {
        if (!store_.contains(y, data_at(p, static_cast<std::size_t>(i - p.rhs))) && !remove(x, i, 2)) {
          return false;
        }
      }
      if (store_.fixed(x)) {
        return assign(y, data_at(p, static_cast<std::size_t>(store_.min(x) - p.rhs)), 1);
      }
      const auto& pairs {elements_[p.aux].pairs};
      std::size_t pos   {0};
      for (std::int64_t v {store_.min(y)}; v <= store_.max(y); v = store_.next(y, v)) {
        while (pos < pairs.size() && pairs[pos].first < v) {
          ++pos;
        }
        bool supported {false};
        while (pos < pairs.size() && pairs[pos].first == v) {
          if (store_.contains(x, pairs[pos].second + p.rhs)) {
            supported = true;
            break;
          }
          ++pos;
        }
        if (!supported) {
          (void)remove(y, v, 3);
        }
      }
      return true;
    }

    constexpr bool var_element(const propagator& p)
    {
      const std::uint32_t idx   {var_at(p, 0)};
      const std::uint32_t y     {var_at(p, 1)};
      const auto          count {static_cast<std::int64_t>(arity(p) - 2U)};
      if (!restrict_min(idx, p.rhs, 0) || !restrict_max(idx, p.rhs + count - 1, 0)) {
        return false;
      }
      if (store_.fixed(idx)) {
        return sync_equal(y, var_at(p, 2U + static_cast<std::size_t>(store_.min(idx) - p.rhs)), 1);
      }
      for (std::int64_t i {store_.min(idx)}; i <= store_.max(idx); i = store_.next(idx, i)) {
        const std::uint32_t elem {var_at(p, 2U + static_cast<std::size_t>(i - p.rhs))};
        if (store_.disjoint(y, elem) && !remove(idx, i, 2)) {
          return false;
        }
      }
      if (store_.fixed(idx)) {
        return sync_equal(y, var_at(p, 2U + static_cast<std::size_t>(store_.min(idx) - p.rhs)), 1);
      }
      const std::int64_t  first_i {store_.min(idx)};
      const std::uint32_t first_e {var_at(p, 2U + static_cast<std::size_t>(first_i - p.rhs))};
      std::int64_t        lo      {store_.min(first_e)};
      std::int64_t        hi      {store_.max(first_e)};
      for (std::int64_t i {store_.next(idx, first_i)}; i <= store_.max(idx); i = store_.next(idx, i)) {
        const std::uint32_t elem {var_at(p, 2U + static_cast<std::size_t>(i - p.rhs))};
        lo = std::min(lo, store_.min(elem));
        hi = std::max(hi, store_.max(elem));
      }
      (void)restrict_min(y, lo, 3);
      (void)restrict_max(y, hi, 4);
      if (store_.size(y) <= 64U) {
        for (std::int64_t v {store_.min(y)}; v <= store_.max(y); v = store_.next(y, v)) {
          bool supported {false};
          for (std::int64_t i {store_.min(idx)}; i <= store_.max(idx); i = store_.next(idx, i)) {
            if (store_.contains(var_at(p, 2U + static_cast<std::size_t>(i - p.rhs)), v)) {
              supported = true;
              break;
            }
          }
          if (!supported) {
            (void)remove(y, v, 5);
          }
        }
      }
      return true;
    }

    constexpr bool table(const propagator& p)
    {
      table_data& d {tables_[p.aux]};
      if (d.words == 0U) {
        return false;
      }
      std::size_t limit {static_cast<std::size_t>(store_.state(d.limit_state))};
      if (mask_.size() < d.words) {
        mask_.resize(d.words, 0);
      }
      for (std::size_t k {0}; k < arity(p); ++k) {
        const std::uint32_t x        {var_at(p, k)};
        const auto          cur_size {store_.size(x)};
        if (cur_size == store_.state(d.last_size_begin + k)) {
          continue;
        }
        store_.set_state(d.last_size_begin + k, cur_size);
        for (std::size_t idx {0}; idx < limit; ++idx) {
          mask_[d.active[idx]] = 0;
        }
        for (std::int64_t v {store_.min(x)}; v <= store_.max(x); v = store_.next(x, v)) {
          const std::uint32_t row {table_row(d.cols[k], v)};
          if (row == no_prop) {
            continue;
          }
          const std::size_t base {static_cast<std::size_t>(row) * d.words};
          for (std::size_t idx {0}; idx < limit; ++idx) {
            const std::size_t w {d.active[idx]};
            mask_[w] |= d.supports[base + w];
          }
        }
        for (std::size_t idx {0}; idx < limit;) {
          const std::size_t   w        {d.active[idx]};
          const std::uint64_t new_word {store_.state(d.live_begin + w) & mask_[w]};
          store_.set_state(d.live_begin + w, new_word);
          if (new_word == 0U) {
            --limit;
            std::swap(d.active[idx], d.active[limit]);
          }
          else {
            ++idx;
          }
        }
        store_.set_state(d.limit_state, limit);
        if (limit == 0U) {
          return false;
        }
      }
      for (std::size_t k {0}; k < arity(p); ++k) {
        const std::uint32_t x   {var_at(p, k)};
        const auto          col {static_cast<std::uint32_t>(k)};
        // Whether the tuples are filtered on x's current domain: not when an earlier column of the same variable (a
        // repeated variable, or one made equal to another) has just removed values from it.
        const bool          seen {store_.size(x) == store_.state(d.last_size_begin + k)};
        for (std::int64_t v {store_.min(x)}; v <= store_.max(x); v = store_.next(x, v)) {
          const std::uint32_t row       {table_row(d.cols[k], v)};
          bool                supported {false};
          if (row != no_prop) {
            const std::size_t base {static_cast<std::size_t>(row) * d.words};
            const std::size_t res  {d.residue[row]};
            if ((d.supports[base + res] & store_.state(d.live_begin + res)) != 0U) {
              supported = true;
            }
            else {
              for (std::size_t idx {0}; idx < limit; ++idx) {
                const std::size_t w {d.active[idx]};
                if ((d.supports[base + w] & store_.state(d.live_begin + w)) != 0U) {
                  d.residue[row] = w;
                  supported      = true;
                  break;
                }
              }
            }
          }
          if (!supported && !remove(x, v, col)) {
            return false;
          }
        }
        if (seen) { // the values this column removed had no live tuple: the tuples stay filtered on x's domain
          store_.set_state(d.last_size_begin + k, store_.size(x));
        }
      }
      return true;
    }

    constexpr bool extremum(const propagator& p,
                            bool              mirror)
    {
      const auto          lo = [&](std::uint32_t x) { return mirror ? -store_.max(x) : store_.min(x); };
      const auto          hi = [&](std::uint32_t x) { return mirror ? -store_.min(x) : store_.max(x); };
      const auto          raise = [&](std::uint32_t x, std::int64_t v, std::uint32_t aux) {
                                    return mirror ? restrict_max(x, -v, aux) : restrict_min(x, v, aux);
                                  };
      const auto          lower = [&](std::uint32_t x, std::int64_t v, std::uint32_t aux) {
                                    return mirror ? restrict_min(x, -v, aux) : restrict_max(x, v, aux);
                                  };
      const std::uint32_t y          {var_at(p, 0)};
      std::int64_t        least_low  {hi(var_at(p, 1))};
      std::int64_t        least_high {hi(var_at(p, 1))};
      for (std::size_t i {1}; i < arity(p); ++i) {
        least_low  = std::min(least_low, lo(var_at(p, i)));
        least_high = std::min(least_high, hi(var_at(p, i)));
      }
      if (!raise(y, least_low, 0) || !lower(y, least_high, 1)) {
        return false;
      }
      std::size_t candidates {0};
      std::size_t last       {0};
      for (std::size_t i {1}; i < arity(p); ++i) {
        const std::uint32_t x {var_at(p, i)};
        (void)raise(x, lo(y), 2);
        if (lo(x) <= hi(y)) {
          ++candidates;
          last = i;
        }
      }
      if (candidates == 1U) {
        (void)lower(var_at(p, last), hi(y), 3);
      }
      return candidates != 0U;
    }

    constexpr bool absolute(const propagator& p)
    {
      const std::uint32_t y {var_at(p, 0)};
      const std::uint32_t x {var_at(p, 1)};
      if (!restrict_min(y, 0, 0)) {
        return false;
      }
      if ((store_.wide(x) || store_.wide(y)) && !absolute_bounds(x, y)) {
        return false;
      }
      if ((store_.wide(x) || store_.wide(y)) && (store_.size(x) > wide_scan_limit || store_.size(y) > wide_scan_limit)) {
        return true; // bounds only: scanning millions of values, one removal each, is what this avoids
      }
      for (std::int64_t v {store_.min(y)}; v <= store_.max(y); v = store_.next(y, v)) {
        if (!store_.contains(x, v) && !store_.contains(x, -v) && !remove(y, v, 1)) {
          return false;
        }
      }
      for (std::int64_t u {store_.min(x)}; u <= store_.max(x); u = store_.next(x, u)) {
        if (!store_.contains(y, u < 0 ? -u : u)) {
          (void)remove(x, u, 2);
        }
      }
      return true;
    }

    static constexpr std::uint64_t wide_scan_limit {65536}; //!< Wide domains this small are still scanned value by value.

    // Bounds reasoning for y = |x| when a domain is wide. The aux codes 3 to 8 name the rule, for the explanations.
    constexpr bool absolute_bounds(std::uint32_t x,
                                   std::uint32_t y)
    {
      const std::int64_t x_lo  {store_.min(x)};
      const std::int64_t x_hi  {store_.max(x)};
      const std::int64_t reach {-x_lo > x_hi ? -x_lo : x_hi};
      if (!restrict_max(y, reach, 3)) {             // y <= max(-min x, max x)
        return false;
      }
      if (x_lo > 0 && !restrict_min(y, x_lo, 4)) {  // x >= m > 0: y >= m
        return false;
      }
      if (x_hi < 0 && !restrict_min(y, -x_hi, 5)) { // x <= -m < 0: y >= m
        return false;
      }
      // -max y <= x <= max y. The first cannot empty x: every x above max y would make min y exceed it above.
      // The second can, when the holes of x leave only values below -max y.
      const std::int64_t y_hi {store_.max(y)};
      (void)restrict_max(x, y_hi, 6);
      if (!restrict_min(x, -y_hi, 7)) {
        return false;
      }
      // |x| >= min y. When x has no value <= -min y, x >= min y, which fails if x lies in (-min y, min y).
      // Otherwise x keeps a value <= -min y, so x <= -min y cannot fail.
      const std::int64_t y_lo {store_.min(y)};
      if (y_lo > 0 && store_.min(x) > -y_lo) {
        return restrict_min(x, y_lo, 8);
      }
      if (y_lo > 0 && store_.max(x) < y_lo) {
        (void)restrict_max(x, -y_lo, 9);
      }
      return true;
    }

    [[nodiscard]] constexpr bool product_support(std::int64_t  v,
                                                 std::uint32_t y,
                                                 std::uint32_t z) const noexcept
    {
      const std::int64_t z_lo {store_.min(z)};
      const std::int64_t z_hi {store_.max(z)};
      if (v == 0) {
        return z_lo <= 0 && z_hi >= 0;
      }
      const std::int64_t lo {v > 0 ? ceil_div(z_lo, v) : ceil_div(z_hi, v)};
      const std::int64_t hi {v > 0 ? floor_div(z_hi, v) : floor_div(z_lo, v)};
      return std::max(lo, store_.min(y)) <= std::min(hi, store_.max(y));
    }

    constexpr bool product_factor(std::uint32_t x,
                                  std::uint32_t y,
                                  std::uint32_t z)
    {
      const std::int64_t y_lo {store_.min(y)};
      const std::int64_t y_hi {store_.max(y)};
      if (y_lo > 0 || y_hi < 0) {
        const std::int64_t z_lo  {store_.min(z)};
        const std::int64_t z_hi  {store_.max(z)};
        const std::int64_t x_min {std::min({ceil_div(z_lo, y_lo), ceil_div(z_lo, y_hi),
                                            ceil_div(z_hi, y_lo), ceil_div(z_hi, y_hi)})};
        const std::int64_t x_max {std::max({floor_div(z_lo, y_lo), floor_div(z_lo, y_hi),
                                            floor_div(z_hi, y_lo), floor_div(z_hi, y_hi)})};
        if (!restrict_min(x, x_min, 0) || !restrict_max(x, x_max, 0)) {
          return false;
        }
      }
      // The explanations name the bounds of x, y and z only, so a scan may skip a hole of x only if no value in it has
      // a support either: else the nogood would forbid that value too. A hole whose product with y's bounds may meet
      // z's stops the scan at its first value; the bound then lands past the hole, which the store's trail explains.
      const std::int64_t x_lo {store_.min(x)};
      const std::int64_t x_hi {store_.max(x)};
      std::int64_t       lo   {x_lo};
      while (!product_support(lo, y, z)) {
        if (lo == x_hi) {
          return false;
        }
        const std::int64_t next {store_.next(x, lo)};
        if (next > lo + 1 && product_gap_support(lo + 1, next - 1, y, z)) {
          ++lo;
          break;
        }
        lo = next;
      }
      std::int64_t hi {x_hi};
      while (hi > lo && !product_support(hi, y, z)) {
        const std::int64_t prev {store_.prev(x, hi)};
        if (prev < hi - 1 && product_gap_support(prev + 1, hi - 1, y, z)) {
          --hi;
          break;
        }
        hi = prev;
      }
      (void)restrict_min(x, lo, 0); // x keeps a value from lo: at worst the one past the hole
      return restrict_max(x, hi, 0);
    }

    // Whether some value in [lo, hi] may have a support: the bounds of the products of [lo, hi] and y's bounds meet z's.
    [[nodiscard]] constexpr bool product_gap_support(std::int64_t  lo,
                                                     std::int64_t  hi,
                                                     std::uint32_t y,
                                                     std::uint32_t z) const noexcept
    {
      const std::int64_t a {sat_mul(lo, store_.min(y))};
      const std::int64_t b {sat_mul(lo, store_.max(y))};
      const std::int64_t c {sat_mul(hi, store_.min(y))};
      const std::int64_t d {sat_mul(hi, store_.max(y))};
      return std::min({a, b, c, d}) <= store_.max(z) && std::max({a, b, c, d}) >= store_.min(z);
    }

    constexpr bool times_bool(std::uint32_t z,
                              std::uint32_t x,
                              std::uint32_t b,
                              std::uint32_t which_b)
    {
      if (store_.max(b) == 0) {
        return assign(z, 0, which_b);
      }
      if (store_.min(b) == 1) {
        return sync_equal(z, x, which_b | (1U << 2U));
      }
      if (!store_.contains(z, 0)) {
        (void)assign(b, 1, which_b | (2U << 2U));
        return sync_equal(z, x, which_b | (1U << 2U));
      }
      if (store_.disjoint(z, x)) {
        (void)assign(b, 0, which_b | (3U << 2U));
        (void)assign(z, 0, which_b);
        return true;
      }
      (void)restrict_min(z, std::min<std::int64_t>(0, store_.min(x)), which_b | (4U << 2U));
      (void)restrict_max(z, std::max<std::int64_t>(0, store_.max(x)), which_b | (5U << 2U));
      return true;
    }

    constexpr bool times(const propagator& p)
    {
      const std::uint32_t z {var_at(p, 0)};
      const std::uint32_t x {var_at(p, 1)};
      const std::uint32_t y {var_at(p, 2)};
      if (is_bool_[x] != 0U) {
        return times_bool(z, y, x, 1U);
      }
      if (is_bool_[y] != 0U) {
        return times_bool(z, x, y, 2U);
      }
      const std::int64_t a {sat_mul(store_.min(x), store_.min(y))};
      const std::int64_t b {sat_mul(store_.min(x), store_.max(y))};
      const std::int64_t c {sat_mul(store_.max(x), store_.min(y))};
      const std::int64_t d {sat_mul(store_.max(x), store_.max(y))};
      return restrict_min(z, std::min({a, b, c, d}), 0) && restrict_max(z, std::max({a, b, c, d}), 0)
             && product_factor(x, y, z) && product_factor(y, x, z);
    }

    [[nodiscard]] static constexpr std::int64_t sat_mul(std::int64_t a,
                                                        std::int64_t b) noexcept
    {
      if (a == 0 || b == 0) {
        return 0;
      }
      if (a > 0) {
        if (b > 0) {
          if (a > std::numeric_limits<std::int64_t>::max() / b) {
            return std::numeric_limits<std::int64_t>::max();
          }
        }
        else {
          if (b < std::numeric_limits<std::int64_t>::min() / a) {
            return std::numeric_limits<std::int64_t>::min();
          }
        }
      }
      else {
        if (b > 0) {
          if (a < std::numeric_limits<std::int64_t>::min() / b) {
            return std::numeric_limits<std::int64_t>::min();
          }
        }
        else {
          if (b < std::numeric_limits<std::int64_t>::max() / a) {
            return std::numeric_limits<std::int64_t>::max();
          }
        }
      }
      return a * b;
    }

    domain_store                                        store_;
    std::vector<std::vector<watch>>                     watches_;
    std::vector<std::vector<lit_watch>>                 lit_watches_;
    std::vector<std::vector<atom_watch>>                learnt_bool_watches_;
    std::array<std::vector<std::vector<atom_watch>>, 4> learnt_int_watches_;
    std::vector<std::uint8_t>                           learnt_int_queued_;
    std::vector<std::uint8_t>                           int_watch_mask_;
    std::vector<std::uint32_t>                          rep_;
    std::vector<std::uint8_t>                           is_bool_;
    std::vector<propagator>                             props_;
    std::vector<std::uint32_t>                          vars_;
    std::vector<std::int64_t>                           data_;
    std::vector<table_data>                             tables_;
    std::vector<element_data>                           elements_;
    std::vector<std::uint32_t>                          clause_queue_;
    std::size_t                                         clause_head_       {0};
    std::vector<std::uint32_t>                          learnt_bool_queue_;
    std::size_t                                         learnt_bool_head_  {0};
    std::vector<std::uint32_t>                          learnt_int_queue_;
    std::size_t                                         learnt_int_head_   {0};
    std::array<std::vector<std::uint32_t>, 4>           queue_             {};
    std::array<std::size_t, 4>                          head_              {};
    std::uint8_t                                        active_bands_      {0};
    std::vector<std::uint8_t>                           queued_;
    std::uint32_t                                       current_           {no_prop};
    std::uint32_t                                       failed_            {no_prop};
    std::uint32_t                                       objective_         {no_prop};
    std::uint64_t                                       propagations_      {0};
    bool                                                root_unsat_        {false};
    // Lazy clause generation state.
    bool                                      recording_                   {false};
    std::uint32_t                             decision_level_              {0};
    reason_kind                               cur_rkind_                   {reason_kind::decision};
    std::uint32_t                             cur_rid_                     {no_prop};
    bool                                      fail_has_atom_               {false};
    atom                                      fail_atom_                   {};
    reason_kind                               fail_rkind_                  {reason_kind::propagator};
    std::uint32_t                             fail_rid_                    {no_prop};
    std::uint32_t                             fail_aux_                    {0};
    std::vector<trail_event>                  prop_trail_;
    std::vector<std::uint32_t>                var_event_head_;
    std::vector<std::int64_t>                 root_min_;
    std::vector<std::int64_t>                 root_max_;
    std::vector<learnt_header>                learnts_;
    std::vector<atom>                         learnt_pool_;
    std::size_t                               active_learnts_    {0};
    std::size_t                               dead_lits_         {0};
    std::size_t                               reduce_limit_      {2000};
    double                                    clause_inc_        {1.0};
    std::vector<std::uint64_t>                conflict_var_mark_;
    std::vector<std::uint64_t>                in_conflict_mark_;
    std::vector<std::uint64_t>                min_mark_;
    std::vector<std::uint64_t>                level_mark_;
    std::vector<std::uint32_t>                min_stack_;
    std::vector<std::uint32_t>                min_seen_;
    std::uint64_t                             min_stamp_         {1};
    std::uint64_t                             conflict_stamp_    {0};
    std::uint64_t                             lbd_stamp_         {0};
    std::vector<std::uint32_t>                conflict_vars_;
    std::vector<atom>                         cur_atoms_;
    std::vector<prev_atom>                    prev_atoms_;
    std::vector<atom>                         raw_lits_;
    std::vector<atom>                         triggered_;
    std::vector<std::uint8_t>                 locked_learnts_;
    std::vector<std::uint32_t>                reduce_candidates_;
    std::vector<std::uint64_t>                explain_rem_;
    std::vector<std::uint64_t>                explain_alive_;
    // Scratch buffers for propagators.
    std::vector<std::int64_t>                          values_;
    std::vector<std::size_t>                           clause_watch_;
    std::vector<std::int64_t>                          regin_mates_;
    std::vector<std::uint8_t>                          peeled_;
    std::vector<std::uint32_t>                         unfixed_;
    std::vector<std::uint32_t>                         large_;
    std::array<std::vector<std::int64_t>, 3>           lin_dom_vals_;
    std::array<std::vector<std::uint8_t>, 3>           lin_dom_sup_;
    std::vector<std::uint32_t>                         order_;
    std::vector<std::int64_t>                          low_bounds_;
    std::vector<std::int64_t>                          high_bounds_;
    std::vector<std::pair<std::int64_t, std::int64_t>> halls_;
    std::vector<std::int64_t>                          cells_;
    std::vector<std::uint32_t>                         slot_;
    std::vector<std::size_t>                           adjacency_begin_;
    std::vector<std::uint32_t>                         adjacency_;
    std::vector<std::vector<std::uint32_t>>            rows_;
    std::vector<std::uint32_t>                         left_mate_;
    std::vector<std::uint32_t>                         right_mate_;
    std::vector<std::size_t>                           to_begin_;
    std::vector<std::size_t>                           cursor_;
    std::vector<std::uint32_t>                         to_positions_;
    std::vector<std::uint8_t>                          reached_;
    std::vector<std::uint32_t>                         stack_;
    std::vector<std::uint32_t>                         index_;
    std::vector<std::uint32_t>                         low_;
    std::vector<std::uint32_t>                         label_;
    std::vector<std::uint8_t>                          on_stack_;
    std::vector<std::pair<std::uint32_t, std::size_t>> frames_;
    std::vector<std::uint64_t>                         mask_;
  };
} // namespace logical::csp::detail

#endif // LOGICAL_CSP_ENGINE_HPP

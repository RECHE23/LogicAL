/*!
 * \file engine.hpp
 * \brief The propagation engine of the constraint solver: the model's constraints compiled into propagators, woken by
 *        domain events and run to a fixed point.
 *
 *        Its one key idea: a propagator is a plain record (a kind, its variables and integers in shared pools)
 *        dispatched by a `switch`, with no virtual call or function object, so that the whole engine is a literal
 *        type the compiler can run. Equivalent variables (`x == y`) are unified at compile time, Boolean clauses run on
 *        dedicated watched-literal lists with blocking literals, each remaining variable lists the propagators to wake
 *        and the event each waits for, and the queue has four priority bands, cheap propagators first.
 *
 *        Filtering strength, per constraint kind: linear `<=`, `==` bounds consistency, `!=` forward checking;
 *        reified linear: the constraint or its negation once `b` is fixed, `b` fixed once the constraint is entailed or
 *        disentailed by the bounds (or domain for unary/binary equalities); `all_different`: domain consistency
 *        (Régin: value elimination, `|D| > k` skip, Hopcroft-Karp matching, free-value reachability and Tarjan SCC),
 *        bounds consistency (Hall intervals) or value elimination; `element`, `table` (compact-table with sparse active
 *        words and residues), `abs`: domain consistency; `var_element`: bounds and small-domain consistency; `clause`:
 *        unit propagation on two watched literals; `minimum`, `maximum`, `times`: bounds consistency.
 *        The domain-consistency claims hold for a constraint over distinct variables. A variable in several
 *        positions is filtered soundly but through a relaxation (each position taken as its own variable), and its
 *        propagator is then rerun until nothing changes rather than trusted to be its own fixed point.
 */
#ifndef LOGICAL_CSP_ENGINE_HPP
#define LOGICAL_CSP_ENGINE_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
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
    linear_eq,            //!< `Σ a·x == rhs`.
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
    bool                       dense {true}; //!< Direct table lookup when true, sorted binary search otherwise.
    std::int64_t               low   {0};    //!< Lowest indexed value (dense mode).
    std::int64_t               high  {0};    //!< Highest indexed value (dense mode).
    std::vector<std::uint32_t> dense_rows;   //!< `value - low -> row` (`no_prop` when unsupported).
    std::vector<std::int64_t>  sparse_vals;  //!< Sorted supported values (sparse mode).
    std::vector<std::uint32_t> sparse_rows;  //!< Parallel row indices (sparse mode).
  };

  //! \brief The data of a compact-table propagator: compressed value-to-row maps, support bitsets, sparse active
  //!        words and per-row support residues.
  struct table_data
  {
    std::size_t                words           {0}; //!< Words per bitset of tuples.
    std::size_t                live_begin      {0}; //!< The live tuples' first word in the backtrackable state.
    std::size_t                limit_state     {0}; //!< State word holding the active non-zero word count.
    std::size_t                last_size_begin {0}; //!< First state word holding each column's last domain size.
    std::vector<table_column>  cols;                //!< Per-column value-to-row lookup.
    std::vector<std::uint64_t> supports;            //!< The support bitsets, `words` per row.
    std::vector<std::size_t>   active;              //!< Permutation of word indices; `[0, limit)` are non-zero.
    std::vector<std::size_t>   residue;             //!< Per-row last supporting word hint (not trailed).
  };

  //! \brief Pre-sorted `(value, 0-based index)` pairs for an `element` propagator, avoiding per-run sorting.
  struct element_data
  {
    std::vector<std::pair<std::int64_t, std::int64_t>> pairs; //!< `(values[i], i)` sorted by value then index.
  };

  //! \brief Whether a constraint holds, fails or is open under the current domains.
  enum class truth : std::uint8_t
  {
    open,  //!< Either way, depending on the free variables.
    holds, //!< Entailed.
    fails, //!< Disentailed.
  };

  /*!
   * \brief The domains of a model's variables and its constraints as propagators, with the queue that runs them.
   */
  class engine
  {
  public:

    //! \brief Compiles \p m: unifies equivalent variables, compiles each constraint into a propagator, and queues all.
    constexpr explicit engine(const model& m)
      : store_ {m.domains()}, watches_(m.var_count()), lit_watches_(m.var_count() * 2U), rep_(m.var_count())
    {
      for (std::uint32_t x {0}; x < m.var_count(); ++x) {
        rep_[x] = x;
      }
      unify_equivalences(m);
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
      queued_ = dynamic_bitset(props_.size(), true);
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
                                     Fn&&          fn) const
    {
      const propagator& prop {props_[p]};
      for (std::size_t i {prop.vars_begin}; i < prop.vars_end; ++i) {
        fn(vars_[i]);
      }
      if (prop.kind == prop_kind::reified_linear) {
        fn(prop.b);
      }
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

    //! \brief Queues propagator `p` unless it is queued already.
    constexpr void enqueue(std::uint32_t p)
    {
      if (!queued_.test(p)) {
        queued_.set(p);
        queue_[props_[p].band].push_back(p);
      }
    }

    //! \brief Runs the queued propagators to a fixed point; false on a failure (the queue is then emptied).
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
        std::size_t band {0};
        while (band < queue_.size() && head_[band] == queue_[band].size()) {
          ++band;
        }
        if (band == queue_.size()) {
          return true;
        }
        const std::uint32_t p {queue_[band][head_[band]++]};
        if (head_[band] == queue_[band].size()) {
          queue_[band].clear();
          head_[band] = 0;
        }
        queued_.reset(p);
        current_ = p;
        ++propagations_;
        const bool ok {run(props_[p])};
        current_ = no_prop;
        if (!ok) {
          failed_ = p;
          clear_queues();
          return false;
        }
      }
    }

    //! \brief Removes `v` from `x`'s domain, waking its watchers; false if the domain would empty.
    constexpr bool remove(std::uint32_t x,
                          std::int64_t  v)
    {
      return note(x, store_.remove(x, v));
    }

    //! \brief Removes from `x`'s domain every value below `lo`; false if the domain would empty.
    constexpr bool restrict_min(std::uint32_t x,
                                std::int64_t  lo)
    {
      return note(x, store_.restrict_min(x, lo));
    }

    //! \brief Removes from `x`'s domain every value above `hi`; false if the domain would empty.
    constexpr bool restrict_max(std::uint32_t x,
                                std::int64_t  hi)
    {
      return note(x, store_.restrict_max(x, hi));
    }

    //! \brief Reduces `x`'s domain to `{v}`; false if `v` is not in it.
    constexpr bool assign(std::uint32_t x,
                          std::int64_t  v)
    {
      return note(x, store_.assign(x, v));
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

    // Merges variables tied by `x == y` (`linear` equality with two unit opposing terms and zero rhs), intersecting
    // their initial domains into the canonical representative.
    constexpr void unify_equivalences(const model& m)
    {
      for (const constraint& c : m.constraints()) {
        if (c.kind == constraint_kind::linear && c.rel == relation::equal && c.rhs == 0 && c.vars.size() == 2U
            && ((c.data[0] == 1 && c.data[1] == -1) || (c.data[0] == -1 && c.data[1] == 1))) {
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

    // Rewrites a linear or reified-linear constraint through `rep_`, re-merging like terms.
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
      return id;
    }

    // Whether a variable appears twice: filtering one position can then remove support from another, so one run of
    // a domain-consistent propagator is no longer its own fixed point.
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
            return; // unified equivalence `x == y` already merged
          }
          if (c.rel == relation::less_equal) {
            watch_all(add_prop(c, prop_kind::linear_le, 1, true), on_bounds);
          }
          else if (c.rel == relation::equal) {
            watch_all(add_prop(c, prop_kind::linear_eq, 1, false), on_bounds);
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
          if (c.level == consistency::domain) {
            const std::uint32_t p {add_prop(c, prop_kind::all_different_domain, 3, true)};
            props_[p].state = regin_mates_.size();
            regin_mates_.resize(regin_mates_.size() + c.vars.size(), 0);
            watch_all(p, on_domain);
          }
          else if (c.level == consistency::bounds) {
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
          const constraint    c {remap_vars(raw)};
          const bool          has_bool {(store_.min(c.vars[1]) >= 0 && store_.max(c.vars[1]) <= 1)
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
      const std::uint32_t p {add_prop(c, prop_kind::element, 2, true)};
      props_[p].aux = static_cast<std::uint32_t>(elements_.size());
      elements_.push_back(std::move(ed));
      watch_all(p, on_domain);
    }

    // Two watched literals in dedicated literal watch lists with blocking literals. Drops root-false and duplicate
    // literals at compile time so both initial watches always sit on distinct open literals (when >= 2 remain).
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

    // Compact-table compilation: only tuples within initial domains become bits, and only values present in at least
    // one valid tuple receive a support bitset row (dense lookup when compact, sorted lookup when sparse).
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
          const auto dup {std::ranges::unique(col_vals)};
          col_vals.erase(dup.begin(), dup.end());
          table_column& col {d.cols[k]};
          const std::int64_t lo   {col_vals.front()};
          const std::int64_t hi   {col_vals.back()};
          const auto         span {static_cast<std::size_t>(hi - lo) + 1U};
          if (span <= (4U * col_vals.size()) + 64U) {
            col.dense = true;
            col.low   = lo;
            col.high  = hi;
            col.dense_rows.assign(span, no_prop);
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
      const std::uint32_t p {add_prop(without_tuples, prop_kind::table, 3, true)};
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
      clause_queue_.clear();
      clause_head_ = 0;
      for (std::size_t k {0}; k < queue_.size(); ++k) {
        for (std::size_t i {head_[k]}; i < queue_[k].size(); ++i) {
          queued_.reset(queue_[k][i]);
        }
        queue_[k].clear();
        head_[k] = 0;
      }
    }

    constexpr bool note(std::uint32_t x,
                        change        c)
    {
      if (c == change::failed) {
        return false;
      }
      if (c != change::none) {
        std::uint8_t mask {on_domain};
        if (c != change::domain) {
          mask = c == change::fixed ? fix_events : bound_events;
        }
        if (c == change::fixed) {
          const std::int64_t val {store_.min(x)};
          if (val == 0 || val == 1) {
            const std::uint32_t false_lit {encode_lit(x, val == 0 ? 1 : 0)};
            if (!lit_watches_[false_lit].empty()) {
              clause_queue_.push_back(false_lit);
            }
          }
        }
        for (const watch& w : watches_[x]) {
          if ((w.events & mask) != 0 && (w.prop != current_ || !props_[w.prop].idempotent)) {
            enqueue(w.prop);
          }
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

    // Drains falsified Boolean literals through dedicated two-watched-literal lists with blocking literals.
    constexpr bool propagate_clauses()
    {
      while (clause_head_ < clause_queue_.size()) {
        const std::uint32_t false_lit {clause_queue_[clause_head_++]};
        std::vector<lit_watch>& list {lit_watches_[false_lit]};
        std::size_t write {0};
        std::size_t read  {0};
        while (read < list.size()) {
          lit_watch w {list[read++]};
          if (lit_truth(w.blocker) == truth::holds) {
            list[write++] = w;
            continue;
          }
          const propagator& p {props_[w.prop]};
          ++propagations_;
          std::size_t s0 {clause_watch_[p.state]};
          std::size_t s1 {clause_watch_[p.state + 1U]};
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
          const std::size_t n {arity(p)};
          bool              moved {false};
          for (std::size_t k {0}; k < n; ++k) {
            if (k != s0 && k != s1) {
              const std::uint32_t cand {encode_lit(var_at(p, k), data_at(p, k))};
              if (lit_truth(cand) != truth::fails) {
                clause_watch_[p.state] = k;
                lit_watches_[cand].push_back(lit_watch {.prop = w.prop, .blocker = other_lit});
                moved = true;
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
            failed_ = w.prop;
            return false;
          }
          (void)assign(other_lit >> 1U, static_cast<std::int64_t>(other_lit & 1U));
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
          return linear_le(p, 1, p.rhs);
        case prop_kind::linear_eq:
          return linear_eq(p, p.rhs);
        case prop_kind::linear_ne:
          return linear_ne(p);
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

    // Initial check of a clause at root (handles empty, unit, and already-falsified literals before watches fire).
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
        (void)assign(var_at(p, open_pos), data_at(p, open_pos));
      }
      return true;
    }

    // sign · Σ a·x <= c, bounds consistency with slack early-exit. One pass is a fixed point.
    constexpr bool linear_le(const propagator& p,
                             std::int64_t      sign,
                             std::int64_t      c)
    {
      const std::size_t n {arity(p)};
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
          (void)restrict_max(x, lo_x + delta);
        }
        else {
          (void)restrict_min(x, hi_x - delta);
        }
      }
      return true;
    }

    // Σ a·x == c, bounds consistency in a single range pass with slack early-exit for both directions.
    constexpr bool linear_eq(const propagator& p,
                             std::int64_t      c)
    {
      const std::size_t n {arity(p)};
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
      if (low > c || high < c) {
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
            if (!restrict_max(x, lo_x + delta)) {
              return false;
            }
          }
          else if (!restrict_min(x, hi_x - delta)) {
            return false;
          }
        }
        if (slack_lo < span) {
          const std::int64_t delta {aa == 1 ? slack_lo : slack_lo / aa};
          if (a > 0) {
            if (!restrict_min(x, hi_x - delta)) {
              return false;
            }
          }
          else if (!restrict_max(x, lo_x + delta)) {
            return false;
          }
        }
      }
      return true;
    }

    // Σ a·x != c: forward checking with early exit once two variables are free.
    constexpr bool linear_ne(const propagator& p)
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
        return fixed_sum != p.rhs;
      }
      const std::int64_t rest {p.rhs - fixed_sum};
      if (rest % data_at(p, last) == 0) {
        (void)remove(var_at(p, last), rest / data_at(p, last));
      }
      return true;
    }

    // The constraint `Σ a·x rel rhs`, or its negation.
    constexpr bool enforce(const propagator& p,
                           relation          rel,
                           bool              negated)
    {
      if (negated) {
        if (rel == relation::less_equal) {
          return linear_le(p, -1, -p.rhs - 1);
        }
        rel = rel == relation::equal ? relation::not_equal : relation::equal;
      }
      if (rel == relation::less_equal) {
        return linear_le(p, 1, p.rhs);
      }
      if (rel == relation::equal) {
        if (arity(p) == 2U && p.rhs == 0
            && ((data_at(p, 0) == 1 && data_at(p, 1) == -1) || (data_at(p, 0) == -1 && data_at(p, 1) == 1))) {
          return sync_equal(var_at(p, 0), var_at(p, 1));
        }
        return linear_eq(p, p.rhs);
      }
      return linear_ne(p);
    }

    // Whether `Σ a·x rel rhs` holds or fails whatever the free variables take, from the bounds (and domain for
    // unary/binary equalities).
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
        const bool  possible {p.rhs % a == 0 && store_.contains(x, p.rhs / a)};
        const truth eq_t     {!possible ? truth::fails : store_.fixed(x) ? truth::holds : truth::open};
        if (p.rel == relation::equal || eq_t == truth::open) {
          return eq_t;
        }
        return eq_t == truth::holds ? truth::fails : truth::holds;
      }
      if (n == 2U && p.rel != relation::less_equal && p.rhs == 0
          && ((data_at(p, 0) == 1 && data_at(p, 1) == -1) || (data_at(p, 0) == -1 && data_at(p, 1) == 1))) {
        const std::uint32_t x {var_at(p, 0)};
        const std::uint32_t y {var_at(p, 1)};
        truth eq_t {truth::open};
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
        (void)assign(p.b, 0);
      }
      else if (t == truth::holds && p.mode == reification::equivalence) {
        (void)assign(p.b, 1);
      }
      return true;
    }

    // Bounds (and small-domain) equality synchronization for `a == b`.
    constexpr bool sync_equal(std::uint32_t a,
                              std::uint32_t b)
    {
      if (!restrict_min(a, store_.min(b)) || !restrict_max(a, store_.max(b)) || !restrict_min(b, store_.min(a))
          || !restrict_max(b, store_.max(a))) {
        return false;
      }
      if (store_.size(a) <= 64U) {
        for (std::int64_t v {store_.min(a)}; v <= store_.max(a); v = store_.next(a, v)) {
          if (!store_.contains(b, v) && !remove(a, v)) {
            return false;
          }
        }
      }
      if (store_.size(b) <= 64U) {
        for (std::int64_t v {store_.min(b)}; v <= store_.max(b); v = store_.next(b, v)) {
          if (!store_.contains(a, v) && !remove(b, v)) {
            return false;
          }
        }
      }
      return true;
    }

    // Each fixed variable's value is removed from the others once per branch: the state's bit i records that
    // variable i was handled, and the trail clears it on backtracking.
    constexpr bool all_different_value(const propagator& p)
    {
      for (std::size_t i {0}; i < arity(p); ++i) {
        const std::uint32_t x    {var_at(p, i)};
        const std::size_t   word {p.state + (i / 64U)};
        const std::uint64_t bit  {std::uint64_t {1} << (i % 64U)};
        if (!store_.fixed(x) || (store_.state(word) & bit) != 0U) {
          continue;
        }
        store_.set_state(word, store_.state(word) | bit);
        const std::int64_t v {store_.min(x) + data_at(p, i)};
        for (std::size_t j {0}; j < arity(p); ++j) {
          if (j != i && !remove(var_at(p, j), v - data_at(p, j))) {
            return false;
          }
        }
      }
      return true;
    }

    // Régin's filtering: peels fixed positions first, skips matching/SCC when every remaining position has domain
    // size > k (every position then touches a free value), runs free-value reachability before SCC and skips Tarjan
    // when all matched values are reached.
    constexpr bool all_different_domain(const propagator& p)
    {
      const std::size_t n {arity(p)};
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
        const std::int64_t v {store_.min(var_at(p, i)) + data_at(p, i)};
        for (std::size_t j {0}; j < n; ++j) {
          if (j == i) {
            continue;
          }
          const std::uint32_t y {var_at(p, j)};
          if (!remove(y, v - data_at(p, j))) {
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
      const std::size_t k {unfixed_.size()};
      if (k <= 1U) {
        return true;
      }
      bool all_large {true};
      for (const std::uint32_t pos : unfixed_) {
        if (store_.size(var_at(p, pos)) <= k) {
          all_large = false;
          break;
        }
      }
      if (all_large) {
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
      // Free-value reachability first: skip Tarjan SCC entirely if every matched value is reached.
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
              && !remove(var_at(p, pos), values_[j] - data_at(p, pos))) {
            return false;
          }
        }
      }
      return true;
    }

    // Tarjan's strongly connected components on the unreached portion of the residual graph (k positions, m values).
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

    // Bounds consistency by Hall intervals.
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
          const std::uint32_t x {var_at(p, k)};
          if ((lo >= a && lo <= b && !restrict_min(x, b + 1 - data_at(p, k)))
              || (hi >= a && hi <= b && !restrict_max(x, a - 1 - data_at(p, k)))) {
            return false;
          }
        }
      }
      return true;
    }

    // Numbers the distinct values of `cells_` in increasing order into `values_`, and sets `adjacency_` to each
    // cell's number: through a table indexed by value when the values are dense, by sorting otherwise.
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
      const auto range {static_cast<std::size_t>(high - low) + 1U};
      if (range <= (4U * cells_.size()) + 64U) {
        slot_.assign(range, graph::no_vertex);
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

    // y = values[x - rhs]: domain consistency via pre-sorted `(value, index)` pairs (no sorting per run).
    constexpr bool element(const propagator& p)
    {
      const std::uint32_t x     {var_at(p, 0)};
      const std::uint32_t y     {var_at(p, 1)};
      const auto          count {static_cast<std::int64_t>(p.data_end - p.data_begin)};
      if (!restrict_min(x, p.rhs) || !restrict_max(x, p.rhs + count - 1)) {
        return false;
      }
      if (store_.fixed(x)) {
        return assign(y, data_at(p, static_cast<std::size_t>(store_.min(x) - p.rhs)));
      }
      for (std::int64_t i {store_.min(x)}; i <= store_.max(x); i = store_.next(x, i)) {
        if (!store_.contains(y, data_at(p, static_cast<std::size_t>(i - p.rhs))) && !remove(x, i)) {
          return false;
        }
      }
      if (store_.fixed(x)) {
        return assign(y, data_at(p, static_cast<std::size_t>(store_.min(x) - p.rhs)));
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
        if (!supported && !remove(y, v)) {
          return false;
        }
      }
      return true;
    }

    // y = xs[idx - rhs]: prunes incompatible indices, propagates bounds and small-domain supports to y, and
    // synchronizes `y == xs[idx - rhs]` once `idx` is fixed.
    constexpr bool var_element(const propagator& p)
    {
      const std::uint32_t idx   {var_at(p, 0)};
      const std::uint32_t y     {var_at(p, 1)};
      const auto          count {static_cast<std::int64_t>(arity(p) - 2U)};
      if (!restrict_min(idx, p.rhs) || !restrict_max(idx, p.rhs + count - 1)) {
        return false;
      }
      if (store_.fixed(idx)) {
        return sync_equal(y, var_at(p, 2U + static_cast<std::size_t>(store_.min(idx) - p.rhs)));
      }
      for (std::int64_t i {store_.min(idx)}; i <= store_.max(idx); i = store_.next(idx, i)) {
        const std::uint32_t elem {var_at(p, 2U + static_cast<std::size_t>(i - p.rhs))};
        if (store_.disjoint(y, elem) && !remove(idx, i)) {
          return false;
        }
      }
      if (store_.fixed(idx)) {
        return sync_equal(y, var_at(p, 2U + static_cast<std::size_t>(store_.min(idx) - p.rhs)));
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
      if (!restrict_min(y, lo) || !restrict_max(y, hi)) {
        return false;
      }
      if (store_.size(y) <= 64U) {
        for (std::int64_t v {store_.min(y)}; v <= store_.max(y); v = store_.next(y, v)) {
          bool supported {false};
          for (std::int64_t i {store_.min(idx)}; i <= store_.max(idx); i = store_.next(idx, i)) {
            if (store_.contains(var_at(p, 2U + static_cast<std::size_t>(i - p.rhs)), v)) {
              supported = true;
              break;
            }
          }
          if (!supported && !remove(y, v)) {
            return false;
          }
        }
      }
      return true;
    }

    // Compact-table with sparse active words, per-column delta skip, and per-row support residues.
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
        const std::uint32_t cur_size {store_.size(x)};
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
        const std::uint32_t x {var_at(p, k)};
        for (std::int64_t v {store_.min(x)}; v <= store_.max(x); v = store_.next(x, v)) {
          const std::uint32_t row {table_row(d.cols[k], v)};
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
          if (!supported && !remove(x, v)) {
            return false;
          }
        }
        store_.set_state(d.last_size_begin + k, store_.size(x));
      }
      return true;
    }

    // y = min(xs), or y = max(xs) read through the negated values (`mirror`): bounds consistency.
    constexpr bool extremum(const propagator& p,
                            bool              mirror)
    {
      const auto          lo = [&](std::uint32_t x) { return mirror ? -store_.max(x) : store_.min(x); };
      const auto          hi = [&](std::uint32_t x) { return mirror ? -store_.min(x) : store_.max(x); };
      const auto          raise = [&](std::uint32_t x, std::int64_t v) { return mirror ? restrict_max(x, -v) : restrict_min(x, v); };
      const auto          lower = [&](std::uint32_t x, std::int64_t v) { return mirror ? restrict_min(x, -v) : restrict_max(x, v); };
      const std::uint32_t y          {var_at(p, 0)};
      std::int64_t        least_low  {hi(var_at(p, 1))};
      std::int64_t        least_high {hi(var_at(p, 1))};
      for (std::size_t i {1}; i < arity(p); ++i) {
        least_low  = std::min(least_low, lo(var_at(p, i)));
        least_high = std::min(least_high, hi(var_at(p, i)));
      }
      if (!raise(y, least_low) || !lower(y, least_high)) {
        return false;
      }
      std::size_t candidates {0};
      std::size_t last       {0};
      for (std::size_t i {1}; i < arity(p); ++i) {
        const std::uint32_t x {var_at(p, i)};
        (void)raise(x, lo(y));
        if (lo(x) <= hi(y)) {
          ++candidates;
          last = i;
        }
      }
      if (candidates == 1U) {
        (void)lower(var_at(p, last), hi(y));
      }
      return candidates != 0U;
    }

    // y = |x|: domain consistency.
    constexpr bool absolute(const propagator& p)
    {
      const std::uint32_t y {var_at(p, 0)};
      const std::uint32_t x {var_at(p, 1)};
      if (!restrict_min(y, 0)) {
        return false;
      }
      for (std::int64_t v {store_.min(y)}; v <= store_.max(y); v = store_.next(y, v)) {
        if (!store_.contains(x, v) && !store_.contains(x, -v) && !remove(y, v)) {
          return false;
        }
      }
      for (std::int64_t u {store_.min(x)}; u <= store_.max(x); u = store_.next(x, u)) {
        if (!store_.contains(y, u < 0 ? -u : u)) {
          (void)remove(x, u);
        }
      }
      return true;
    }

    // Whether x = v has a support in z = x·y with y and z within their bounds.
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

    // Moves x's bounds inward to the nearest values with a support in z = x·y, jumping in O(1) when y has fixed sign.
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
        if (!restrict_min(x, x_min) || !restrict_max(x, x_max)) {
          return false;
        }
      }
      std::int64_t lo {store_.min(x)};
      while (lo <= store_.max(x) && !product_support(lo, y, z)) {
        lo = store_.next(x, lo);
      }
      if (lo > store_.max(x)) {
        return false;
      }
      std::int64_t hi {store_.max(x)};
      while (!product_support(hi, y, z)) {
        hi = store_.prev(x, hi);
      }
      (void)restrict_min(x, lo);
      (void)restrict_max(x, hi);
      return true;
    }

    // Specialization for z = x·b with b in {0, 1}.
    constexpr bool times_bool(std::uint32_t z,
                              std::uint32_t x,
                              std::uint32_t b)
    {
      if (store_.max(b) == 0) {
        return assign(z, 0);
      }
      if (store_.min(b) == 1) {
        return sync_equal(z, x);
      }
      if (!store_.contains(z, 0)) {
        return assign(b, 1) && sync_equal(z, x);
      }
      if (store_.disjoint(z, x)) {
        return assign(b, 0) && assign(z, 0);
      }
      return restrict_min(z, std::min<std::int64_t>(0, store_.min(x)))
             && restrict_max(z, std::max<std::int64_t>(0, store_.max(x)));
    }

    // z = x·y: bounds consistency (with a fast path when one factor is Boolean).
    constexpr bool times(const propagator& p)
    {
      const std::uint32_t z {var_at(p, 0)};
      const std::uint32_t x {var_at(p, 1)};
      const std::uint32_t y {var_at(p, 2)};
      if (store_.min(x) >= 0 && store_.max(x) <= 1) {
        return times_bool(z, y, x);
      }
      if (store_.min(y) >= 0 && store_.max(y) <= 1) {
        return times_bool(z, x, y);
      }
      const std::int64_t a {store_.min(x) * store_.min(y)};
      const std::int64_t b {store_.min(x) * store_.max(y)};
      const std::int64_t c {store_.max(x) * store_.min(y)};
      const std::int64_t d {store_.max(x) * store_.max(y)};
      return restrict_min(z, std::min({a, b, c, d})) && restrict_max(z, std::max({a, b, c, d}))
             && product_factor(x, y, z) && product_factor(y, x, z);
    }

    domain_store                              store_;
    std::vector<std::vector<watch>>           watches_;
    std::vector<std::vector<lit_watch>>       lit_watches_;
    std::vector<std::uint32_t>                rep_;
    std::vector<propagator>                   props_;
    std::vector<std::uint32_t>                vars_;
    std::vector<std::int64_t>                 data_;
    std::vector<table_data>                   tables_;
    std::vector<element_data>                 elements_;
    std::vector<std::uint32_t>                clause_queue_;
    std::size_t                               clause_head_  {0};
    std::array<std::vector<std::uint32_t>, 4> queue_        {};
    std::array<std::size_t, 4>                head_         {};
    dynamic_bitset                            queued_;
    std::uint32_t                             current_      {no_prop};
    std::uint32_t                             failed_       {no_prop};
    std::uint32_t                             objective_    {no_prop};
    std::uint64_t                             propagations_ {0};
    bool                                      root_unsat_   {false};
    std::vector<std::int64_t>                 values_;
    std::vector<std::size_t>                  clause_watch_;
    std::vector<std::int64_t>                 regin_mates_;
    std::vector<std::uint8_t>                 peeled_;
    std::vector<std::uint32_t>                unfixed_;
    std::vector<std::uint32_t>                order_;
    std::vector<std::int64_t>                 low_bounds_;
    std::vector<std::int64_t>                 high_bounds_;
    std::vector<std::pair<std::int64_t, std::int64_t>> halls_;
    std::vector<std::int64_t>                 cells_;
    std::vector<std::uint32_t>                slot_;
    std::vector<std::size_t>                  adjacency_begin_;
    std::vector<std::uint32_t>                adjacency_;
    std::vector<std::vector<std::uint32_t>>   rows_;
    std::vector<std::uint32_t>                left_mate_;
    std::vector<std::uint32_t>                right_mate_;
    std::vector<std::size_t>                  to_begin_;
    std::vector<std::size_t>                  cursor_;
    std::vector<std::uint32_t>                to_positions_;
    std::vector<std::uint8_t>                 reached_;
    std::vector<std::uint32_t>                stack_;
    std::vector<std::uint32_t>                index_;
    std::vector<std::uint32_t>                low_;
    std::vector<std::uint32_t>                label_;
    std::vector<std::uint8_t>                 on_stack_;
    std::vector<std::pair<std::uint32_t, std::size_t>> frames_;
    std::vector<std::uint64_t>                mask_;
  };
} // namespace logical::csp::detail

#endif // LOGICAL_CSP_ENGINE_HPP

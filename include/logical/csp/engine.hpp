/*!
 * \file engine.hpp
 * \brief The propagation engine of the constraint solver: the model's constraints compiled into propagators, woken by
 *        domain events and run to a fixed point.
 *
 *        Its one key idea: a propagator is a plain record (a kind, its variables and integers in shared pools)
 *        dispatched by a `switch`, with no virtual call or function object, so that the whole engine is a literal
 *        type the compiler can run. Each variable lists the propagators to wake and the event each waits for (any
 *        removal, a bound move, or fixing); the queue has four priority bands, cheap propagators first, and holds a
 *        propagator at most once.
 *
 *        Filtering strength, per constraint kind: linear `<=`, `==` bounds consistency, `!=` forward checking;
 *        reified linear: the constraint or its negation once `b` is fixed, `b` fixed once the constraint is entailed or
 *        disentailed by the bounds (an equality with one free variable also by its domain); `all_different`: domain
 *        consistency (Régin: `logical::graph`'s Hopcroft-Karp matching, kept and repaired from one run to the next, and the
 *        strongly connected components of the residual graph), bounds consistency (Hall intervals) or value
 *        elimination; `element`, `table` (compact-table), `abs`: domain consistency; `clause`: unit propagation on two
 *        watched literals;
 *        `minimum`, `maximum`, `times`: bounds consistency.
 *        The domain-consistency claims hold for a constraint over distinct variables. A variable in several
 *        positions is filtered soundly but through a relaxation (each position taken as its own variable), and its
 *        propagator is then rerun until nothing changes rather than trusted to be its own fixed point.
 */
#ifndef LOGICAL_CSP_ENGINE_HPP
#define LOGICAL_CSP_ENGINE_HPP

#include <algorithm>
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
    linear,               //!< `Σ a·x rel rhs`.
    reified_linear,       //!< `b ↔ (Σ a·x rel rhs)` or `b → (…)`.
    all_different_value,  //!< all_different by value elimination.
    all_different_domain, //!< all_different by Régin's filtering.
    all_different_bounds, //!< all_different by Hall intervals.
    element,              //!< `y = values[x]`.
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
    prop_kind     kind       {prop_kind::linear};        //!< What it filters.
    relation      rel        {relation::less_equal};     //!< The comparison (linear kinds).
    reification   mode       {reification::equivalence}; //!< The tie to `b` (reified linear).
    std::uint8_t  band       {0};                        //!< Its priority band, 0 (cheapest, first) to 3.
    bool          idempotent {false};                    //!< Whether one run reaches its own fixed point (no self-wake).
    std::uint32_t b          {0};                        //!< The Boolean of a reified linear constraint.
    std::uint32_t table      {0};                        //!< The index of its compact-table data.
    std::size_t   state      {0};                        //!< Its first word of backtrackable state (all_different by value).
    std::int64_t  rhs        {0};                        //!< The right-hand side (linear kinds; the objective's bound).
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

  //! \brief The static data of a compact-table propagator: one bitset of tuples per (variable, value).
  struct table_data
  {
    std::size_t                words      {0};  //!< Words per bitset of tuples.
    std::size_t                live_begin {0};  //!< The live tuples' first word in the backtrackable state.
    std::vector<std::int64_t>  low;             //!< Per column, the lowest value with a bitset.
    std::vector<std::size_t>   base;            //!< Per column, the first word of its lowest value's bitset.
    std::vector<std::uint64_t> supports;        //!< The bitsets, laid end to end.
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

    //! \brief Compiles \p m: its domains, and one propagator per constraint, every propagator queued.
    constexpr explicit engine(const model& m) : store_ {m.domains()}, watches_(m.var_count())
    {
      for (const constraint& c : m.constraints()) {
        compile(c);
      }
      if (m.has_objective()) {
        constraint c;
        c.rhs = linear_limit;
        for (const term& t : m.objective().terms) {
          c.vars.push_back(t.x.id);
          c.data.push_back(m.maximizing() ? -t.coef : t.coef);
        }
        objective_ = static_cast<std::uint32_t>(props_.size());
        compile(c);
      }
      queued_ = dynamic_bitset(props_.size(), true);
    }

    //! \brief The domains.
    [[nodiscard]] constexpr const domain_store& domains() const noexcept
    {
      return store_;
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
      while (true) {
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
          for (std::size_t k {0}; k < queue_.size(); ++k) {
            for (std::size_t i {head_[k]}; i < queue_[k].size(); ++i) {
              queued_.reset(queue_[k][i]);
            }
            queue_[k].clear();
            head_[k] = 0;
          }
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
    // Compilation
    // ---------------------------------------------------------------------------------------------------------------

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

    constexpr void compile(const constraint& c)
    {
      switch (c.kind) {
        case constraint_kind::linear:
          watch_all(add_prop(c, prop_kind::linear, 1, c.rel == relation::less_equal),
                    c.rel == relation::not_equal ? on_fix : on_bounds);
          break;
        case constraint_kind::reified_linear:
          watch_all(add_prop(c, prop_kind::reified_linear, 1, false),
                    c.rel == relation::less_equal ? on_bounds : on_domain);
          watches_[c.b].push_back(watch {.prop = static_cast<std::uint32_t>(props_.size() - 1), .events = on_fix});
          break;
        case constraint_kind::all_different:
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
            props_[p].state = store_.add_state((c.vars.size() + 63) / 64);
            watch_all(p, on_fix);
          }
          break;
        case constraint_kind::element:
          watch_all(add_prop(c, prop_kind::element, 2, true), on_domain);
          break;
        case constraint_kind::table:
          compile_table(c);
          break;
        case constraint_kind::clause:
          compile_clause(c);
          break;
        case constraint_kind::minimum:
          watch_all(add_prop(c, prop_kind::minimum, 1, false), on_bounds);
          break;
        case constraint_kind::maximum:
          watch_all(add_prop(c, prop_kind::maximum, 1, false), on_bounds);
          break;
        case constraint_kind::abs:
          watch_all(add_prop(c, prop_kind::abs, 1, true), on_domain);
          break;
        default: // constraint_kind::times
          watch_all(add_prop(c, prop_kind::times, 1, false), on_bounds);
          break;
      }
    }

    // Two watched literals: positions 0 and 1 (or 0 twice, for a unit clause), moved as literals become false.
    constexpr void compile_clause(const constraint& c)
    {
      const std::uint32_t p {add_prop(c, prop_kind::clause, 0, true)};
      props_[p].state = clause_watch_.size();
      clause_watch_.push_back(0);
      clause_watch_.push_back(c.vars.size() > 1 ? 1 : 0);
      for (std::size_t k {0}; k < std::min<std::size_t>(c.vars.size(), 2); ++k) {
        watches_[c.vars[k]].push_back(watch {.prop = p, .events = on_fix});
      }
    }

    // The tuples whose every value lies in the initial domains become bits; each (column, value) gets the bitset of
    // the tuples holding that value there.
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
        kept    += ok ? 1 : 0;
      }
      table_data d;
      d.words = (kept + 63) / 64;
      for (std::size_t k {0}; k < arity; ++k) {
        d.low.push_back(store_.min(c.vars[k]));
        d.base.push_back(d.supports.size());
        d.supports.resize(d.supports.size()
                          + (static_cast<std::size_t>(store_.max(c.vars[k]) - store_.min(c.vars[k]) + 1) * d.words));
      }
      std::size_t bit {0};
      for (std::size_t t {0}; t < valid.size(); ++t) {
        if (!valid[t]) {
          continue;
        }
        for (std::size_t k {0}; k < arity; ++k) {
          const auto row {static_cast<std::size_t>(c.data[(t * arity) + k] - d.low[k])};
          d.supports[d.base[k] + (row * d.words) + (bit / 64)] |= std::uint64_t {1} << (bit % 64);
        }
        ++bit;
      }
      d.live_begin = store_.add_state(d.words);
      for (std::size_t w {0}; w < d.words; ++w) {
        const std::size_t left {kept - (w * 64)};
        store_.set_state(d.live_begin + w, left >= 64 ? ~std::uint64_t {0} : (std::uint64_t {1} << left) - 1);
      }
      constraint without_tuples {c};
      without_tuples.data.clear();
      const std::uint32_t p     {add_prop(without_tuples, prop_kind::table, 3, true)};
      props_[p].table = static_cast<std::uint32_t>(tables_.size());
      tables_.push_back(std::move(d));
      watch_all(p, on_domain);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Propagation
    // ---------------------------------------------------------------------------------------------------------------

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

    constexpr bool run(const propagator& p)
    {
      switch (p.kind) {
        case prop_kind::linear:
          return enforce(p, p.rel, false);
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
        case prop_kind::table:
          return table(p);
        case prop_kind::clause:
          return clause(p);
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

    // sign · Σ a·x <= c, bounds consistency. One pass is a fixed point: tightening a variable's far bound leaves the
    // minimum of the sum unchanged, so no bound computed here can empty a domain.
    constexpr bool linear_le(const propagator& p,
                             std::int64_t      sign,
                             std::int64_t      c)
    {
      std::int64_t low {0};
      for (std::size_t i {0}; i < arity(p); ++i) {
        const std::int64_t k {sign * data_at(p, i)};
        low += k * (k > 0 ? store_.min(var_at(p, i)) : store_.max(var_at(p, i)));
      }
      if (low > c) {
        return false;
      }
      for (std::size_t i {0}; i < arity(p); ++i) {
        const std::uint32_t x {var_at(p, i)};
        const std::int64_t  k {sign * data_at(p, i)};
        const std::int64_t  slack {c - low + (k * (k > 0 ? store_.min(x) : store_.max(x)))};
        if (k > 0) {
          (void)restrict_max(x, floor_div(slack, k));
        }
        else {
          (void)restrict_min(x, ceil_div(slack, k));
        }
      }
      return true;
    }

    // Σ a·x != c: forward checking, once at most one variable is free.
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
          last = i;
        }
      }
      if (free_count == 0) {
        return fixed_sum != p.rhs;
      }
      if (free_count == 1) {
        const std::int64_t rest {p.rhs - fixed_sum};
        if (rest % data_at(p, last) == 0) {
          (void)remove(var_at(p, last), rest / data_at(p, last));
        }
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
      switch (rel) {
        case relation::less_equal:
          return linear_le(p, 1, p.rhs);
        case relation::equal:
          return linear_le(p, 1, p.rhs) && linear_le(p, -1, -p.rhs);
        default: // relation::not_equal
          return linear_ne(p);
      }
    }

    // Whether `Σ a·x rel rhs` holds or fails whatever the free variables take, from the bounds (and, for an equality
    // with one free variable, from that variable's domain).
    [[nodiscard]] constexpr truth linear_truth(const propagator& p) const
    {
      std::int64_t low        {0};
      std::int64_t high       {0};
      std::int64_t fixed_sum  {0};
      std::size_t  free_count {0};
      std::size_t  last       {0};
      for (std::size_t i {0}; i < arity(p); ++i) {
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
      if (free_count == 0) {
        equal = fixed_sum == p.rhs ? truth::holds : truth::fails;
      }
      else if (p.rhs < low || p.rhs > high) {
        equal = truth::fails;
      }
      else if (free_count == 1) {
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

    // Literal i of a clause: true (its variable fixed to its polarity), false (fixed to the other value), or open.
    [[nodiscard]] constexpr truth literal(const propagator& p,
                                          std::size_t       i) const noexcept
    {
      const std::uint32_t x {var_at(p, i)};
      if (!store_.fixed(x)) {
        return truth::open;
      }
      return store_.min(x) == data_at(p, i) ? truth::holds : truth::fails;
    }

    // Unit propagation on two watched literals. A watch on a false literal moves to any other literal not false;
    // watches are never undone: backtracking only makes literals less false.
    constexpr bool clause(const propagator& p)
    {
      const std::size_t n {arity(p)};
      if (n == 0) {
        return false;
      }
      for (std::size_t slot {0}; slot < 2; ++slot) {
        const std::size_t from {clause_watch_[p.state + slot]};
        if (literal(p, from) != truth::fails) {
          continue;
        }
        for (std::size_t k {0}; k < n; ++k) {
          if (k != clause_watch_[p.state] && k != clause_watch_[p.state + 1] && literal(p, k) != truth::fails) {
            unwatch(var_at(p, from), current_); // current_: this propagator
            watches_[var_at(p, k)].push_back(watch {.prop = current_, .events = on_fix});
            clause_watch_[p.state + slot]                 = k;
            break;
          }
        }
      }
      const std::size_t first  {clause_watch_[p.state]};
      const std::size_t second {clause_watch_[p.state + 1]};
      const truth       a      {literal(p, first)};
      const truth       b      {literal(p, second)};
      if (a == truth::holds || b == truth::holds) {
        return true;
      }
      if (a == truth::fails && b == truth::fails) {
        return false;
      }
      if (a == truth::fails || b == truth::fails || first == second) { // the other is open, or one literal: unit
        const std::size_t unit {a == truth::fails ? second : first};
        (void)assign(var_at(p, unit), data_at(p, unit));
      }
      return true;
    }

    // Removes one watch of propagator `prop` from `x`'s list.
    constexpr void unwatch(std::uint32_t x,
                           std::uint32_t prop)
    {
      std::vector<watch>& list {watches_[x]};
      auto                it   {std::ranges::find_if(list, [prop](const watch& w) { return w.prop == prop; })};
      *it = list.back();
      list.pop_back();
    }

    // Each fixed variable's value is removed from the others once per branch: the state's bit i records that
    // variable i was handled, and the trail clears it on backtracking.
    constexpr bool all_different_value(const propagator& p)
    {
      for (std::size_t i {0}; i < arity(p); ++i) {
        const std::uint32_t x    {var_at(p, i)};
        const std::size_t   word {p.state + (i / 64)};
        const std::uint64_t bit  {std::uint64_t {1} << (i % 64)};
        if (!store_.fixed(x) || (store_.state(word) & bit) != 0) {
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

    // Régin's filtering: a maximum matching of positions to values, then an edge (i, v) outside the matching survives
    // only on an alternating cycle (i and v in one strongly connected component of the residual graph) or on an
    // alternating path from a free value. The matching of the last run is kept, as values, and reused while every
    // mate is still in its domain; otherwise Hopcroft-Karp repairs it from what is left.
    constexpr bool all_different_domain(const propagator& p)
    {
      const std::size_t n {arity(p)};
      // Every position's values (shifted by its offset), position after position: `cells_`, with `adjacency_begin_`
      // marking where each position starts; then the distinct values, `values_`, and each cell's value index.
      cells_.clear();
      adjacency_begin_.assign(n + 1, 0);
      for (std::size_t i {0}; i < n; ++i) {
        store_.append_values(var_at(p, i), data_at(p, i), cells_);
        adjacency_begin_[i + 1] = cells_.size();
      }
      index_values(n);
      const std::size_t m {values_.size()};
      // The last matching where it still holds, each unmatched position then given a free value of its own if it has
      // one; Hopcroft-Karp, warm-started from that, only when some position is left over.
      left_mate_.assign(n, graph::no_vertex);
      right_mate_.assign(m, graph::no_vertex);
      for (std::size_t i {0}; i < n; ++i) {
        const auto j {value_index(regin_mates_[p.state + i])};
        if (j < m && values_[j] == regin_mates_[p.state + i] && right_mate_[j] == graph::no_vertex
            && store_.contains(var_at(p, i), values_[j] - data_at(p, i))) {
          left_mate_[i]  = j;
          right_mate_[j] = static_cast<std::uint32_t>(i);
        }
      }
      bool complete {true};
      for (std::size_t i {0}; i < n; ++i) {
        for (std::size_t e {adjacency_begin_[i]}; e < adjacency_begin_[i + 1] && left_mate_[i] == graph::no_vertex;
             ++e) {
          if (right_mate_[adjacency_[e]] == graph::no_vertex) {
            left_mate_[i]              = adjacency_[e];
            right_mate_[adjacency_[e]] = static_cast<std::uint32_t>(i);
          }
        }
        complete = complete && left_mate_[i] != graph::no_vertex;
      }
      if (!complete) {
        rows_.resize(n); // the rows keep their capacity from run to run
        for (std::size_t i {0}; i < n; ++i) {
          rows_[i].assign(adjacency_.begin() + static_cast<std::ptrdiff_t>(adjacency_begin_[i]),
                          adjacency_.begin() + static_cast<std::ptrdiff_t>(adjacency_begin_[i + 1]));
        }
        graph::bipartite_matching matching {graph::hopcroft_karp(n, m, rows_, left_mate_)};
        if (matching.size < n) {
          return false;
        }
        left_mate_  = std::move(matching.left_mate);
        right_mate_ = std::move(matching.right_mate);
      }
      for (std::size_t i {0}; i < n; ++i) {
        regin_mates_[p.state + i] = values_[left_mate_[i]];
      }
      // Residual graph, implicit: position i (vertex i) → its mate (vertex n + j); value j → every other position
      // whose domain holds it (the CSR rows `to_positions_`).
      to_begin_.assign(m + 1, 0);
      for (std::size_t i {0}; i < n; ++i) {
        for (std::size_t e {adjacency_begin_[i]}; e < adjacency_begin_[i + 1]; ++e) {
          to_begin_[adjacency_[e] + 1] += left_mate_[i] == adjacency_[e] ? 0U : 1U;
        }
      }
      for (std::size_t j {0}; j < m; ++j) {
        to_begin_[j + 1] += to_begin_[j];
      }
      to_positions_.assign(to_begin_[m], 0);
      cursor_.assign(to_begin_.begin(), to_begin_.end() - 1);
      for (std::size_t i {0}; i < n; ++i) {
        for (std::size_t e {adjacency_begin_[i]}; e < adjacency_begin_[i + 1]; ++e) {
          if (left_mate_[i] != adjacency_[e]) {
            to_positions_[cursor_[adjacency_[e]]++] = static_cast<std::uint32_t>(i);
          }
        }
      }
      residual_components(n, m);
      // The values on an alternating path from a free value: free value → position → its mate → …
      reached_.assign(m, 0);
      stack_.clear();
      for (std::size_t j {0}; j < m; ++j) {
        if (right_mate_[j] == graph::no_vertex) {
          reached_[j] = 1;
          stack_.push_back(static_cast<std::uint32_t>(j));
        }
      }
      while (!stack_.empty()) {
        const std::uint32_t j {stack_.back()};
        stack_.pop_back();
        for (std::size_t e {to_begin_[j]}; e < to_begin_[j + 1]; ++e) {
          const std::uint32_t mate {left_mate_[to_positions_[e]]};
          if (reached_[mate] == 0) {
            reached_[mate] = 1;
            stack_.push_back(mate);
          }
        }
      }
      for (std::size_t i {0}; i < n; ++i) {
        for (std::size_t e {adjacency_begin_[i]}; e < adjacency_begin_[i + 1]; ++e) {
          const std::uint32_t j {adjacency_[e]};
          // A variable in several positions loses a value for all of them: possibly a mate, possibly its last.
          if (left_mate_[i] != j && reached_[j] == 0 && label_[i] != label_[n + j]
              && !remove(var_at(p, i), values_[j] - data_at(p, i))) {
            return false;
          }
        }
      }
      return true;
    }

    // Tarjan's strongly connected components of the residual graph (n positions, m values), with an explicit stack:
    // `label_[v]` names v's component.
    constexpr void residual_components(std::size_t n,
                                       std::size_t m)
    {
      const std::size_t total {n + m};
      index_.assign(total, graph::no_vertex);
      low_.assign(total, 0);
      label_.assign(total, 0);
      on_stack_.assign(total, 0);
      stack_.clear();
      frames_.clear();
      std::uint32_t counter {0};
      std::uint32_t components {0};
      // The k-th successor of v, or no_vertex past the last.
      const auto successor = [&](std::uint32_t v, std::size_t k) -> std::uint32_t {
                               if (v < n) {
                                 return k == 0 ? static_cast<std::uint32_t>(n + left_mate_[v]) : graph::no_vertex;
                               }
                               const std::size_t e {to_begin_[v - n] + k};
                               return e < to_begin_[v - n + 1] ? to_positions_[e] : graph::no_vertex;
                             };
      for (std::size_t root {0}; root < total; ++root) {
        if (index_[root] != graph::no_vertex) {
          continue;
        }
        frames_.emplace_back(static_cast<std::uint32_t>(root), 0);
        while (!frames_.empty()) {
          const std::uint32_t v {frames_.back().first};
          if (index_[v] == graph::no_vertex) { // the first visit: a frame is pushed only for an unvisited vertex
            index_[v] = counter;
            low_[v]   = counter;
            ++counter;
            stack_.push_back(v);
            on_stack_[v] = 1;
          }
          const std::uint32_t w {successor(v, frames_.back().second)};
          if (w != graph::no_vertex) {
            ++frames_.back().second;
            if (index_[w] == graph::no_vertex) {
              frames_.emplace_back(w, 0);
            }
            else if (on_stack_[w] != 0) {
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

    // Bounds consistency by Hall intervals: positions whose intervals [min + offset, max + offset] lie within [a, b]
    // and number b - a + 1 use every value of [a, b], so every other position's bounds leave it; more of them fail.
    // The intervals are read once, each a among the lower bounds swept against the positions in increasing upper
    // bound (O(n²)), and the Hall intervals found applied afterwards; the propagator is rerun until nothing moves.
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
      if (cells_.empty()) {
        return;
      }
      std::int64_t low  {cells_.front()};
      std::int64_t high {cells_.front()};
      for (std::size_t i {0}; i < n; ++i) { // a position's cells, never empty, are increasing
        low  = std::min(low, cells_[adjacency_begin_[i]]);
        high = std::max(high, cells_[adjacency_begin_[i + 1] - 1]);
      }
      const auto range {static_cast<std::size_t>(high - low) + 1};
      if (range <= (4 * cells_.size()) + 64) {
        slot_.assign(range, graph::no_vertex);
        for (const std::int64_t v : cells_) {
          slot_[static_cast<std::size_t>(v - low)] = 0;
        }
        for (std::size_t k {0}; k < range; ++k) {
          if (slot_[k] == 0) {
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

    // y = values[x]: x keeps the indices whose value y can take, y the values some index of x gives.
    constexpr bool element(const propagator& p)
    {
      const std::uint32_t x     {var_at(p, 0)};
      const std::uint32_t y     {var_at(p, 1)};
      const auto          count {static_cast<std::int64_t>(p.data_end - p.data_begin)};
      if (!restrict_min(x, 0) || !restrict_max(x, count - 1)) {
        return false;
      }
      for (std::int64_t i {store_.min(x)}; i <= store_.max(x); i = store_.next(x, i)) {
        if (!store_.contains(y, data_at(p, static_cast<std::size_t>(i))) && !remove(x, i)) {
          return false;
        }
      }
      values_.clear();
      for (std::int64_t i {store_.min(x)}; i <= store_.max(x); i = store_.next(x, i)) {
        values_.push_back(data_at(p, static_cast<std::size_t>(i)));
      }
      std::ranges::sort(values_);
      for (std::int64_t v {store_.min(y)}; v <= store_.max(y); v = store_.next(y, v)) {
        // With y the index variable itself, this removal can empty the domain.
        if (!std::ranges::binary_search(values_, v) && !remove(y, v)) {
          return false;
        }
      }
      return true;
    }

    constexpr bool table(const propagator& p)
    {
      const table_data& d {tables_[p.table]};
      mask_.assign(d.words, 0);
      for (std::size_t k {0}; k < arity(p); ++k) {
        const std::uint32_t x {var_at(p, k)};
        std::ranges::fill(mask_, 0);
        for (std::int64_t v {store_.min(x)}; v <= store_.max(x); v = store_.next(x, v)) {
          const std::size_t row {d.base[k] + (static_cast<std::size_t>(v - d.low[k]) * d.words)};
          for (std::size_t w {0}; w < d.words; ++w) {
            mask_[w] |= d.supports[row + w];
          }
        }
        for (std::size_t w {0}; w < d.words; ++w) {
          store_.set_state(d.live_begin + w, store_.state(d.live_begin + w) & mask_[w]);
        }
      }
      bool any {false};
      for (std::size_t w {0}; w < d.words; ++w) {
        any = any || store_.state(d.live_begin + w) != 0;
      }
      if (!any) {
        return false;
      }
      for (std::size_t k {0}; k < arity(p); ++k) {
        const std::uint32_t x {var_at(p, k)};
        for (std::int64_t v {store_.min(x)}; v <= store_.max(x); v = store_.next(x, v)) {
          const std::size_t row       {d.base[k] + (static_cast<std::size_t>(v - d.low[k]) * d.words)};
          bool              supported {false};
          for (std::size_t w {0}; w < d.words && !supported; ++w) {
            supported = (d.supports[row + w] & store_.state(d.live_begin + w)) != 0;
          }
          // A variable in several columns can lose, through one column, the values its other columns need.
          if (!supported && !remove(x, v)) {
            return false;
          }
        }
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
      if (candidates == 1) {
        (void)lower(var_at(p, last), hi(y));
      }
      return candidates != 0;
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

    // Moves x's bounds inward to the nearest values with a support in z = x·y.
    constexpr bool product_factor(std::uint32_t x,
                                  std::uint32_t y,
                                  std::uint32_t z)
    {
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

    // z = x·y: bounds consistency.
    constexpr bool times(const propagator& p)
    {
      const std::uint32_t z {var_at(p, 0)};
      const std::uint32_t x {var_at(p, 1)};
      const std::uint32_t y {var_at(p, 2)};
      const std::int64_t  a {store_.min(x) * store_.min(y)};
      const std::int64_t  b {store_.min(x) * store_.max(y)};
      const std::int64_t  c {store_.max(x) * store_.min(y)};
      const std::int64_t  d {store_.max(x) * store_.max(y)};
      return restrict_min(z, std::min({a, b, c, d})) && restrict_max(z, std::max({a, b, c, d}))
             && product_factor(x, y, z) && product_factor(y, x, z);
    }

    domain_store                              store_;
    std::vector<std::vector<watch>>           watches_;
    std::vector<propagator>                   props_;
    std::vector<std::uint32_t>                vars_;
    std::vector<std::int64_t>                 data_;
    std::vector<table_data>                   tables_;
    std::array<std::vector<std::uint32_t>, 4> queue_        {};
    std::array<std::size_t, 4>                head_         {};
    dynamic_bitset                            queued_;
    std::uint32_t                             current_      {no_prop};
    std::uint32_t                             failed_       {no_prop};
    std::uint32_t                             objective_    {no_prop};
    std::uint64_t                             propagations_ {0};
    std::vector<std::int64_t>                 values_;
    // Régin's state: each propagator's last matching, as values (a hint, never undone), then scratch buffers.
    std::vector<std::size_t>                           clause_watch_; // per clause, its two watched positions
    std::vector<std::int64_t>                          regin_mates_;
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

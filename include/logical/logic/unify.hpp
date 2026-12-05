/*!
 * \file unify.hpp
 * \brief Unification of first-order terms (Robinson's algorithm, the occurs check optional), one-way matching,
 *        variants, and substitutions: building the most general unifier and applying it.
 *
 *        Its one key idea: unification binds variables in a `bindings` object and records each binding on a trail,
 *        so the same routine serves a one-shot `unify(store, a, b)`, which reads the bindings off and undoes them, and
 *        a resolution engine, which keeps them and undoes them only when it backtracks. Every walk is iterative
 *        (an explicit stack), so deep terms such as long lists cost heap, not native stack.
 */
#ifndef LOGICAL_LOGIC_UNIFY_HPP
#define LOGICAL_LOGIC_UNIFY_HPP

#include "term.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace logical::logic {

  /*!
   * \brief A finite map from variables to terms, sorted by variable id.
   *
   *        The substitution `unify` returns is idempotent (no value holds a variable it binds); the one `match`
   *        returns maps pattern variables to subterms of the target as they stand.
   */
  struct substitution
  {
    std::vector<std::pair<term_id, term_id>> pairs; //!< (variable, value), sorted by variable, one per variable.

    /*!
     * \brief The value of `v`.
     * \return It, or `no_id` when `v` is not bound here.
     */
    [[nodiscard]] constexpr term_id lookup(term_id v) const noexcept
    {
      std::size_t low  {0};
      std::size_t high {pairs.size()};
      while (low < high) {
        const std::size_t mid {low + ((high - low) / 2)};
        if (pairs[mid].first < v) {
          low = mid + 1;
        }
        else {
          high = mid;
        }
      }
      return low < pairs.size() && pairs[low].first == v ? pairs[low].second : no_id;
    }

    //! \brief The number of variables bound.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      return pairs.size();
    }

    //! \brief Whether no variable is bound (the identity).
    [[nodiscard]] constexpr bool empty() const noexcept
    {
      return pairs.empty();
    }
  };

  namespace detail {

    //! \brief How a bounded unification ended.
    enum class unify_outcome : std::uint8_t
    {
      unified,  //!< The terms are unified under the bindings made.
      failed,   //!< They do not unify.
      too_large //!< The work budget ran out first (a cyclic or enormous term).
    };

    //! \brief The stacks a unification reuses from call to call.
    struct unify_scratch
    {
      std::vector<std::pair<term_id, term_id>> pairs; //!< Pairs of terms still to unify.
      std::vector<term_id>                     walk;  //!< Terms still to visit by the occurs check.
      //! \brief When set, the cells from `once_base` on are a clause block whose head is unified with an older goal:
      //!        its variables with `(*once)[k]` set occur once in the head and need no occurs check, and the others
      //!        need none while no older variable has been bound into the block.
      const std::vector<bool>* once      {nullptr};
      term_id                  once_base {0}; //!< The first cell `once` describes.
    };

    /*!
     * \brief Whether the unbound variable `v` occurs in `t` under `binds`; each node visited spends one unit of
     *        `budget`, and `too_large` is returned when it runs out.
     */
    [[nodiscard]] constexpr unify_outcome occurs(const term_store&     store,
                                                 const bindings&       binds,
                                                 term_id               v,
                                                 term_id               t,
                                                 std::vector<term_id>& walk,
                                                 std::size_t&          budget)
    {
      walk.clear();
      walk.push_back(t);
      while (!walk.empty()) {
        const term_id x {binds.deref(walk.back())};
        walk.pop_back();
        if (budget == 0) {
          return unify_outcome::too_large;
        }
        --budget;
        if (x == v) {
          return unify_outcome::unified; // read: it occurs
        }
        for (const term_id a : term_access::args(store, x)) {
          walk.push_back(a);
        }
      }
      return unify_outcome::failed; // read: it does not occur
    }

    /*!
     * \brief Unifies `a` and `b`, adding bindings to `binds`; each pair of nodes compared spends one unit of `budget`.
     *
     *        On failure, or when the budget runs out, the bindings made are left on the trail for the caller to undo.
     *        Of two variables, the younger (higher id) is bound to the older.
     */
    [[nodiscard]] constexpr unify_outcome unify_terms(const term_store& store,
                                                      bindings&         binds,
                                                      term_id           a,
                                                      term_id           b,
                                                      bool              occurs_check,
                                                      unify_scratch&    scratch,
                                                      std::size_t&      budget)
    {
      auto& pairs {scratch.pairs};
      pairs.clear();
      pairs.emplace_back(a, b);
      // Whether a variable older than the clause block now leads into it: until then, no goal-side term can hold a
      // variable of the block, and binding one to such a term needs no occurs check.
      bool exposed {false};
      while (!pairs.empty()) {
        const term_id x {binds.deref(pairs.back().first)};
        const term_id y {binds.deref(pairs.back().second)};
        pairs.pop_back();
        if (budget == 0) {
          return unify_outcome::too_large;
        }
        --budget;
        if (x == y) {
          continue;
        }
        const auto&     cx {term_access::cell(store, x)};
        const auto&     cy {term_access::cell(store, y)};
        const term_kind kx {cx.kind};
        const term_kind ky {cy.kind};
        if (kx == term_kind::variable || ky == term_kind::variable) {
          term_id var {x};
          term_id val {y};
          if (kx != term_kind::variable || (ky == term_kind::variable && y > x)) {
            var = y;
            val = x;
          }
          const bool in_block  {scratch.once != nullptr && var >= scratch.once_base};
          const bool exempt    {in_block
                                && ((*scratch.once)[var - scratch.once_base] || (!exposed && val < scratch.once_base))};
          const bool structure {term_access::cell(store, val).kind == term_kind::compound};
          exposed = exposed || (scratch.once != nullptr && !in_block && val >= scratch.once_base && structure);
          if (occurs_check && !exempt && structure) {
            const unify_outcome o {occurs(store, binds, var, val, scratch.walk, budget)};
            if (o == unify_outcome::too_large) {
              return o;
            }
            if (o == unify_outcome::unified) {
              return unify_outcome::failed;
            }
          }
          binds.bind(var, val);
          continue;
        }
        if (kx != ky) {
          return unify_outcome::failed;
        }
        if (kx == term_kind::integer) {
          if (cx.value != cy.value) {
            return unify_outcome::failed;
          }
          continue;
        }
        if (cx.symbol != cy.symbol || cx.arity != cy.arity) {
          return unify_outcome::failed;
        }
        const auto ax {term_access::args(store, x)};
        const auto ay {term_access::args(store, y)};
        for (std::size_t k {ax.size()}; k > 0; --k) {
          pairs.emplace_back(ax[k - 1], ay[k - 1]);
        }
      }
      return unify_outcome::unified;
    }
  } // namespace detail

  /*!
   * \brief Unifies `a` and `b` under `binds`, keeping the bindings on success and undoing them on failure.
   * \param store The terms.
   * \param binds The bindings in force; extended on success.
   * \param a A term of `store`.
   * \param b A term of `store`.
   * \param occurs_check Whether a variable may not be bound to a term containing it. Without it, unification can
   *        build cyclic terms, and unifying two of them may not end: the work is then capped (see below).
   * \return Whether they unify.
   * \throws std::out_of_range When `a` or `b` is not a term of `store`.
   * \throws std::length_error When the comparison visits more than 2^26 pairs of nodes (only a cyclic term,
   *         possible without the occurs check, or a term of tens of millions of nodes does).
   */
  constexpr bool unify(const term_store& store,
                       bindings&         binds,
                       term_id           a,
                       term_id           b,
                       bool              occurs_check = true)
  {
    store.check_term(a);
    store.check_term(b);
    detail::unify_scratch scratch;
    std::size_t           budget  {std::size_t {1} << 26U};
    const std::size_t     mark    {binds.trail_size()};
    const auto            outcome {detail::unify_terms(store, binds, a, b, occurs_check, scratch, budget)};
    if (outcome != detail::unify_outcome::unified) {
      binds.undo(mark);
    }
    if (outcome == detail::unify_outcome::too_large) {
      throw std::length_error("logical::logic::unify: term too large or cyclic");
    }
    return outcome == detail::unify_outcome::unified;
  }

  /*!
   * \brief `t` with its bound variables replaced by their values, recursively: new cells are built only where
   *        something was bound, so an unchanged subterm is shared.
   * \param store The terms; receives the new cells.
   * \param binds The bindings to apply.
   * \param t A term of `store`.
   * \return The resolved term's id.
   * \throws std::invalid_argument When the bindings make `t` cyclic.
   * \throws std::out_of_range When `t` is not a term of `store`.
   */
  constexpr term_id resolve(term_store&     store,
                            const bindings& binds,
                            term_id         t)
  {
    store.check_term(t);
    struct item
    {
      term_id t;
      bool    expanded;
    };
    std::vector<item>    pending {{t, false}};
    std::vector<term_id> results;
    std::vector<bool>    open(store.size(), false);
    std::vector<term_id> args;
    while (!pending.empty()) {
      const item it {pending.back()};
      pending.pop_back();
      if (!it.expanded) {
        const term_id x {binds.deref(it.t)};
        if (!store.is_compound(x)) {
          results.push_back(x);
          continue;
        }
        if (open[x]) {
          throw std::invalid_argument("logical::logic::resolve: cyclic term");
        }
        open[x] = true;
        pending.push_back({x, true});
        const auto xs {store.args(x)};
        for (std::size_t k {xs.size()}; k > 0; --k) {
          pending.push_back({xs[k - 1], false});
        }
        continue;
      }
      open[it.t] = false;
      const std::size_t n     {store.arity(it.t)};
      const std::size_t first {results.size() - n};
      bool              same  {true};
      for (std::size_t k {0}; k < n; ++k) {
        same = same && results[first + k] == store.arg(it.t, k);
      }
      if (same) {
        results.resize(first);
        results.push_back(it.t);
        continue;
      }
      args.assign(results.begin() + static_cast<std::ptrdiff_t>(first), results.end());
      results.resize(first);
      results.push_back(store.compound(store.symbol(it.t), args));
    }
    return results.back();
  }

  /*!
   * \brief The most general unifier of `a` and `b`.
   * \param store The terms; receives the cells of the substitution's values.
   * \param a A term of `store`.
   * \param b A term of `store`.
   * \param occurs_check Whether to refuse binding a variable to a term containing it (Robinson's algorithm); without
   *        it a unifier binding `X` to `f(X)` is cyclic and cannot be written as a substitution.
   * \return The idempotent most general unifier, sorted by variable, or nothing when they do not unify.
   * \throws std::invalid_argument Without the occurs check, when the unifier is cyclic.
   * \throws std::length_error As `unify(store, binds, a, b)`.
   * \throws std::out_of_range When `a` or `b` is not a term of `store`.
   */
  constexpr std::optional<substitution> unify(term_store& store,
                                              term_id     a,
                                              term_id     b,
                                              bool        occurs_check = true)
  {
    bindings binds;
    if (!unify(store, binds, a, b, occurs_check)) {
      return std::nullopt;
    }
    std::vector<term_id> vars {binds.trail()};
    std::ranges::sort(vars);
    substitution result;
    for (const term_id v : vars) {
      result.pairs.emplace_back(v, resolve(store, binds, v));
    }
    return result;
  }

  /*!
   * \brief `t` with every variable bound by `sigma` replaced by its value, simultaneously (values are not
   *        themselves substituted).
   * \param store The terms; receives the new cells.
   * \param sigma The substitution, sorted by variable.
   * \param t A term of `store`.
   * \return The image's id; `t` itself when `sigma` binds none of its variables.
   * \throws std::out_of_range When `t` or a value is not a term of `store`.
   */
  constexpr term_id apply(term_store&         store,
                          const substitution& sigma,
                          term_id             t)
  {
    store.check_term(t);
    for (const auto& [v, value] : sigma.pairs) {
      store.check_term(value);
    }
    struct item
    {
      term_id t;
      bool    expanded;
    };
    std::vector<item>    pending {{t, false}};
    std::vector<term_id> results;
    std::vector<term_id> args;
    while (!pending.empty()) {
      const item it {pending.back()};
      pending.pop_back();
      if (!it.expanded) {
        if (store.is_variable(it.t)) {
          const term_id value {sigma.lookup(it.t)};
          results.push_back(value == no_id ? it.t : value);
          continue;
        }
        if (!store.is_compound(it.t)) {
          results.push_back(it.t);
          continue;
        }
        pending.push_back({it.t, true});
        const auto xs {store.args(it.t)};
        for (std::size_t k {xs.size()}; k > 0; --k) {
          pending.push_back({xs[k - 1], false});
        }
        continue;
      }
      const std::size_t n     {store.arity(it.t)};
      const std::size_t first {results.size() - n};
      bool              same  {true};
      for (std::size_t k {0}; k < n; ++k) {
        same = same && results[first + k] == store.arg(it.t, k);
      }
      if (same) {
        results.resize(first);
        results.push_back(it.t);
        continue;
      }
      args.assign(results.begin() + static_cast<std::ptrdiff_t>(first), results.end());
      results.resize(first);
      results.push_back(store.compound(store.symbol(it.t), args));
    }
    return results.back();
  }

  /*!
   * \brief One-way matching: a substitution `sigma` of the variables of `pattern` with `sigma(pattern)` identical to
   *        `target`, the variables of `target` held fixed (treated as constants).
   * \param store The terms.
   * \param pattern A term of `store`.
   * \param target A term of `store`.
   * \return The matcher, sorted by variable (its values are subterms of `target`), or nothing.
   * \throws std::out_of_range When `pattern` or `target` is not a term of `store`.
   */
  constexpr std::optional<substitution> match(const term_store& store,
                                              term_id           pattern,
                                              term_id           target)
  {
    store.check_term(pattern);
    store.check_term(target);
    substitution                             sigma;
    std::vector<std::pair<term_id, term_id>> pending {{pattern, target}};
    while (!pending.empty()) {
      const auto [p, t] {pending.back()};
      pending.pop_back();
      if (store.is_variable(p)) {
        const auto at {std::ranges::lower_bound(sigma.pairs, std::pair<term_id, term_id> {p, 0})};
        if (at != sigma.pairs.end() && at->first == p) {
          if (!store.equal(at->second, t)) {
            return std::nullopt;
          }
          continue;
        }
        sigma.pairs.insert(at, {p, t});
        continue;
      }
      if (store.kind(p) != store.kind(t)) {
        return std::nullopt;
      }
      if (store.is_integer(p)) {
        if (store.value(p) != store.value(t)) {
          return std::nullopt;
        }
        continue;
      }
      if (store.symbol(p) != store.symbol(t) || store.arity(p) != store.arity(t)) {
        return std::nullopt;
      }
      const auto ps {store.args(p)};
      const auto ts {store.args(t)};
      for (std::size_t k {ps.size()}; k > 0; --k) {
        pending.emplace_back(ps[k - 1], ts[k - 1]);
      }
    }
    return sigma;
  }

  /*!
   * \brief Whether `general` subsumes `specific`: some substitution of the variables of `general` makes it
   *        identical to `specific` (Prolog's `subsumes_term/2` when the two share no variable).
   * \throws std::out_of_range When either is not a term of `store`.
   */
  [[nodiscard]] constexpr bool subsumes(const term_store& store,
                                        term_id           general,
                                        term_id           specific)
  {
    return match(store, general, specific).has_value();
  }

  /*!
   * \brief Whether `a` and `b` are variants: equal up to a one-to-one renaming of their variables.
   * \throws std::out_of_range When either is not a term of `store`.
   */
  [[nodiscard]] constexpr bool variant(const term_store& store,
                                       term_id           a,
                                       term_id           b)
  {
    store.check_term(a);
    store.check_term(b);
    std::vector<std::pair<term_id, term_id>> renaming;
    std::vector<std::pair<term_id, term_id>> pending {{a, b}};
    while (!pending.empty()) {
      const auto [x, y] {pending.back()};
      pending.pop_back();
      if (store.kind(x) != store.kind(y)) {
        return false;
      }
      switch (store.kind(x)) {
        case term_kind::variable: {
            bool known {false};
            for (const auto& [from, to] : renaming) {
              if (from == x || to == y) {
                if (from != x || to != y) {
                  return false;
                }
                known = true;
              }
            }
            if (!known) {
              renaming.emplace_back(x, y);
            }
            break;
          }
        case term_kind::integer:
          if (store.value(x) != store.value(y)) {
            return false;
          }
          break;
        default: { // atom or compound
            if (store.symbol(x) != store.symbol(y) || store.arity(x) != store.arity(y)) {
              return false;
            }
            const auto xs {store.args(x)};
            const auto ys {store.args(y)};
            for (std::size_t k {xs.size()}; k > 0; --k) {
              pending.emplace_back(xs[k - 1], ys[k - 1]);
            }
            break;
          }
      }
    }
    return true;
  }
} // namespace logical::logic

#endif // LOGICAL_LOGIC_UNIFY_HPP

/*!
 * \file order.hpp
 * \brief Partial orders over `{0, …, n-1}`, given as a `relation` read as `a ≤ b`: the Hasse diagram, extremal
 *        elements, bounds, suprema and infima, lattices, linear extensions, chains and antichains.
 *
 *        Its one key idea: Dilworth's theorem is a bipartite matching. Matching each element to a strict successor
 *        links the elements into chains; a maximum matching M leaves n - |M| chains, the fewest possible, and König's
 *        construction of a minimum vertex cover from M yields an antichain of exactly that size, a certificate that
 *        neither can be improved. The matching is a plain augmenting-path search, inside this layer.
 *
 *        Every function but `linear_extension` requires a partial order (reflexive, antisymmetric, transitive) and
 *        throws `std::invalid_argument` otherwise; the sets they take must be over the order's universe.
 */
#ifndef LOGICAL_SETS_ORDER_HPP
#define LOGICAL_SETS_ORDER_HPP

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <vector>

#include "../core/error.hpp"
#include "finite_set.hpp"
#include "relation.hpp"

namespace logical::sets {

  namespace detail {

    //! \brief Throws `std::invalid_argument` with `what` unless `order` is a partial order.
    constexpr void require_partial_order(const relation& order,
                                         const char    * what)
    {
      if (!order.is_homogeneous() || !order.is_partial_order()) {
        throw argument_error(what);
      }
    }

    //! \brief Throws `std::invalid_argument` with `what` unless `s` is over the universe of `order`.
    constexpr void require_over(const relation&   order,
                                const finite_set& s,
                                const char      * what)
    {
      if (s.universe_size() != order.source_size()) {
        throw argument_error(what);
      }
    }

    //! \brief The x of `s` with `s ⊆ rows.row(x)`, if any: the least element when `rows` is ≤, the greatest when ≥.
    [[nodiscard]] constexpr std::optional<element> bottom_of(const relation&   rows,
                                                             const finite_set& s)
    {
      for (const element x : s) {
        if (s.is_subset_of(rows.row(x))) {
          return x;
        }
      }
      return std::nullopt;
    }

    //! \brief The x of `s` whose row in `rows` meets `s` in `{x}` alone: the maximal elements when `rows` is ≤, the
    //!        minimal ones when it is ≥.
    [[nodiscard]] constexpr finite_set tops_of(const relation&   rows,
                                               const finite_set& s)
    {
      finite_set out {s.universe_size()};
      for (const element x : s) {
        if ((rows.row(x) & s).size() == 1) {
          out.insert(x);
        }
      }
      return out;
    }

    //! \brief `∩ rows.row(x)` over `x ∈ s`, the whole universe when `s` is empty: the upper bounds when `rows` is ≤.
    [[nodiscard]] constexpr finite_set common_successors(const relation&   rows,
                                                         const finite_set& s)
    {
      finite_set out {finite_set::full(s.universe_size())};
      for (const element x : s) {
        out &= rows.row(x);
      }
      return out;
    }

    //! \brief The rows of the strict order `<`.
    [[nodiscard]] constexpr std::vector<finite_set> strict_rows(const relation& order)
    {
      std::vector<finite_set> rows;
      rows.reserve(order.source_size());
      for (std::size_t x {0}; x < order.source_size(); ++x) {
        rows.push_back(order.row(static_cast<element>(x)));
        rows.back().erase(static_cast<element>(x));
      }
      return rows;
    }

    //! \brief A maximum matching between a left and a right copy of the universe, edges `x → y` for `x < y`.
    struct chain_matching
    {
      static constexpr std::size_t none {dynamic_bitset::npos}; //!< No partner.
      std::vector<std::size_t>     successor;                   //!< The y matched to left x, or `none`.
      std::vector<std::size_t>     predecessor;                 //!< The x matched to right y, or `none`.
    };

    //! \brief The first set position at or after `from`, or `npos`.
    [[nodiscard]] constexpr std::size_t scan(const dynamic_bitset& bits,
                                             std::size_t           from) noexcept
    {
      return from == 0 ? bits.find_first() : bits.find_next(from - 1);
    }

    //! \brief A maximum matching of the strict order's bipartite graph, by augmenting paths (Kuhn's algorithm, with
    //!        an explicit stack): O(n · |<|) steps.
    [[nodiscard]] constexpr chain_matching match_chains(const std::vector<finite_set>& strict)
    {
      // One left vertex of the augmenting path being searched: the next candidate to try and the one taken.
      struct frame
      {
        std::size_t left;
        std::size_t cursor;
        std::size_t via;
      };
      const std::size_t  n {strict.size()};
      chain_matching     m {.successor   = std::vector<std::size_t>(n, chain_matching::none),
                            .predecessor = std::vector<std::size_t>(n, chain_matching::none)};
      dynamic_bitset     visited(n);
      std::vector<frame> stack;
      for (std::size_t x {0}; x < n; ++x) {
        visited.reset_all();
        stack.assign(1, frame {.left = x, .cursor = 0, .via = chain_matching::none});
        while (!stack.empty()) {
          frame&      top        {stack.back()};
          const auto& candidates {strict[top.left].bits()};
          std::size_t y          {scan(candidates, top.cursor)};
          while (y != dynamic_bitset::npos && visited.test(y)) {
            y = candidates.find_next(y);
          }
          if (y == dynamic_bitset::npos) {
            stack.pop_back();
            continue;
          }
          top.cursor = y + 1;
          top.via    = y;
          visited.set(y);
          if (m.predecessor[y] == chain_matching::none) {
            for (const frame& f : stack) {
              m.successor[f.left]  = f.via;
              m.predecessor[f.via] = f.left;
            }
            break;
          }
          stack.push_back(frame {.left = m.predecessor[y], .cursor = 0, .via = chain_matching::none});
        }
      }
      return m;
    }
  } // namespace detail

  /*!
   * \brief The Hasse diagram (transitive reduction) of a partial order: the covering pairs `a ⋖ b`, `a < b` with no
   *        c such that `a < c < b`.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr relation hasse_diagram(const relation& order)
  {
    detail::require_partial_order(order, "logical::sets::hasse_diagram: not a partial order");
    const std::vector<finite_set> strict {detail::strict_rows(order)};
    relation                      covers {order.source_size()};
    for (std::size_t a {0}; a < strict.size(); ++a) {
      finite_set above {strict[a]};
      for (const element c : strict[a]) {
        above -= strict[c];
      }
      for (const element b : above) {
        covers.add(static_cast<element>(a), b);
      }
    }
    return covers;
  }

  /*!
   * \brief The minimal elements of `s`: those with no smaller element in `s`.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr finite_set minimal_elements(const relation&   order,
                                                      const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::minimal_elements: not a partial order");
    detail::require_over(order, s, "logical::sets::minimal_elements: set not over the order's universe");
    return detail::tops_of(inverse(order), s);
  }

  /*!
   * \brief The minimal elements of the whole universe.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr finite_set minimal_elements(const relation& order)
  {
    return minimal_elements(order, finite_set::full(order.source_size()));
  }

  /*!
   * \brief The maximal elements of `s`: those with no larger element in `s`.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr finite_set maximal_elements(const relation&   order,
                                                      const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::maximal_elements: not a partial order");
    detail::require_over(order, s, "logical::sets::maximal_elements: set not over the order's universe");
    return detail::tops_of(order, s);
  }

  /*!
   * \brief The maximal elements of the whole universe.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr finite_set maximal_elements(const relation& order)
  {
    return maximal_elements(order, finite_set::full(order.source_size()));
  }

  /*!
   * \brief The least element of `s` (below every element of `s`), if it has one.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr std::optional<element> least_element(const relation&   order,
                                                               const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::least_element: not a partial order");
    detail::require_over(order, s, "logical::sets::least_element: set not over the order's universe");
    return detail::bottom_of(order, s);
  }

  /*!
   * \brief The least element of the whole universe, if it has one.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr std::optional<element> least_element(const relation& order)
  {
    return least_element(order, finite_set::full(order.source_size()));
  }

  /*!
   * \brief The greatest element of `s` (above every element of `s`), if it has one.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr std::optional<element> greatest_element(const relation&   order,
                                                                  const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::greatest_element: not a partial order");
    detail::require_over(order, s, "logical::sets::greatest_element: set not over the order's universe");
    return detail::bottom_of(inverse(order), s);
  }

  /*!
   * \brief The greatest element of the whole universe, if it has one.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr std::optional<element> greatest_element(const relation& order)
  {
    return greatest_element(order, finite_set::full(order.source_size()));
  }

  /*!
   * \brief The upper bounds of `s`: the u with `x ≤ u` for every x in `s` (the whole universe when `s` is empty).
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr finite_set upper_bounds(const relation&   order,
                                                  const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::upper_bounds: not a partial order");
    detail::require_over(order, s, "logical::sets::upper_bounds: set not over the order's universe");
    return detail::common_successors(order, s);
  }

  /*!
   * \brief The lower bounds of `s`: the l with `l ≤ x` for every x in `s` (the whole universe when `s` is empty).
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr finite_set lower_bounds(const relation&   order,
                                                  const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::lower_bounds: not a partial order");
    detail::require_over(order, s, "logical::sets::lower_bounds: set not over the order's universe");
    return detail::common_successors(inverse(order), s);
  }

  /*!
   * \brief The supremum (join, least upper bound) of `s`, if it has one; that of the empty set is the least element.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr std::optional<element> supremum(const relation&   order,
                                                          const finite_set& s)
  {
    return detail::bottom_of(order, upper_bounds(order, s));
  }

  /*!
   * \brief The infimum (meet, greatest lower bound) of `s`, if it has one; that of the empty set is the greatest
   *        element.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr std::optional<element> infimum(const relation&   order,
                                                         const finite_set& s)
  {
    return detail::bottom_of(inverse(order), lower_bounds(order, s));
  }

  /*!
   * \brief Whether a partial order is a lattice: every two elements have a supremum and an infimum. The empty order
   *        is one, vacuously. O(n^3 · n / 64).
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr bool is_lattice(const relation& order)
  {
    detail::require_partial_order(order, "logical::sets::is_lattice: not a partial order");
    const relation    above {inverse(order)};
    const std::size_t n     {order.source_size()};
    for (std::size_t a {0}; a < n; ++a) {
      for (std::size_t b {a + 1}; b < n; ++b) {
        const finite_set pair_set {n, {static_cast<element>(a), static_cast<element>(b)}};
        if (!detail::bottom_of(order, detail::common_successors(order, pair_set))
            || !detail::bottom_of(above, detail::common_successors(above, pair_set))) {
          return false;
        }
      }
    }
    return true;
  }

  /*!
   * \brief Whether every two elements of `s` are comparable.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr bool is_chain(const relation&   order,
                                        const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::is_chain: not a partial order");
    detail::require_over(order, s, "logical::sets::is_chain: set not over the order's universe");
    return std::ranges::all_of(s, [&](element x) {
                                 return std::ranges::all_of(s, [&](element y) { return order.contains(x, y) || order.contains(y, x); });
                               });
  }

  /*!
   * \brief Whether no two distinct elements of `s` are comparable.
   * \throws std::invalid_argument If `order` is not a partial order or `s` is not over its universe.
   */
  [[nodiscard]] constexpr bool is_antichain(const relation&   order,
                                            const finite_set& s)
  {
    detail::require_partial_order(order, "logical::sets::is_antichain: not a partial order");
    detail::require_over(order, s, "logical::sets::is_antichain: set not over the order's universe");
    return std::ranges::all_of(s, [&](element x) {
                                 return std::ranges::all_of(s, [&](element y) { return x == y || !order.contains(x, y); });
                               });
  }

  /*!
   * \brief A linear extension (topological order) of a relation whose pairs `a R b`, `a ≠ b`, form no cycle: every
   *        element once, each before those it relates to. Among the elements free to come next the smallest comes
   *        first, so the answer is the lexicographically smallest one. Loops `a R a` are ignored, so a partial order
   *        is accepted as it is.
   * \throws std::invalid_argument If `r` is heterogeneous or has a cycle through distinct elements.
   */
  [[nodiscard]] constexpr std::vector<element> linear_extension(const relation& r)
  {
    if (!r.is_homogeneous()) {
      throw argument_error("logical::sets::linear_extension: relation between two sets");
    }
    const std::size_t        n {r.source_size()};
    std::vector<std::size_t> pending(n, 0);
    for (const auto& [a, b] : r.pairs()) {
      if (a != b) {
        ++pending[b];
      }
    }
    finite_set ready {n};
    for (std::size_t x {0}; x < n; ++x) {
      if (pending[x] == 0) {
        ready.insert(static_cast<element>(x));
      }
    }
    std::vector<element> out;
    out.reserve(n);
    while (!ready.empty()) {
      const element x {*ready.begin()};
      ready.erase(x);
      out.push_back(x);
      for (const element y : r.row(x)) {
        if (y != x && --pending[y] == 0) {
          ready.insert(y);
        }
      }
    }
    if (out.size() != n) {
      throw argument_error("logical::sets::linear_extension: the relation has a cycle");
    }
    return out;
  }

  /*!
   * \brief A longest chain, ascending; its length is the height of the order. Among the longest, the one ending at
   *        the smallest element, each step from the smallest possible predecessor.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr std::vector<element> longest_chain(const relation& order)
  {
    detail::require_partial_order(order, "logical::sets::longest_chain: not a partial order");
    constexpr std::size_t    none  {dynamic_bitset::npos};
    const std::size_t        n     {order.source_size()};
    const relation           below {inverse(order)};
    std::vector<std::size_t> length(n, 0);
    std::vector<std::size_t> previous(n, none);
    for (const element x : linear_extension(order)) {
      length[x] = 1;
      for (const element y : below.row(x)) {
        if (y != x && length[y] + 1 > length[x]) {
          length[x]   = length[y] + 1;
          previous[x] = y;
        }
      }
    }
    std::size_t top {none};
    for (std::size_t x {0}; x < n; ++x) {
      if (top == none || length[x] > length[top]) {
        top = x;
      }
    }
    std::vector<element> chain;
    for (std::size_t x {top}; x != none; x = previous[x]) {
      chain.insert(chain.begin(), static_cast<element>(x));
    }
    return chain;
  }

  /*!
   * \brief A minimum partition of the universe into chains (Dilworth): each chain ascending, the chains ordered by
   *        their least elements. Their number is the width of the order.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr std::vector<std::vector<element>> minimum_chain_partition(const relation& order)
  {
    detail::require_partial_order(order, "logical::sets::minimum_chain_partition: not a partial order");
    const detail::chain_matching      m {detail::match_chains(detail::strict_rows(order))};
    std::vector<std::vector<element>> chains;
    for (std::size_t x {0}; x < m.predecessor.size(); ++x) {
      if (m.predecessor[x] == detail::chain_matching::none) {
        chains.emplace_back();
        for (std::size_t y {x}; y != detail::chain_matching::none; y = m.successor[y]) {
          chains.back().push_back(static_cast<element>(y));
        }
      }
    }
    return chains;
  }

  /*!
   * \brief A maximum antichain; its size is the width of the order, the number of chains of
   *        `minimum_chain_partition`.
   * \throws std::invalid_argument If `order` is not a partial order.
   */
  [[nodiscard]] constexpr finite_set maximum_antichain(const relation& order)
  {
    detail::require_partial_order(order, "logical::sets::maximum_antichain: not a partial order");
    const std::vector<finite_set> strict {detail::strict_rows(order)};
    const detail::chain_matching  m      {detail::match_chains(strict)};
    const std::size_t             n      {strict.size()};
    // König: the left vertices reachable from an unmatched left vertex by alternating paths (Z_L) and the right
    // vertices they reach (Z_R); the minimum vertex cover is (L \ Z_L) ∪ Z_R, the antichain what it leaves out.
    finite_set               left_reached  {n};
    finite_set               right_reached {n};
    std::vector<std::size_t> queue;
    for (std::size_t x {0}; x < n; ++x) {
      if (m.successor[x] == detail::chain_matching::none) {
        left_reached.insert(static_cast<element>(x));
        queue.push_back(x);
      }
    }
    for (std::size_t head {0}; head < queue.size(); ++head) {
      for (const element y : strict[queue[head]]) {
        if (right_reached.insert(y)) {
          // A maximum matching has no augmenting path, so y, reached from an unmatched left vertex, is matched; its
          // partner is matched to y alone, so this is the first time it is reached.
          const std::size_t x {m.predecessor[y]};
          left_reached.insert(static_cast<element>(x));
          queue.push_back(x);
        }
      }
    }
    return left_reached - right_reached;
  }
} // namespace logical::sets

#endif // LOGICAL_SETS_ORDER_HPP

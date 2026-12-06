/*!
 * \file spanning_tree.hpp
 * \brief Minimum spanning forests of an undirected graph: Kruskal's algorithm over a union–find, and Prim's over a
 *        binary heap, which give the same total weight.
 *
 *        Its one key idea: a forest is named by the indices of its edges, so parallel edges of different weights stay
 *        distinguishable and the answer can be checked against the edge list it came from.
 */
#ifndef LOGICAL_GRAPH_SPANNING_TREE_HPP
#define LOGICAL_GRAPH_SPANNING_TREE_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A spanning forest: one spanning tree per connected component.
  struct spanning_forest
  {
    std::vector<std::uint32_t> edges;            //!< The indices of its edges, in the order they were chosen.
    std::int64_t               total_weight {0}; //!< The sum of their weights.
  };

  namespace detail {

    /*!
     * \brief An exact sum of `std::int64_t` terms in two words (a signed high word over an unsigned low one), so that
     *        only the final total, not a partial sum in some order, must fit.
     */
    class exact_sum
    {
    public:

      //! \brief Adds \p term.
      constexpr void add(std::int64_t term) noexcept
      {
        const std::uint64_t before {low_};
        low_  += static_cast<std::uint64_t>(term);
        high_ += (term < 0 ? -1 : 0) + (low_ < before ? 1 : 0);
      }

      /*!
       * \brief The total.
       * \throws std::out_of_range naming \p what if it does not fit a `std::int64_t`.
       */
      [[nodiscard]] constexpr std::int64_t value(const char* what) const
      {
        const bool negative_low {(low_ >> 63U) != 0};
        if (high_ != (negative_low ? -1 : 0)) {
          throw std::out_of_range(what);
        }
        return static_cast<std::int64_t>(low_);
      }

    private:

      std::int64_t  high_ {0};
      std::uint64_t low_  {0};
    };

    //! \brief One edge carried through the radix sort: its weight, its endpoints and its index in the edge list.
    struct weighted_endpoint
    {
      std::int64_t  weight {0}; //!< The weight.
      std::uint32_t source {0}; //!< The first endpoint.
      std::uint32_t target {0}; //!< The second endpoint.
      std::uint32_t index  {0}; //!< The index of the edge in the graph's edge list.
    };

    //! \brief The unsigned order of a signed weight: the sign bit flipped, so a radix sort orders `std::int64_t`.
    [[nodiscard]] constexpr std::uint64_t weight_rank(std::int64_t weight) noexcept
    {
      return static_cast<std::uint64_t>(weight)
             ^ (std::uint64_t {1} << std::numeric_limits<std::int64_t>::digits);
    }

    /*!
     * \brief \p edges ordered by increasing weight and, for equal weights, by increasing index.
     *
     *        A least-significant-digit radix sort on `weight_rank`. It is stable, and the input is already in index
     *        order, so equal weights stay in index order. A weight range that fits one byte is one counting pass
     *        straight out of \p edges; a wider range takes one pass per byte that actually varies.
     */
    [[nodiscard]] constexpr std::vector<weighted_endpoint> order_edges(const std::vector<edge>& edges)
    {
      constexpr std::size_t          digits {std::numeric_limits<std::uint8_t>::max() + std::size_t {1}};
      constexpr unsigned             bits   {std::numeric_limits<std::uint8_t>::digits};
      constexpr std::uint64_t        mask   {std::numeric_limits<std::uint8_t>::max()};
      const std::size_t              m      {edges.size()};
      std::vector<weighted_endpoint> ordered(m);
      if (m == 0) {
        return ordered;
      }
      std::uint64_t min_key {weight_rank(edges[0].weight)};
      std::uint64_t max_key {min_key};
      for (std::size_t i {1}; i < m; ++i) {
        const std::uint64_t key {weight_rank(edges[i].weight)};
        if (key < min_key) {
          min_key = key;
        }
        if (key > max_key) {
          max_key = key;
        }
      }
      const auto place = [&](std::size_t slot, std::size_t edge_index) {
                           const edge& e {edges[edge_index]};
                           ordered[slot]                                                           = weighted_endpoint {.weight = e.weight,
                                                                                           .source = e.source,
                                                                                           .target = e.target,
                                                                                           .index  = index(edge_index)};
                         };
      const std::uint64_t range {max_key - min_key};
      if (range <= mask) {
        std::array<std::size_t, digits> count {};
        for (const edge& e : edges) {
          ++count[static_cast<std::size_t>(weight_rank(e.weight) - min_key)];
        }
        std::size_t sum {0};
        for (std::size_t& c : count) {
          const std::size_t here {c};
          c    = sum;
          sum += here;
        }
        for (std::size_t i {0}; i < m; ++i) {
          const std::size_t digit {static_cast<std::size_t>(weight_rank(edges[i].weight) - min_key)};
          place(count[digit]++, i);
        }
        return ordered;
      }
      for (std::size_t i {0}; i < m; ++i) {
        place(i, i);
      }
      std::vector<weighted_endpoint>  buffer(m);
      std::vector<weighted_endpoint>* src {&ordered};
      std::vector<weighted_endpoint>* dst {&buffer};
      for (unsigned shift {0};; shift += bits) {
        std::array<std::size_t, digits> count {};
        for (const weighted_endpoint& e : *src) {
          const std::uint64_t key {weight_rank(e.weight) - min_key};
          ++count[static_cast<std::size_t>((key >> shift) & mask)];
        }
        std::size_t varied {0};
        for (const std::size_t c : count) {
          if (c != 0) {
            ++varied;
          }
        }
        if (varied > 1) {
          std::size_t sum {0};
          for (std::size_t& c : count) {
            const std::size_t here {c};
            c    = sum;
            sum += here;
          }
          for (const weighted_endpoint& e : *src) {
            const std::uint64_t key {weight_rank(e.weight) - min_key};
            (*dst)[count[static_cast<std::size_t>((key >> shift) & mask)]++] = e;
          }
          std::swap(src, dst);
        }
        if ((range >> shift) <= mask) {
          break;
        }
      }
      if (src != &ordered) {
        ordered.swap(buffer);
      }
      return ordered;
    }

    /*!
     * \brief Disjoint sets over `0 .. n-1` for Kruskal: union by size, path halving, no bounds checks (every index
     *        is an endpoint of the graph).
     */
    class component_sets
    {
    public:

      //! \brief \p n singletons.
      constexpr explicit component_sets(std::size_t n) : parent_(n), size_(n, 1)
      {
        for (std::size_t i {0}; i < n; ++i) {
          parent_[i] = index(i);
        }
      }

      //! \brief Merges the sets of \p a and \p b. \return Whether they were distinct.
      constexpr bool unite(std::uint32_t a,
                           std::uint32_t b) noexcept
      {
        a = find(a);
        b = find(b);
        if (a == b) {
          return false;
        }
        if (size_[a] < size_[b]) {
          std::swap(a, b);
        }
        parent_[b]  = a;
        size_[a]   += size_[b];
        return true;
      }

    private:

      constexpr std::uint32_t find(std::uint32_t x) noexcept
      {
        while (parent_[x] != x) {
          parent_[x] = parent_[parent_[x]];
          x          = parent_[x];
        }
        return x;
      }

      std::vector<std::uint32_t> parent_;
      std::vector<std::uint32_t> size_;
    };
  } // namespace detail

  /*!
   * \brief A minimum spanning forest by Kruskal's algorithm: edges by increasing weight, ties by increasing index
   *        (a stable radix sort on the integer weights), each kept if it joins two trees. Self-loops are never kept.
   * \param g The undirected graph; weights of any sign.
   * \return The forest, `n - c` edges for `c` components.
   * \throws std::out_of_range if the total weight does not fit a `std::int64_t` (a partial sum need not).
   */
  [[nodiscard]] constexpr spanning_forest kruskal(const graph& g)
  {
    const std::vector<detail::weighted_endpoint> ordered {detail::order_edges(g.edges())};
    detail::component_sets                       sets    {g.vertex_count()};
    spanning_forest                              forest;
    detail::exact_sum                            total;
    forest.edges.reserve(std::min(ordered.size(), g.vertex_count()));
    for (const detail::weighted_endpoint& e : ordered) {
      if (sets.unite(e.source, e.target)) {
        forest.edges.push_back(e.index);
        total.add(e.weight);
      }
    }
    forest.total_weight = total.value("logical::graph::kruskal: the total weight exceeds std::int64_t");
    return forest;
  }

  /*!
   * \brief A minimum spanning forest: Kruskal's.
   * \param g The undirected graph; weights of any sign.
   * \return The forest, as `kruskal` returns it.
   * \throws std::out_of_range if the total weight does not fit a `std::int64_t` (a partial sum need not).
   */
  [[nodiscard]] constexpr spanning_forest minimum_spanning_forest(const graph& g)
  {
    return kruskal(g);
  }

  /*!
   * \brief A minimum spanning forest by Prim's algorithm, growing a tree from each component's smallest vertex; a
   *        lighter arc, then a smaller edge index, wins a tie.
   * \param g The undirected graph; weights of any sign.
   * \return The forest, `n - c` edges for `c` components.
   * \throws std::out_of_range if the total weight does not fit a `std::int64_t` (a partial sum need not).
   */
  [[nodiscard]] constexpr spanning_forest prim(const graph& g)
  {
    const std::size_t n {g.vertex_count()};
    using entry = std::tuple<std::int64_t, std::uint32_t, std::uint32_t>; // weight, edge, vertex reached
    std::vector<entry> heap;
    const auto         later = [](const entry& a, const entry& b) { return a > b; };
    std::vector<bool>  in_tree(n, false);
    spanning_forest    forest;
    detail::exact_sum  total;
    const auto         take = [&](std::uint32_t v) {
                                in_tree[v]       = true;
                                const auto next    {g.neighbors(v)};
                                const auto weights {g.arc_weights(v)};
                                const auto ids     {g.arc_edges(v)};
                                for (std::size_t k {0}; k < next.size(); ++k) {
                                  if (!in_tree[next[k]]) {
                                    heap.emplace_back(weights[k], ids[k], next[k]);
                                    std::ranges::push_heap(heap, later);
                                  }
                                }
                              };
    for (std::size_t root {0}; root < n; ++root) {
      if (in_tree[root]) {
        continue;
      }
      take(detail::index(root));
      while (!heap.empty()) {
        std::ranges::pop_heap(heap, later);
        const auto [weight, id, v] = heap.back();
        heap.pop_back();
        if (in_tree[v]) {
          continue;
        }
        forest.edges.push_back(id);
        total.add(weight);
        take(v);
      }
    }
    forest.total_weight = total.value("logical::graph::prim: the total weight exceeds std::int64_t");
    return forest;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_SPANNING_TREE_HPP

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
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "basic_graph.hpp"
#include "union_find.hpp"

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
  } // namespace detail

  /*!
   * \brief A minimum spanning forest by Kruskal's algorithm: edges by increasing weight, ties by increasing index,
   *        each kept if it joins two trees. Self-loops are never kept.
   * \param g The undirected graph; weights of any sign.
   * \return The forest, `n - c` edges for `c` components.
   * \throws std::out_of_range if the total weight does not fit a `std::int64_t` (a partial sum need not).
   */
  [[nodiscard]] constexpr spanning_forest kruskal(const graph& g)
  {
    const std::vector<edge>&   edges {g.edges()};
    std::vector<std::uint32_t> order(edges.size(), 0);
    for (std::size_t i {0}; i < order.size(); ++i) {
      order[i] = detail::index(i);
    }
    std::ranges::sort(order, [&edges](std::uint32_t a, std::uint32_t b) {
                        return edges[a].weight != edges[b].weight ? edges[a].weight < edges[b].weight : a < b;
                      });
    union_find        sets(g.vertex_count());
    spanning_forest   forest;
    detail::exact_sum total;
    for (const std::uint32_t i : order) {
      if (sets.unite(edges[i].source, edges[i].target)) {
        forest.edges.push_back(i);
        total.add(edges[i].weight);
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

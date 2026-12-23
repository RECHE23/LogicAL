/*!
 * \file clique.hpp
 * \brief A maximum clique of an undirected graph: Bron–Kerbosch branch and bound with Tomita's pivot, over bitsets,
 *        one small search per vertex in degeneracy order, under a budget of search nodes.
 *
 *        Its one key idea: a clique whose earliest vertex in a degeneracy order is `v` lies within `v` and its later
 *        neighbours, at most the degeneracy in number; so each search runs over bitsets of that size, never of the
 *        whole graph, and a sparse graph of a million edges costs little. The branching keeps its frames in a vector.
 */
#ifndef LOGICAL_GRAPH_CLIQUE_HPP
#define LOGICAL_GRAPH_CLIQUE_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "../core/bitset.hpp"
#include "../core/stop.hpp"
#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A clique search's answer.
  struct clique_result
  {
    std::vector<std::uint32_t> clique;         //!< The largest clique found, its vertices increasing.
    bool                       optimal {true}; //!< Whether it is proved maximum (false when stopped or out of budget).
    std::uint64_t              nodes   {0};    //!< The number of search nodes spent.
  };

  namespace detail {

    //! \brief Per vertex, its distinct neighbours other than itself, increasing.
    constexpr std::vector<std::vector<std::uint32_t>> simple_adjacency(const graph& g)
    {
      std::vector<std::vector<std::uint32_t>> adjacency(g.vertex_count());
      for (std::size_t v {0}; v < g.vertex_count(); ++v) {
        auto& list {adjacency[v]};
        for (const std::uint32_t w : g.neighbors(index(v))) {
          if (w != v) {
            list.push_back(w);
          }
        }
        std::ranges::sort(list);
        list.erase(std::ranges::unique(list).begin(), list.end());
      }
      return adjacency;
    }

    //! \brief A degeneracy order: repeatedly the vertex of least remaining degree (bucket queue, `O(V + E)`).
    constexpr std::vector<std::uint32_t> degeneracy_order(const std::vector<std::vector<std::uint32_t>>& adjacency)
    {
      const std::size_t        n   {adjacency.size()};
      std::vector<std::size_t> degree(n, 0);
      std::size_t              top {0};
      for (std::size_t v {0}; v < n; ++v) {
        degree[v] = adjacency[v].size();
        top       = std::max(top, degree[v]);
      }
      // Vertices sorted by degree, with where each degree's bucket starts and where each vertex sits.
      std::vector<std::size_t> start(top + 2, 0);
      for (std::size_t v {0}; v < n; ++v) {
        ++start[degree[v] + 1];
      }
      for (std::size_t d {0}; d <= top; ++d) {
        start[d + 1] += start[d];
      }
      std::vector<std::uint32_t> sorted(n, 0);
      std::vector<std::size_t>   position(n, 0);
      {
        std::vector<std::size_t> fill(start.begin(), start.end() - 1);
        for (std::size_t v {0}; v < n; ++v) {
          position[v]         = fill[degree[v]]++;
          sorted[position[v]] = index(v);
        }
      }
      // Batagelj and Zaversnik: taking sorted[i] in turn, each neighbour of higher remaining degree drops one bucket,
      // swapped to its bucket's front, which then shrinks past it.
      for (std::size_t i {0}; i < n; ++i) {
        const std::uint32_t v {sorted[i]};
        for (const std::uint32_t w : adjacency[v]) {
          if (degree[w] > degree[v]) {
            const std::size_t   d     {degree[w]};
            const std::size_t   front {start[d]};
            const std::uint32_t u     {sorted[front]};
            std::swap(sorted[front], sorted[position[w]]);
            position[u] = position[w];
            position[w] = front;
            start[d]    = front + 1;
            --degree[w];
          }
        }
      }
      return sorted;
    }

    //! \brief One open node of the branch and bound: its candidates, and those it still branches on.
    struct clique_frame
    {
      dynamic_bitset candidates;
      dynamic_bitset branches;
      std::size_t    cursor {dynamic_bitset::npos};
    };
  } // namespace detail

  /*!
   * \brief A maximum clique, by branch and bound, within a budget of search nodes.
   *
   *        Self-loops and parallel edges are ignored. A graph with a vertex has a clique of at least one vertex.
   * \param g          The graph.
   * \param node_limit The most search nodes to open; the answer is the best found when it runs out.
   * \param stop       A pointer to an atomic<bool> stop flag, or nullptr if no flag; looked at every
   *                   `stop_poll_interval` nodes, the answer then being the best found.
   * \return The clique, whether it is proved maximum, and the nodes spent.
   */
  [[nodiscard]] constexpr clique_result maximum_clique(const graph&  g,
                                                       std::uint64_t node_limit = std::numeric_limits<std::uint64_t>::max(),
                                                       stop_flag     stop       = nullptr)
  {
    // Whether to stop before opening another node: out of budget, or asked to (looked at now and then).
    const auto halted = [&](const clique_result& r) {
                          return r.nodes >= node_limit || (r.nodes % stop_poll_interval == 0 && stop_requested(stop));
                        };
    const std::size_t                              n         {g.vertex_count()};
    const std::vector<std::vector<std::uint32_t>>  adjacency {detail::simple_adjacency(g)};
    const std::vector<std::uint32_t>               order     {detail::degeneracy_order(adjacency)};
    std::vector<std::size_t>                       rank(n, 0);
    for (std::size_t i {0}; i < n; ++i) {
      rank[order[i]] = i;
    }
    clique_result                     result;
    std::vector<std::uint32_t>        local(n, no_vertex);
    std::vector<std::uint32_t>        members;
    std::vector<dynamic_bitset>       around;
    std::vector<std::uint32_t>        chosen;
    std::vector<detail::clique_frame> frames;
    for (std::size_t i {0}; i < n && result.optimal; ++i) {
      const std::uint32_t v {order[i]};
      members.clear();
      for (const std::uint32_t w : adjacency[v]) {
        if (rank[w] > i) {
          members.push_back(w);
        }
      }
      if (members.size() + 1 <= result.clique.size()) {
        continue;
      }
      // The later neighbours of v, numbered locally, with their adjacency among themselves.
      const std::size_t k {members.size()};
      for (std::size_t a {0}; a < k; ++a) {
        local[members[a]] = detail::index(a);
      }
      around.assign(k, dynamic_bitset(k));
      for (std::size_t a {0}; a < k; ++a) {
        for (const std::uint32_t w : adjacency[members[a]]) {
          if (local[w] != no_vertex) {
            around[a].set(local[w]);
          }
        }
      }
      for (const std::uint32_t w : members) {
        local[w] = no_vertex;
      }
      chosen.assign(1, v);
      frames.clear();
      // Opens a node over `candidates`: records `chosen` if it is the best so far, then prepares to branch on the
      // candidates outside the neighbourhood of the pivot that sees most of them, unless the bound prunes it.
      const auto open = [&](dynamic_bitset candidates) {
                          ++result.nodes;
                          if (chosen.size() > result.clique.size()) {
                            result.clique = chosen;
                          }
                          const std::size_t size {candidates.count()};
                          if (size == 0 || chosen.size() + size <= result.clique.size()) {
                            return false;
                          }
                          std::size_t pivot {candidates.find_first()};
                          std::size_t best  {0};
                          for (std::size_t u {pivot}; u != dynamic_bitset::npos; u = candidates.find_next(u)) {
                            const std::size_t seen {(candidates & around[u]).count()};
                            if (seen > best) {
                              best  = seen;
                              pivot = u;
                            }
                          }
                          dynamic_bitset branches {candidates};
                          branches.subtract(around[pivot]);
                          frames.push_back({std::move(candidates), std::move(branches), dynamic_bitset::npos});
                          return true;
                        };
      if (halted(result)) {
        result.optimal = false;
        break;
      }
      open(dynamic_bitset(k, true));
      while (!frames.empty()) {
        detail::clique_frame& top {frames.back()};
        const std::size_t     u   {top.cursor == dynamic_bitset::npos ? top.branches.find_first()
                                                                    : top.branches.find_next(top.cursor)};
        if (u == dynamic_bitset::npos || chosen.size() + top.candidates.count() <= result.clique.size()) {
          frames.pop_back();
          chosen.pop_back();
          continue;
        }
        if (halted(result)) {
          result.optimal = false;
          break;
        }
        top.cursor = u;
        dynamic_bitset next {top.candidates & around[u]};
        top.candidates.reset(u);
        chosen.push_back(members[u]);
        if (!open(std::move(next))) {
          chosen.pop_back();
        }
      }
    }
    std::ranges::sort(result.clique);
    return result;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_CLIQUE_HPP

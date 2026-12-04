/*!
 * \file matching.hpp
 * \brief Maximum-cardinality matchings: Hopcroft–Karp for a bipartite graph given as left-to-right adjacency lists
 *        (the shape a constraint solver's `all_different` builds from its variables and values), and Edmonds'
 *        blossom algorithm for any undirected graph.
 *
 *        Its one key idea: a matching is a mate per vertex (`no_vertex` for a free one), so the answer is two plain
 *        arrays that a caller can check, store, or turn into a residual graph without converting anything. Both
 *        searches keep their augmenting paths in vectors rather than on the call stack.
 */
#ifndef LOGICAL_GRAPH_MATCHING_HPP
#define LOGICAL_GRAPH_MATCHING_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A matching between a left and a right vertex set.
  struct bipartite_matching
  {
    std::size_t                size {0};   //!< The number of matched pairs.
    std::vector<std::uint32_t> left_mate;  //!< Per left vertex, its right mate, or `no_vertex`.
    std::vector<std::uint32_t> right_mate; //!< Per right vertex, its left mate, or `no_vertex`.
  };

  /*!
   * \brief A maximum matching of a bipartite graph, by Hopcroft and Karp: `O(E √V)`.
   *
   *        Left vertex `u` may be matched to right vertex `v` when `v` appears in `adjacency[u]`; repetitions are
   *        allowed.
   *
   *        A warm start — typically the previous matching, after some pairs were forbidden — saves the search the
   *        work of finding its pairs again: each pair it holds that `adjacency` still allows, and whose right vertex
   *        no earlier left vertex of it took, starts matched; the others are dropped. The answer is maximum either way.
   * \param left_count  The number of left vertices.
   * \param right_count The number of right vertices.
   * \param adjacency   Per left vertex, the right vertices it may be matched to.
   * \param warm_start  Empty, or per left vertex a right mate to start from (or `no_vertex`).
   * \return The matching.
   * \throws std::length_error     if a side does not fit a `std::uint32_t` index.
   * \throws std::invalid_argument if `adjacency.size()` is not \p left_count, or \p warm_start is neither empty nor
   *                               of size \p left_count.
   * \throws std::out_of_range     if an entry of \p adjacency is not below \p right_count.
   */
  [[nodiscard]] constexpr bipartite_matching hopcroft_karp(std::size_t                                    left_count,
                                                           std::size_t                                    right_count,
                                                           const std::vector<std::vector<std::uint32_t>>& adjacency,
                                                           const std::vector<std::uint32_t>&              warm_start = {})
  {
    detail::check_count(left_count, "logical::graph::hopcroft_karp: too many left vertices");
    detail::check_count(right_count, "logical::graph::hopcroft_karp: too many right vertices");
    if (adjacency.size() != left_count) {
      throw std::invalid_argument("logical::graph::hopcroft_karp: one adjacency list per left vertex is needed");
    }
    if (!warm_start.empty() && warm_start.size() != left_count) {
      throw std::invalid_argument("logical::graph::hopcroft_karp: the warm start needs one mate per left vertex");
    }
    for (const auto& list : adjacency) {
      for (const std::uint32_t v : list) {
        if (v >= right_count) {
          throw std::out_of_range("logical::graph::hopcroft_karp: not a right vertex");
        }
      }
    }
    bipartite_matching m {.size       = 0,
                          .left_mate  = std::vector<std::uint32_t>(left_count, no_vertex),
                          .right_mate = std::vector<std::uint32_t>(right_count, no_vertex)};
    for (std::size_t u {0}; u < warm_start.size(); ++u) {
      const std::uint32_t v {warm_start[u]};
      if (v < right_count && m.right_mate[v] == no_vertex && std::ranges::find(adjacency[u], v) != adjacency[u].end()) {
        m.left_mate[u]  = v;
        m.right_mate[v] = detail::index(u);
        ++m.size;
      }
    }
    std::vector<std::uint32_t> layer(left_count, no_vertex);
    std::vector<std::uint32_t> queue;
    std::vector<std::size_t>   next(left_count, 0);
    std::vector<std::uint32_t> lefts;
    std::vector<std::uint32_t> rights;
    queue.reserve(left_count);
    while (true) {
      // Layers of alternating paths from every free left vertex; stop if none reaches a free right vertex.
      queue.clear();
      for (std::size_t u {0}; u < left_count; ++u) {
        layer[u] = m.left_mate[u] == no_vertex ? 0 : no_vertex;
        if (layer[u] == 0) {
          queue.push_back(detail::index(u));
        }
      }
      bool reachable {false};
      for (std::size_t front {0}; front < queue.size(); ++front) {
        const std::uint32_t u {queue[front]};
        for (const std::uint32_t v : adjacency[u]) {
          const std::uint32_t w {m.right_mate[v]};
          if (w == no_vertex) {
            reachable = true;
          }
          else if (layer[w] == no_vertex) {
            layer[w] = layer[u] + 1;
            queue.push_back(w);
          }
        }
      }
      if (!reachable) {
        return m;
      }
      // Vertex-disjoint augmenting paths along the layers, each search abandoning the vertices it exhausts.
      std::ranges::fill(next, 0);
      for (std::size_t root {0}; root < left_count; ++root) {
        if (m.left_mate[root] != no_vertex) {
          continue;
        }
        lefts.assign(1, detail::index(root));
        rights.clear();
        while (!lefts.empty()) {
          const std::uint32_t u {lefts.back()};
          if (next[u] == adjacency[u].size()) {
            layer[u] = no_vertex;
            lefts.pop_back();
            if (!rights.empty()) {
              rights.pop_back();
            }
            continue;
          }
          const std::uint32_t v {adjacency[u][next[u]++]};
          const std::uint32_t w {m.right_mate[v]};
          if (w == no_vertex) {
            rights.push_back(v);
            for (std::size_t k {0}; k < lefts.size(); ++k) {
              m.left_mate[lefts[k]]   = rights[k];
              m.right_mate[rights[k]] = lefts[k];
            }
            ++m.size;
            break;
          }
          if (layer[w] == layer[u] + 1) { // an exhausted or unlayered vertex holds no_vertex, never equal
            rights.push_back(v);
            lefts.push_back(w);
          }
        }
      }
    }
  }

  //! \brief A matching of an undirected graph.
  struct matching
  {
    std::size_t                size {0}; //!< The number of matched edges.
    std::vector<std::uint32_t> mate;     //!< Per vertex, its mate, or `no_vertex`.
  };

  /*!
   * \brief A maximum-cardinality matching of an undirected graph, by Edmonds' blossom algorithm: `O(V³)`.
   *
   *        Self-loops are ignored; weights are ignored.
   * \param g The graph.
   * \return The matching.
   */
  [[nodiscard]] constexpr matching maximum_matching(const graph& g)
  {
    const std::size_t          n {g.vertex_count()};
    matching                   m {.size = 0, .mate = std::vector<std::uint32_t>(n, no_vertex)};
    std::vector<std::uint32_t> parent(n, no_vertex);
    std::vector<std::uint32_t> base(n, 0);
    std::vector<bool>          used(n, false);
    std::vector<bool>          in_blossom(n, false);
    std::vector<bool>          on_path(n, false);
    std::vector<std::uint32_t> queue;
    queue.reserve(n);
    // A greedy matching first: most vertices are matched without a search.
    for (std::size_t v {0}; v < n; ++v) {
      if (m.mate[v] != no_vertex) {
        continue;
      }
      for (const std::uint32_t w : g.neighbors(detail::index(v))) {
        if (w != v && m.mate[w] == no_vertex) {
          m.mate[v] = w;
          m.mate[w] = detail::index(v);
          ++m.size;
          break;
        }
      }
    }
    const auto common_base = [&](std::uint32_t a, std::uint32_t b) {
                               on_path.assign(n, false);
                               while (true) {
                                 a          = base[a];
                                 on_path[a] = true;
                                 if (m.mate[a] == no_vertex) {
                                   break;
                                 }
                                 a = parent[m.mate[a]];
                               }
                               while (true) {
                                 b = base[b];
                                 if (on_path[b]) {
                                   return b;
                                 }
                                 b = parent[m.mate[b]];
                               }
                             };
    const auto mark_path = [&](std::uint32_t v, std::uint32_t b, std::uint32_t child) {
                             while (base[v] != b) {
                               in_blossom[base[v]]         = true;
                               in_blossom[base[m.mate[v]]] = true;
                               parent[v]                   = child;
                               child                       = m.mate[v];
                               v                           = parent[m.mate[v]];
                             }
                           };
    // The free end of an augmenting path from `root`, or no_vertex; the path runs back through `parent` and `mate`.
    const auto find_path = [&](std::uint32_t root) {
                             used.assign(n, false);
                             std::ranges::fill(parent, no_vertex);
                             for (std::size_t i {0}; i < n; ++i) {
                               base[i] = detail::index(i);
                             }
                             used[root] = true;
                             queue.assign(1, root);
                             for (std::size_t front {0}; front < queue.size(); ++front) {
                               const std::uint32_t v {queue[front]};
                               for (const std::uint32_t to : g.neighbors(v)) {
                                 if (base[v] == base[to] || m.mate[v] == to) {
                                   continue;
                                 }
                                 // Both ends even: an odd cycle, contracted. (The root needs no test of its own: its neighbours become odd
                                 // first, and one turns even only inside a blossom based at the root, which the test above skips.)
                                 if (m.mate[to] != no_vertex && parent[m.mate[to]] != no_vertex) {
                                   const std::uint32_t joint {common_base(v, to)};
                                   in_blossom.assign(n, false);
                                   mark_path(v, joint, to);
                                   mark_path(to, joint, v);
                                   for (std::size_t i {0}; i < n; ++i) {
                                     if (in_blossom[base[i]]) {
                                       base[i] = joint;
                                       if (!used[i]) {
                                         used[i] = true;
                                         queue.push_back(detail::index(i));
                                       }
                                     }
                                   }
                                 }
                                 else if (parent[to] == no_vertex) {
                                   parent[to] = v;
                                   if (m.mate[to] == no_vertex) {
                                     return to;
                                   }
                                   used[m.mate[to]] = true;
                                   queue.push_back(m.mate[to]);
                                 }
                               }
                             }
                             return no_vertex;
                           };
    for (std::size_t root {0}; root < n; ++root) {
      if (m.mate[root] != no_vertex) {
        continue;
      }
      std::uint32_t v {find_path(detail::index(root))};
      if (v != no_vertex) {
        ++m.size;
      }
      while (v != no_vertex) {
        const std::uint32_t pv    {parent[v]};
        const std::uint32_t after {m.mate[pv]};
        m.mate[v]  = pv;
        m.mate[pv] = v;
        v          = after;
      }
    }
    return m;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_MATCHING_HPP

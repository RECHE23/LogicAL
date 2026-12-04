/*!
 * \file euler.hpp
 * \brief Euler paths and circuits — walks that use every edge exactly once — by Hierholzer's algorithm, for directed
 *        and undirected graphs.
 *
 *        Its one key idea: the degree conditions say where a walk must start, and Hierholzer's splicing, run with an
 *        explicit stack, either uses every edge or proves (by leaving some unused) that the edges do not all lie in
 *        one connected piece. The walk names its edges by index, so parallel edges and self-loops are told apart.
 */
#ifndef LOGICAL_GRAPH_EULER_HPP
#define LOGICAL_GRAPH_EULER_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A walk: `vertices[k]` and `vertices[k + 1]` are the ends of edge `edges[k]`.
  struct euler_walk
  {
    std::vector<std::uint32_t> vertices; //!< The vertices visited, one more than the edges (none if no edge).
    std::vector<std::uint32_t> edges;    //!< The indices of the edges, in the order used, each exactly once.
  };

  namespace detail {

    //! \brief Hierholzer's walk from \p start; nothing if it leaves an edge unused.
    template <bool Directed>
    constexpr std::optional<euler_walk> hierholzer(const basic_graph<Directed>& g,
                                                   std::uint32_t                start)
    {
      const std::size_t                                    m {g.edge_count()};
      std::vector<bool>                                    used(m, false);
      std::vector<std::size_t>                             position(g.vertex_count(), 0);
      std::vector<std::pair<std::uint32_t, std::uint32_t>> stack; // vertex, the edge that reached it
      euler_walk                                           walk;
      stack.emplace_back(start, no_vertex);
      while (!stack.empty()) {
        const std::uint32_t v    {stack.back().first};
        const auto          next {g.neighbors(v)};
        const auto          ids  {g.arc_edges(v)};
        std::size_t&        k    {position[v]};
        while (k < next.size() && used[ids[k]]) {
          ++k;
        }
        if (k < next.size()) {
          used[ids[k]] = true;
          stack.emplace_back(next[k], ids[k]);
          ++k;
          continue;
        }
        walk.vertices.push_back(v);
        if (stack.back().second != no_vertex) {
          walk.edges.push_back(stack.back().second);
        }
        stack.pop_back();
      }
      if (walk.edges.size() != m) {
        return std::nullopt;
      }
      std::ranges::reverse(walk.vertices);
      std::ranges::reverse(walk.edges);
      return walk;
    }

    //! \brief The vertex an Euler walk must start from (a circuit's: the first vertex with an edge), or `no_vertex`
    //!        when the degrees forbid one; \p circuit refuses the degrees of a path that is not closed.
    template <bool Directed>
    constexpr std::uint32_t euler_start(const basic_graph<Directed>& g,
                                        bool                         circuit)
    {
      const std::size_t                n {g.vertex_count()};
      std::vector<std::int64_t>        balance(n, 0); // out minus in, or the degree's parity
      for (const edge& e : g.edges()) {
        ++balance[e.source];
        if constexpr (Directed) {
          --balance[e.target];
        }
        else {
          ++balance[e.target];
        }
      }
      std::uint32_t first {no_vertex};
      std::uint32_t start {no_vertex};
      std::size_t   odd   {0};
      for (std::size_t v {0}; v < n; ++v) {
        if (first == no_vertex && g.degree(index(v)) > 0) {
          first = index(v);
        }
        const std::int64_t b {balance[v]};
        if constexpr (Directed) {
          if (b == 0) {
            continue;
          }
          if (b == 1 && start == no_vertex) {
            start = index(v);
          }
          else if (b != -1) {
            return no_vertex;
          }
          ++odd;
        }
        else {
          if (b % 2 == 0) {
            continue;
          }
          start = start == no_vertex ? index(v) : start;
          ++odd;
        }
      }
      if (odd == 0) {
        return first;
      }
      if (circuit) {
        return no_vertex;
      }
      if constexpr (!Directed) {
        // A digraph that passed the loop has one vertex with one more arc out and one with one more in; a graph may
        // have any even number of odd vertices.
        if (odd != 2) {
          return no_vertex;
        }
      }
      return start;
    }
  } // namespace detail

  /*!
   * \brief An Euler circuit: a closed walk using every edge exactly once, starting at the smallest vertex with an
   *        edge.
   *
   *        One exists when every vertex has even degree (undirected) or equal in- and out-degree (directed), and the
   *        edges all lie in one connected component; isolated vertices do not matter.
   * \param g The graph.
   * \return The circuit (an empty walk if \p g has no edge), or `std::nullopt`.
   */
  template <bool Directed>
  [[nodiscard]] constexpr std::optional<euler_walk> eulerian_circuit(const basic_graph<Directed>& g)
  {
    if (g.edge_count() == 0) {
      return euler_walk {};
    }
    const std::uint32_t start {detail::euler_start(g, true)};
    if (start == no_vertex) {
      return std::nullopt;
    }
    return detail::hierholzer(g, start);
  }

  /*!
   * \brief An Euler path: a walk using every edge exactly once; a circuit when one exists, otherwise a walk from the
   *        smallest odd-degree vertex (undirected) or the vertex with one more arc out than in (directed).
   * \param g The graph.
   * \return The walk (an empty walk if \p g has no edge), or `std::nullopt`.
   */
  template <bool Directed>
  [[nodiscard]] constexpr std::optional<euler_walk> eulerian_path(const basic_graph<Directed>& g)
  {
    if (g.edge_count() == 0) {
      return euler_walk {};
    }
    const std::uint32_t start {detail::euler_start(g, false)};
    if (start == no_vertex) {
      return std::nullopt;
    }
    return detail::hierholzer(g, start);
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_EULER_HPP

/*!
 * \file connectivity.hpp
 * \brief The weak points of an undirected graph's connectivity: its articulation points (vertices whose removal
 *        disconnects their component) and its bridges (edges whose removal does), by Tarjan's low-link numbers.
 *
 *        Its one key idea: the depth-first walk refuses to return along the very edge it came by — named by its index,
 *        not by the vertex it leads to — so one of two parallel edges is never a bridge, and the walk keeps one frame
 *        per open vertex in a vector rather than on the call stack.
 */
#ifndef LOGICAL_GRAPH_CONNECTIVITY_HPP
#define LOGICAL_GRAPH_CONNECTIVITY_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief The articulation points and the bridges of an undirected graph.
  struct cut_structure
  {
    std::vector<std::uint32_t> articulation_points; //!< The cut vertices, increasing.
    std::vector<std::uint32_t> bridges;             //!< The indices of the bridges, increasing.
  };

  /*!
   * \brief The articulation points and the bridges of an undirected graph, in one depth-first walk.
   *
   *        A self-loop is never a bridge, nor is an edge with a parallel twin.
   * \param g The graph.
   * \return Both sets.
   */
  [[nodiscard]] constexpr cut_structure articulation_points_and_bridges(const graph& g)
  {
    struct frame
    {
      std::uint32_t vertex;
      std::uint32_t via; // the edge the walk came by, or no_vertex at a root
      std::size_t   position;
    };
    const std::size_t          n {g.vertex_count()};
    std::vector<std::uint32_t> discovered(n, no_vertex);
    std::vector<std::uint32_t> low(n, 0);
    std::vector<bool>          is_cut(n, false);
    std::vector<frame>         frames;
    cut_structure              result;
    std::uint32_t              clock {0};
    for (std::size_t root {0}; root < n; ++root) {
      if (discovered[root] != no_vertex) {
        continue;
      }
      std::size_t root_children {0};
      discovered[root] = clock;
      low[root]        = clock;
      ++clock;
      frames.push_back({detail::index(root), no_vertex, 0});
      while (true) { // ends when the root's frame closes
        const frame top  {frames.back()};
        const auto  next {g.neighbors(top.vertex)};
        if (top.position < next.size()) {
          ++frames.back().position;
          const std::uint32_t w  {next[top.position]};
          const std::uint32_t id {g.arc_edges(top.vertex)[top.position]};
          if (id == top.via) {
            continue;
          }
          if (discovered[w] == no_vertex) {
            discovered[w] = clock;
            low[w]        = clock;
            ++clock;
            frames.push_back({w, id, 0});
            root_children += top.vertex == root ? 1U : 0U;
          }
          else {
            low[top.vertex] = std::min(low[top.vertex], discovered[w]);
          }
          continue;
        }
        frames.pop_back();
        if (frames.empty()) {
          break;
        }
        const std::uint32_t parent {frames.back().vertex};
        low[parent] = std::min(low[parent], low[top.vertex]);
        if (low[top.vertex] > discovered[parent]) {
          result.bridges.push_back(top.via);
        }
        if (parent != root && low[top.vertex] >= discovered[parent]) {
          is_cut[parent] = true;
        }
      }
      if (root_children >= 2) {
        is_cut[root] = true;
      }
    }
    for (std::size_t v {0}; v < n; ++v) {
      if (is_cut[v]) {
        result.articulation_points.push_back(detail::index(v));
      }
    }
    std::ranges::sort(result.bridges);
    return result;
  }

  /*!
   * \brief The articulation points of an undirected graph.
   * \param g The graph.
   * \return The cut vertices, increasing.
   */
  [[nodiscard]] constexpr std::vector<std::uint32_t> articulation_points(const graph& g)
  {
    return articulation_points_and_bridges(g).articulation_points;
  }

  /*!
   * \brief The bridges of an undirected graph.
   * \param g The graph.
   * \return The indices of the bridges, increasing.
   */
  [[nodiscard]] constexpr std::vector<std::uint32_t> bridges(const graph& g)
  {
    return articulation_points_and_bridges(g).bridges;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_CONNECTIVITY_HPP

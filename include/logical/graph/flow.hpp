/*!
 * \file flow.hpp
 * \brief Maximum flow and minimum cut between two vertices, by Dinic's algorithm: breadth-first levels, then blocking
 *        flows along level-increasing arcs with a current-arc pointer per vertex.
 *
 *        Its one key idea: edge `i` becomes the residual arcs `2i` (forward) and `2i + 1` (backward), so an arc's
 *        reverse is `a ^ 1`; what is stored is the flow on each edge, and an arc's residual capacity is derived from
 *        it, capped at `INT64_MAX` (an undirected edge of capacity `c` carrying `-c` could take `2c` more, which need
 *        not fit, and no augmentation can use more than `INT64_MAX` anyway). The vertices still reachable in the
 *        residual graph at the end are the source side of a minimum cut. The augmenting walk keeps its path in a
 *        vector, not on the call stack.
 */
#ifndef LOGICAL_GRAPH_FLOW_HPP
#define LOGICAL_GRAPH_FLOW_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A maximum flow and a minimum cut that proves it.
  struct flow_result
  {
    std::int64_t               value {0};   //!< The flow's value: what leaves the source, net.
    std::vector<std::int64_t>  flow;        //!< Per edge, the flow on it from `source` to `target` (negative on an
                                            //!< undirected edge that carries flow the other way).
    std::vector<std::uint32_t> source_side; //!< The vertices on the source side of a minimum cut, increasing.
    std::vector<std::uint32_t> cut;         //!< The indices of the edges that cross it from the source side, increasing;
                                            //!< their capacities sum to `value`.
  };

  /*!
   * \brief A maximum flow from \p source to \p sink and a minimum cut, by Dinic's algorithm.
   *
   *        A digraph's edge carries flow from its source to its target only; an undirected edge carries it either
   *        way, up to its capacity. Parallel edges add their capacities; self-loops carry nothing.
   * \param g      The graph; its weights are the capacities.
   * \param source The source.
   * \param sink   The sink.
   * \return The flow and the cut.
   * \throws std::out_of_range     if \p source or \p sink is not a vertex, or the maximum flow's value exceeds
   *                               `INT64_MAX`.
   * \throws std::invalid_argument if \p source equals \p sink, or a capacity is negative.
   * \throws std::length_error     if the graph has `2^31` edges or more (twice that many residual arcs).
   */
  template <bool Directed>
  [[nodiscard]] constexpr flow_result max_flow(const basic_graph<Directed>& g,
                                               std::uint32_t                source,
                                               std::uint32_t                sink)
  {
    g.check_vertex(source);
    g.check_vertex(sink);
    if (source == sink) {
      throw std::invalid_argument("logical::graph::max_flow: the source is the sink");
    }
    const std::vector<edge>& edges     {g.edges()};
    const std::size_t        n         {g.vertex_count()};
    const std::size_t        arcs      {2 * edges.size()};
    detail::check_count(arcs, "logical::graph::max_flow: too many edges for their residual arcs");
    constexpr std::int64_t     ceiling {std::numeric_limits<std::int64_t>::max()};
    std::vector<std::uint32_t> head(arcs, 0);
    std::vector<std::int64_t>  carried(edges.size(), 0); // per edge, the flow from its source to its target
    std::vector<std::size_t>   offsets(n + 1, 0);
    for (std::size_t i {0}; i < edges.size(); ++i) {
      const edge& e {edges[i]};
      if (e.weight < 0) {
        throw std::invalid_argument("logical::graph::max_flow: a capacity is negative");
      }
      head[2 * i]       = e.target;
      head[(2 * i) + 1] = e.source;
      ++offsets[e.source + 1];
      ++offsets[e.target + 1];
    }
    for (std::size_t v {0}; v < n; ++v) {
      offsets[v + 1] += offsets[v];
    }
    std::vector<std::uint32_t> out(arcs, 0); // the arcs leaving each vertex, grouped by vertex
    {
      std::vector<std::size_t> cursor(offsets.begin(), offsets.end() - 1);
      for (std::size_t a {0}; a < arcs; ++a) {
        out[cursor[head[a ^ 1U]]++] = detail::index(a);
      }
    }
    // Arc 2i may carry c - f more, arc 2i + 1 may carry f back (and, undirected, c more the other way): capped.
    const auto residual = [&](std::uint32_t a) {
                            const std::int64_t c {edges[a / 2].weight};
                            const std::int64_t f {carried[a / 2]};
                            if ((a & 1U) == 0) {
                              return f < 0 && c > ceiling + f ? ceiling : c - f;
                            }
                            if constexpr (Directed) {
                              return f;
                            }
                            else {
                              return f > 0 && c > ceiling - f ? ceiling : c + f;
                            }
                          };
    flow_result                result;
    std::vector<std::uint32_t> level(n, no_vertex);
    std::vector<std::uint32_t> queue;
    std::vector<std::size_t>   current(n, 0);
    std::vector<std::uint32_t> path;
    queue.reserve(n);
    const auto build_levels = [&]() {
                                std::ranges::fill(level, no_vertex);
                                queue.clear();
                                level[source] = 0;
                                queue.push_back(source);
                                for (std::size_t front {0}; front < queue.size(); ++front) {
                                  const std::uint32_t u {queue[front]};
                                  for (std::size_t k {offsets[u]}; k < offsets[u + 1]; ++k) {
                                    const std::uint32_t a {out[k]};
                                    if (residual(a) > 0 && level[head[a]] == no_vertex) {
                                      level[head[a]] = level[u] + 1;
                                      queue.push_back(head[a]);
                                    }
                                  }
                                }
                                return level[sink] != no_vertex;
                              };
    while (build_levels()) {
      std::ranges::copy(offsets.begin(), offsets.end() - 1, current.begin());
      std::uint32_t v {source};
      path.clear();
      while (true) {
        if (v == sink) {
          std::int64_t bottleneck {residual(path.front())};
          for (const std::uint32_t a : path) {
            bottleneck = std::min(bottleneck, residual(a));
          }
          // The flow's value grows with each augmentation, so it overflows only if the maximum does not fit.
          result.value = detail::checked_add(result.value, bottleneck,
                                             "logical::graph::max_flow: the flow's value exceeds std::int64_t");
          std::size_t first_saturated {path.size()};
          for (std::size_t k {0}; k < path.size(); ++k) {
            const std::uint32_t a {path[k]};
            carried[a / 2] += (a & 1U) == 0 ? bottleneck : -bottleneck; // stays within [-c, c]
            if (residual(a) == 0 && first_saturated == path.size()) {
              first_saturated = k;
            }
          }
          path.resize(first_saturated);
          v = path.empty() ? source : head[path.back()];
          continue;
        }
        bool advanced {false};
        for (; current[v] < offsets[v + 1]; ++current[v]) {
          const std::uint32_t a {out[current[v]]};
          if (residual(a) > 0 && level[head[a]] == level[v] + 1) {
            path.push_back(a);
            v        = head[a];
            advanced = true;
            break;
          }
        }
        if (advanced) {
          continue;
        }
        level[v] = no_vertex; // a dead end in this phase
        if (path.empty()) {
          break;
        }
        v = head[path.back() ^ 1U];
        path.pop_back();
        ++current[v];
      }
    }
    // The last search reached exactly the source side of a minimum cut.
    for (std::size_t v {0}; v < n; ++v) {
      if (level[v] != no_vertex) {
        result.source_side.push_back(detail::index(v));
      }
    }
    result.flow.resize(edges.size());
    for (std::size_t i {0}; i < edges.size(); ++i) {
      const edge& e        {edges[i]};
      result.flow[i] = carried[i];
      const bool from_side {level[e.source] != no_vertex};
      bool       crosses   {from_side != (level[e.target] != no_vertex)};
      if constexpr (Directed) {
        crosses = crosses && from_side; // an arc into the source side carries nothing and does not count
      }
      if (crosses) {
        result.cut.push_back(detail::index(i));
      }
    }
    return result;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_FLOW_HPP

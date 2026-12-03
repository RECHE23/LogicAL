/*!
 * \file shortest_paths.hpp
 * \brief Shortest paths: by arc count (breadth-first), with non-negative weights (Dijkstra), with any weights from
 *        one source (Bellman–Ford, which returns a negative cycle when one is reachable), and between every pair of a
 *        small graph (Floyd–Warshall); and the paths themselves, read back from the predecessors.
 *
 *        Its one key idea: every answer is a distance per vertex and a predecessor per vertex, so one function reads
 *        any path back, and a distance past the range of `std::int64_t` is an exception rather than a wrapped
 *        number.
 */
#ifndef LOGICAL_GRAPH_SHORTEST_PATHS_HPP
#define LOGICAL_GRAPH_SHORTEST_PATHS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include "basic_graph.hpp"
#include "traversal.hpp"

namespace logical::graph {

  //! \brief The shortest paths from one source.
  struct shortest_paths
  {
    std::vector<std::int64_t>  distance; //!< Per vertex, the length of a shortest path, or `unreachable`.
    std::vector<std::uint32_t> parent;   //!< Per vertex, its predecessor on such a path, or `no_vertex`.
  };

  /*!
   * \brief The path the predecessors of \p paths lead along, from the source to \p target.
   * \param paths  Shortest paths, as one of this header's functions returns them.
   * \param target The last vertex.
   * \return The vertices from the source to \p target; empty if \p target is unreachable.
   * \throws std::out_of_range     if \p target is not a vertex.
   * \throws std::invalid_argument if the predecessors run in a cycle (a negative cycle's).
   */
  [[nodiscard]] constexpr std::vector<std::uint32_t> path_to(const shortest_paths& paths, std::uint32_t target)
  {
    if (target >= paths.distance.size()) {
      throw std::out_of_range("logical::graph::path_to: not a vertex of the graph");
    }
    std::vector<std::uint32_t> path;
    if (paths.distance[target] == unreachable) {
      return path;
    }
    for (std::uint32_t v {target}; v != no_vertex; v = paths.parent[v]) {
      if (path.size() == paths.distance.size()) {
        throw std::invalid_argument("logical::graph::path_to: the predecessors form a cycle");
      }
      path.push_back(v);
    }
    std::ranges::reverse(path);
    return path;
  }

  /*!
   * \brief Shortest paths from \p source counted in arcs, weights ignored (breadth-first search).
   * \param g      The graph.
   * \param source The source.
   * \return The distances and a shortest-path tree.
   * \throws std::out_of_range if \p source is not a vertex.
   */
  template <bool Directed>
  [[nodiscard]] constexpr shortest_paths unweighted_shortest_paths(const basic_graph<Directed>& g, std::uint32_t source)
  {
    traversal walk {bfs(g, source)};
    return {.distance = std::move(walk.distance), .parent = std::move(walk.parent)};
  }

  /*!
   * \brief Shortest paths from \p source with non-negative weights, by Dijkstra's algorithm over a binary heap.
   * \param g      The graph; its weights are the lengths.
   * \param source The source.
   * \return The distances and a shortest-path tree.
   * \throws std::out_of_range     if \p source is not a vertex, or a distance exceeds `std::int64_t`.
   * \throws std::invalid_argument if some weight is negative.
   */
  template <bool Directed>
  [[nodiscard]] constexpr shortest_paths dijkstra(const basic_graph<Directed>& g, std::uint32_t source)
  {
    g.check_vertex(source);
    for (const edge& e : g.edges()) {
      if (e.weight < 0) {
        throw std::invalid_argument("logical::graph::dijkstra: a weight is negative");
      }
    }
    const std::size_t n {g.vertex_count()};
    shortest_paths    paths {.distance = std::vector<std::int64_t>(n, unreachable),
                           .parent   = std::vector<std::uint32_t>(n, no_vertex)};
    using entry = std::pair<std::int64_t, std::uint32_t>;
    std::vector<entry> heap;
    const auto         later = [](const entry& a, const entry& b) { return a > b; };
    paths.distance[source]   = 0;
    heap.emplace_back(0, source);
    while (!heap.empty()) {
      std::ranges::pop_heap(heap, later);
      const auto [d, u] = heap.back();
      heap.pop_back();
      if (d != paths.distance[u]) {
        continue;
      }
      const auto next {g.neighbors(u)};
      const auto weights {g.arc_weights(u)};
      for (std::size_t k {0}; k < next.size(); ++k) {
        const std::int64_t candidate {detail::checked_add(d, weights[k], "logical::graph::dijkstra: a distance "
                                                                         "exceeds std::int64_t")};
        const std::uint32_t w {next[k]};
        if (candidate < paths.distance[w]) {
          paths.distance[w] = candidate;
          paths.parent[w]   = u;
          heap.emplace_back(candidate, w);
          std::ranges::push_heap(heap, later);
        }
      }
    }
    return paths;
  }

  //! \brief Bellman–Ford's answer: shortest paths, or a negative cycle reachable from the source.
  struct bellman_ford_result
  {
    shortest_paths             paths;                  //!< The shortest paths; meaningless if `negative_cycle`.
    bool                       negative_cycle {false}; //!< Whether a cycle of negative length is reachable.
    std::vector<std::uint32_t> cycle; //!< If so, its vertices in the order of its arcs (the last joined to the first).
  };

  /*!
   * \brief Shortest paths from \p source with weights of any sign, by Bellman–Ford with early exit; when a negative
   *        cycle is reachable from \p source, that cycle.
   *
   *        An undirected edge of negative weight is a negative cycle of two arcs.
   * \param g      The graph; its weights are the lengths.
   * \param source The source.
   * \return The paths, or the cycle.
   * \throws std::out_of_range if \p source is not a vertex, or a distance exceeds `std::int64_t`.
   */
  template <bool Directed>
  [[nodiscard]] constexpr bellman_ford_result bellman_ford(const basic_graph<Directed>& g, std::uint32_t source)
  {
    g.check_vertex(source);
    const std::size_t   n {g.vertex_count()};
    bellman_ford_result result {.paths          = {.distance = std::vector<std::int64_t>(n, unreachable),
                                                       .parent   = std::vector<std::uint32_t>(n, no_vertex)},
                                .negative_cycle = false,
                                .cycle          = {}};
    std::vector<std::int64_t>&  distance {result.paths.distance};
    std::vector<std::uint32_t>& parent {result.paths.parent};
    distance[source] = 0;
    std::uint32_t last_relaxed {no_vertex};
    for (std::size_t round {0}; round < n; ++round) {
      last_relaxed = no_vertex;
      for (std::size_t u {0}; u < n; ++u) {
        if (distance[u] == unreachable) {
          continue;
        }
        const auto next {g.neighbors(detail::index(u))};
        const auto weights {g.arc_weights(detail::index(u))};
        for (std::size_t k {0}; k < next.size(); ++k) {
          const std::int64_t candidate {detail::checked_add(distance[u], weights[k], "logical::graph::bellman_ford: "
                                                                                     "a distance exceeds std::int64_t")};
          if (candidate < distance[next[k]]) {
            distance[next[k]] = candidate;
            parent[next[k]]   = detail::index(u);
            last_relaxed      = next[k];
          }
        }
      }
      if (last_relaxed == no_vertex) {
        return result;
      }
    }
    // An arc still relaxed in round n: the predecessors hold a cycle, and n steps back from that arc's head are on it.
    std::uint32_t on_cycle {last_relaxed};
    for (std::size_t step {0}; step < n; ++step) {
      on_cycle = parent[on_cycle];
    }
    result.negative_cycle = true;
    result.cycle.push_back(on_cycle);
    for (std::uint32_t v {parent[on_cycle]}; v != on_cycle; v = parent[v]) {
      result.cycle.push_back(v);
    }
    std::ranges::reverse(result.cycle);
    return result;
  }

  //! \brief The shortest distances between every pair of vertices, with what is needed to read the paths back.
  struct distance_matrix
  {
    std::size_t                vertex_count {0};       //!< The number of vertices, `n`.
    std::vector<std::int64_t>  distance;               //!< Row-major `n × n`: `distance[i n + j]`, or `unreachable`.
    std::vector<std::uint32_t> next;                   //!< Row-major `n × n`: the vertex after `i` on a shortest path
                                                       //!< to `j`, or `no_vertex`.
    bool                       negative_cycle {false}; //!< Whether some cycle has negative length; if so, the
                                                       //!< distances are meaningless.

    /*!
     * \brief The distance from \p i to \p j, or `unreachable`.
     * \throws std::out_of_range if \p i or \p j is not a vertex.
     */
    [[nodiscard]] constexpr std::int64_t at(std::uint32_t i, std::uint32_t j) const
    {
      check(i, j);
      return distance[(i * vertex_count) + j];
    }

    /*!
     * \brief The vertices of a shortest path from \p i to \p j; `{i}` if `i == j`, empty if \p j is unreachable.
     * \throws std::out_of_range     if \p i or \p j is not a vertex.
     * \throws std::invalid_argument if the graph has a negative cycle.
     */
    [[nodiscard]] constexpr std::vector<std::uint32_t> path(std::uint32_t i, std::uint32_t j) const
    {
      check(i, j);
      if (negative_cycle) {
        throw std::invalid_argument("logical::graph::distance_matrix::path: the graph has a negative cycle");
      }
      std::vector<std::uint32_t> vertices;
      if (distance[(i * vertex_count) + j] == unreachable) {
        return vertices;
      }
      vertices.push_back(i);
      for (std::uint32_t v {i}; v != j; v = next[(v * vertex_count) + j]) {
        vertices.push_back(next[(v * vertex_count) + j]);
      }
      return vertices;
    }

  private:
    constexpr void check(std::uint32_t i, std::uint32_t j) const
    {
      if (i >= vertex_count || j >= vertex_count) {
        throw std::out_of_range("logical::graph::distance_matrix: not a vertex of the graph");
      }
    }
  };

  /*!
   * \brief The shortest distances between every pair of vertices, by Floyd–Warshall: `O(n³)` time and `O(n²)`
   *        memory, for small dense graphs.
   *
   *        The search stops as soon as a negative cycle shows on the diagonal, and reports it.
   * \param g The graph; its weights are the lengths, of any sign.
   * \return The matrix of distances and successors.
   * \throws std::out_of_range if a distance exceeds `std::int64_t`.
   */
  template <bool Directed>
  [[nodiscard]] constexpr distance_matrix floyd_warshall(const basic_graph<Directed>& g)
  {
    const std::size_t n {g.vertex_count()};
    distance_matrix m {.vertex_count   = n,
                       .distance       = std::vector<std::int64_t>(n * n, unreachable),
                       .next           = std::vector<std::uint32_t>(n * n, no_vertex),
                       .negative_cycle = false};
    for (std::size_t i {0}; i < n; ++i) {
      m.distance[(i * n) + i] = 0;
      m.next[(i * n) + i]     = detail::index(i);
    }
    for (std::size_t u {0}; u < n; ++u) {
      const auto next {g.neighbors(detail::index(u))};
      const auto weights {g.arc_weights(detail::index(u))};
      for (std::size_t k {0}; k < next.size(); ++k) {
        const std::size_t slot {(u * n) + next[k]};
        if (weights[k] < m.distance[slot]) {
          m.distance[slot] = weights[k];
          m.next[slot]     = next[k];
        }
      }
    }
    for (std::size_t k {0}; k < n; ++k) {
      for (std::size_t i {0}; i < n; ++i) {
        const std::int64_t to_k {m.distance[(i * n) + k]};
        if (to_k == unreachable) {
          continue;
        }
        for (std::size_t j {0}; j < n; ++j) {
          const std::int64_t from_k {m.distance[(k * n) + j]};
          if (from_k == unreachable) {
            continue;
          }
          const std::int64_t through {detail::checked_add(to_k, from_k, "logical::graph::floyd_warshall: a distance "
                                                                        "exceeds std::int64_t")};
          if (through < m.distance[(i * n) + j]) {
            m.distance[(i * n) + j] = through;
            m.next[(i * n) + j]     = m.next[(i * n) + k];
          }
        }
      }
      for (std::size_t i {0}; i < n; ++i) {
        if (m.distance[(i * n) + i] < 0) {
          m.negative_cycle = true;
          return m;
        }
      }
    }
    return m;
  }

} // namespace logical::graph

#endif // LOGICAL_GRAPH_SHORTEST_PATHS_HPP

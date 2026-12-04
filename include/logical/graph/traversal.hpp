/*!
 * \file traversal.hpp
 * \brief Walking a graph: breadth-first and depth-first orders, connected and strongly connected components,
 *        topological order, and the two-colouring of a bipartite graph or an odd cycle proving there is none.
 *
 *        Its one key idea: every walk keeps its own stack or queue in a `std::vector` — the depth-first walks hold one
 *        frame per open vertex with the position of its next arc — so a path of a million vertices costs memory, not
 *        the call stack, and the same code runs during compilation.
 */
#ifndef LOGICAL_GRAPH_TRAVERSAL_HPP
#define LOGICAL_GRAPH_TRAVERSAL_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "basic_graph.hpp"
#include "union_find.hpp"

namespace logical::graph {

  //! \brief A breadth-first walk from one source.
  struct traversal
  {
    std::vector<std::uint32_t> order;    //!< The vertices reached, in the order they were discovered.
    std::vector<std::int64_t>  distance; //!< Per vertex, the number of arcs from the source, or `unreachable`.
    std::vector<std::uint32_t> parent;   //!< Per vertex, its predecessor in the walk's tree, or `no_vertex`.
  };

  /*!
   * \brief Breadth-first search from \p source: the order of discovery, the distances in arcs and the tree.
   *
   *        Arcs are followed in the order `neighbors` lists them.
   * \param g      The graph.
   * \param source The first vertex.
   * \return The walk; `parent[source]` is `no_vertex`.
   * \throws std::out_of_range if \p source is not a vertex.
   */
  template <bool Directed>
  [[nodiscard]] constexpr traversal bfs(const basic_graph<Directed>& g,
                                        std::uint32_t                source)
  {
    g.check_vertex(source);
    const std::size_t n    {g.vertex_count()};
    traversal         walk {.order    = {},
                            .distance = std::vector<std::int64_t>(n, unreachable),
                            .parent   = std::vector<std::uint32_t>(n, no_vertex)};
    walk.order.reserve(n);
    walk.order.push_back(source);
    walk.distance[source] = 0;
    for (std::size_t head {0}; head < walk.order.size(); ++head) {
      const std::uint32_t u {walk.order[head]};
      for (const std::uint32_t w : g.neighbors(u)) {
        if (walk.distance[w] == unreachable) {
          walk.distance[w] = walk.distance[u] + 1;
          walk.parent[w]   = u;
          walk.order.push_back(w);
        }
      }
    }
    return walk;
  }

  namespace detail {

    //! \brief Appends to \p order the depth-first preorder from \p root over the vertices not yet \p seen.
    template <bool Directed>
    constexpr void dfs_from(const basic_graph<Directed>&                        g,
                            std::uint32_t                                       root,
                            std::vector<bool>&                                  seen,
                            std::vector<std::uint32_t>&                         order,
                            std::vector<std::pair<std::uint32_t, std::size_t>>& frames)
    {
      seen[root] = true;
      order.push_back(root);
      frames.emplace_back(root, 0);
      while (!frames.empty()) {
        const std::uint32_t v        {frames.back().first};
        const auto          next     {g.neighbors(v)};
        std::size_t&        position {frames.back().second};
        while (position < next.size() && seen[next[position]]) {
          ++position;
        }
        if (position == next.size()) {
          frames.pop_back();
          continue;
        }
        const std::uint32_t w {next[position]};
        ++position;
        seen[w] = true;
        order.push_back(w);
        frames.emplace_back(w, 0);
      }
    }
  } // namespace detail

  /*!
   * \brief The vertices reachable from \p source in depth-first preorder, arcs followed in the order `neighbors`
   *        lists them (the order a recursive walk would give).
   * \param g      The graph.
   * \param source The first vertex.
   * \return The preorder, starting with \p source.
   * \throws std::out_of_range if \p source is not a vertex.
   */
  template <bool Directed>
  [[nodiscard]] constexpr std::vector<std::uint32_t> dfs_order(const basic_graph<Directed>& g,
                                                               std::uint32_t                source)
  {
    g.check_vertex(source);
    std::vector<bool>                                  seen(g.vertex_count(), false);
    std::vector<std::uint32_t>                         order;
    std::vector<std::pair<std::uint32_t, std::size_t>> frames;
    detail::dfs_from(g, source, seen, order, frames);
    return order;
  }

  /*!
   * \brief Every vertex in depth-first preorder, a new walk starting at the smallest vertex not yet reached.
   * \param g The graph.
   * \return A permutation of the vertices.
   */
  template <bool Directed>
  [[nodiscard]] constexpr std::vector<std::uint32_t> dfs_order(const basic_graph<Directed>& g)
  {
    std::vector<bool>                                  seen(g.vertex_count(), false);
    std::vector<std::uint32_t>                         order;
    std::vector<std::pair<std::uint32_t, std::size_t>> frames;
    order.reserve(g.vertex_count());
    for (std::size_t v {0}; v < g.vertex_count(); ++v) {
      if (!seen[v]) {
        detail::dfs_from(g, detail::index(v), seen, order, frames);
      }
    }
    return order;
  }

  //! \brief A partition of the vertices into components.
  struct components
  {
    std::size_t                count {0}; //!< The number of components.
    std::vector<std::uint32_t> label;     //!< Per vertex, its component, in `[0, count)`.
  };

  namespace detail {

    //! \brief The components of the graph whose edges are \p g's read both ways, numbered by smallest vertex.
    template <bool Directed>
    constexpr components edge_components(const basic_graph<Directed>& g)
    {
      const std::size_t n {g.vertex_count()};
      union_find        sets(n);
      for (const edge& e : g.edges()) {
        sets.unite(e.source, e.target);
      }
      std::vector<std::uint32_t> of_root(n, no_vertex);
      components                 result {.count = 0, .label = std::vector<std::uint32_t>(n, 0)};
      for (std::size_t v {0}; v < n; ++v) {
        const std::uint32_t root {sets.find(index(v))};
        if (of_root[root] == no_vertex) {
          of_root[root] = index(result.count++);
        }
        result.label[v] = of_root[root];
      }
      return result;
    }
  } // namespace detail

  /*!
   * \brief The connected components of an undirected graph, numbered in the order of their smallest vertex.
   * \param g The graph.
   * \return The partition.
   */
  [[nodiscard]] constexpr components connected_components(const graph& g)
  {
    return detail::edge_components(g);
  }

  /*!
   * \brief The weakly connected components of a digraph (those of its underlying undirected graph), numbered in the
   *        order of their smallest vertex.
   * \param g The digraph.
   * \return The partition.
   */
  [[nodiscard]] constexpr components weakly_connected_components(const digraph& g)
  {
    return detail::edge_components(g);
  }

  /*!
   * \brief The strongly connected components of a digraph, by Tarjan's algorithm with an explicit stack.
   *
   *        Components are numbered in reverse topological order of the condensation: every arc between two
   *        components goes from a higher number to a lower one, and component 0 has no arc leaving it.
   * \param g The digraph.
   * \return The partition.
   */
  [[nodiscard]] constexpr components strongly_connected_components(const digraph& g)
  {
    const std::size_t                                  n {g.vertex_count()};
    std::vector<std::uint32_t>                         index(n, no_vertex);
    std::vector<std::uint32_t>                         low(n, 0);
    std::vector<bool>                                  on_stack(n, false);
    std::vector<std::uint32_t>                         stack;
    std::vector<std::pair<std::uint32_t, std::size_t>> frames;
    components                                         result {.count = 0, .label = std::vector<std::uint32_t>(n, 0)};
    std::uint32_t                                      counter {0};
    const auto                                         open = [&](std::uint32_t v) {
                                                                index[v] = counter;
                                                                low[v]   = counter;
                                                                ++counter;
                                                                stack.push_back(v);
                                                                on_stack[v] = true;
                                                                frames.emplace_back(v, 0);
                                                              };
    for (std::size_t root {0}; root < n; ++root) {
      if (index[root] != no_vertex) {
        continue;
      }
      open(detail::index(root));
      while (!frames.empty()) {
        const std::uint32_t v        {frames.back().first};
        const auto          next     {g.neighbors(v)};
        const std::size_t   position {frames.back().second};
        if (position < next.size()) {
          ++frames.back().second;
          const std::uint32_t w {next[position]};
          if (index[w] == no_vertex) {
            open(w);
          }
          else if (on_stack[w]) {
            low[v] = std::min(low[v], index[w]);
          }
          continue;
        }
        frames.pop_back();
        if (low[v] == index[v]) {
          // Pops the component down to v, which opened it.
          for (std::uint32_t w {no_vertex}; w != v;) {
            w = stack.back();
            stack.pop_back();
            on_stack[w]     = false;
            result.label[w] = detail::index(result.count);
          }
          ++result.count;
        }
        if (!frames.empty()) {
          const std::uint32_t parent {frames.back().first};
          low[parent] = std::min(low[parent], low[v]);
        }
      }
    }
    return result;
  }

  /*!
   * \brief A topological order of a digraph by Kahn's algorithm, or nothing if the digraph has a cycle (a self-loop
   *        included).
   *
   *        Vertices of in-degree zero are taken first-in first-out, the initial ones in increasing order.
   * \param g The digraph.
   * \return The order (every arc goes from an earlier vertex to a later one), or `std::nullopt`.
   */
  [[nodiscard]] constexpr std::optional<std::vector<std::uint32_t>> topological_order(const digraph& g)
  {
    const std::size_t        n {g.vertex_count()};
    std::vector<std::size_t> in_degree(n, 0);
    for (const edge& e : g.edges()) {
      ++in_degree[e.target];
    }
    std::vector<std::uint32_t> order;
    order.reserve(n);
    for (std::size_t v {0}; v < n; ++v) {
      if (in_degree[v] == 0) {
        order.push_back(detail::index(v));
      }
    }
    for (std::size_t head {0}; head < order.size(); ++head) {
      for (const std::uint32_t w : g.neighbors(order[head])) {
        if (--in_degree[w] == 0) {
          order.push_back(w);
        }
      }
    }
    if (order.size() != n) {
      return std::nullopt;
    }
    return order;
  }

  //! \brief Whether a graph is bipartite, with a proof either way.
  struct bipartition_result
  {
    bool                       bipartite {true}; //!< Whether the vertices split into two independent sets.
    std::vector<std::uint8_t>  side;             //!< If bipartite, per vertex its side, 0 or 1; empty otherwise.
    std::vector<std::uint32_t> odd_cycle;        //!< If not, the vertices of a cycle of odd length, in order (the
                                                 //!< last adjacent to the first; one vertex for a self-loop).
  };

  /*!
   * \brief Two-colours an undirected graph by breadth-first search, or finds an odd cycle.
   *
   *        Each component's smallest vertex is on side 0.
   * \param g The graph.
   * \return The colouring, or the odd cycle that forbids one.
   */
  [[nodiscard]] constexpr bipartition_result bipartition(const graph& g)
  {
    const std::size_t          n {g.vertex_count()};
    std::vector<std::uint32_t> depth(n, no_vertex);
    std::vector<std::uint32_t> parent(n, no_vertex);
    std::vector<std::uint32_t> queue;
    queue.reserve(n);
    for (std::size_t root {0}; root < n; ++root) {
      if (depth[root] != no_vertex) {
        continue;
      }
      depth[root] = 0;
      queue.push_back(detail::index(root));
      for (std::size_t head {queue.size() - 1}; head < queue.size(); ++head) {
        const std::uint32_t u {queue[head]};
        for (const std::uint32_t w : g.neighbors(u)) {
          if (depth[w] == no_vertex) {
            depth[w]  = depth[u] + 1;
            parent[w] = u;
            queue.push_back(w);
          }
          else if (depth[w] == depth[u]) {
            // A breadth-first tree joins only equal or adjacent depths: an arc within one depth closes a cycle of
            // odd length through the two vertices' deepest common ancestor.
            bipartition_result         result {.bipartite = false, .side = {}, .odd_cycle = {}};
            std::vector<std::uint32_t> back;
            std::uint32_t              a      {u};
            std::uint32_t              b      {w};
            while (a != b) {
              result.odd_cycle.push_back(a);
              back.push_back(b);
              a = parent[a];
              b = parent[b];
            }
            result.odd_cycle.push_back(a);
            result.odd_cycle.insert(result.odd_cycle.end(), back.rbegin(), back.rend());
            return result;
          }
        }
      }
    }
    bipartition_result result {.bipartite = true, .side = std::vector<std::uint8_t>(n, 0), .odd_cycle = {}};
    for (std::size_t v {0}; v < n; ++v) {
      result.side[v] = static_cast<std::uint8_t>(depth[v] % 2);
    }
    return result;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_TRAVERSAL_HPP

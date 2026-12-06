/*!
 * \file shortest_paths.hpp
 * \brief Shortest paths: by arc count (breadth-first), with non-negative weights (Dijkstra), with any weights from
 *        one source (Bellman–Ford, which returns a negative cycle when one is reachable), and between every pair of a
 *        small graph (Floyd–Warshall); and the paths themselves, read back from the predecessors.
 *
 *        Its one key idea: every answer is a distance, a reached flag and a predecessor per vertex, so one function
 *        reads any path back, and every value of `std::int64_t` is a distance (reachability is the flag's, never a
 *        reserved value's). A walk longer than `INT64_MAX` is no candidate for a distance that fits, so it is passed
 *        over; only a distance that does not fit — a vertex reachable only by such walks, or one below `INT64_MIN` —
 *        is an exception.
 */
#ifndef LOGICAL_GRAPH_SHORTEST_PATHS_HPP
#define LOGICAL_GRAPH_SHORTEST_PATHS_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "basic_graph.hpp"
#include "traversal.hpp"

namespace logical::graph {

  //! \brief The shortest paths from one source.
  struct shortest_paths
  {
    std::vector<std::int64_t>  distance; //!< Per vertex, the length of a shortest path; `unreachable` where no path
                                         //!< leads (a value a reached vertex can hold too: `reached` tells them apart).
    std::vector<std::uint32_t> parent;   //!< Per vertex, its predecessor on such a path, or `no_vertex`.
    std::vector<bool>          reached;  //!< Per vertex, whether a path leads to it from the source.
  };

  namespace detail {

    //! \brief `a + b`, or nothing when the sum exceeds `INT64_MAX` (no distance that fits is that long).
    //! \throws std::out_of_range naming \p what when the sum falls below `INT64_MIN`.
    constexpr std::optional<std::int64_t> length_sum(std::int64_t a,
                                                     std::int64_t b,
                                                     const char * what)
    {
      if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) {
        return std::nullopt;
      }
      return checked_add(a, b, what);
    }

    //! \brief Throws `std::out_of_range` naming \p what if some vertex was left unreached although a walk longer than
    //!        `INT64_MAX` leads to it: its distance does not fit.
    constexpr void check_too_far(const std::vector<bool>& reached,
                                 const std::vector<bool>& too_far,
                                 const char             * what)
    {
      for (std::size_t v {0}; v < reached.size(); ++v) {
        if (too_far[v] && !reached[v]) {
          throw std::out_of_range(what);
        }
      }
    }

    /*!
     * \brief A monotone radix heap of non-negative distances. Bucket `i` holds keys whose highest bit differing from
     *        the last extracted key is bit `i`; bucket 0 holds keys equal to it. Extracting moves that minimum
     *        forward and pours the next occupied bucket into lower ones, so each key falls at most once per bit.
     */
    class radix_heap
    {
    public:

      //! \brief An empty heap.
      constexpr radix_heap()
      {
        for (std::vector<std::pair<std::uint64_t, std::uint32_t>>& bucket : buckets_) {
          bucket.reserve(64);
        }
      }

      //! \brief Whether no key is waiting.
      [[nodiscard]] constexpr bool empty() const noexcept
      {
        return pending_ == 0;
      }

      //! \brief Inserts \p vertex at \p key.
      constexpr void push(std::uint64_t key,
                          std::uint32_t vertex)
      {
        buckets_[bucket_of(key)].emplace_back(key, vertex);
        ++pending_;
      }

      //! \brief The least key, and the vertex inserted with it. The heap is not empty.
      [[nodiscard]] constexpr std::pair<std::uint64_t, std::uint32_t> pop()
      {
        if (buckets_[0].empty()) {
          std::size_t bucket {1};
          while (buckets_[bucket].empty()) {
            ++bucket;
          }
          std::uint64_t least {buckets_[bucket][0].first};
          for (const std::pair<std::uint64_t, std::uint32_t>& entry : buckets_[bucket]) {
            if (entry.first < least) {
              least = entry.first;
            }
          }
          last_ = least;
          const std::vector<std::pair<std::uint64_t, std::uint32_t>> items {std::move(buckets_[bucket])};
          buckets_[bucket].clear();
          buckets_[bucket].reserve(64);
          for (const std::pair<std::uint64_t, std::uint32_t>& entry : items) {
            buckets_[bucket_of(entry.first)].push_back(entry);
          }
        }
        const std::pair<std::uint64_t, std::uint32_t> top {buckets_[0].back()};
        buckets_[0].pop_back();
        --pending_;
        return top;
      }

    private:

      static constexpr std::size_t key_bits {static_cast<std::size_t>(std::numeric_limits<std::uint64_t>::digits)};

      [[nodiscard]] constexpr std::size_t bucket_of(std::uint64_t key) const noexcept
      {
        if (key == last_) {
          return 0;
        }
        return static_cast<std::size_t>(std::numeric_limits<std::uint64_t>::digits - std::countl_zero(key ^ last_));
      }

      std::array<std::vector<std::pair<std::uint64_t, std::uint32_t>>, key_bits + 1> buckets_ {};
      std::uint64_t                                                                  last_    {0};
      std::size_t                                                                    pending_ {0};
    };
  } // namespace detail

  /*!
   * \brief The path the predecessors of \p paths lead along, from the source to \p target.
   * \param paths  Shortest paths, as one of this header's functions returns them.
   * \param target The last vertex.
   * \return The vertices from the source to \p target; empty if \p target is unreachable.
   * \throws std::out_of_range     if \p target is not a vertex.
   * \throws std::invalid_argument if `reached` or `parent` does not hold one entry per vertex, or the predecessors run
   *                               in a cycle (a negative cycle's).
   */
  [[nodiscard]] constexpr std::vector<std::uint32_t> path_to(const shortest_paths& paths,
                                                             std::uint32_t         target)
  {
    if (target >= paths.distance.size()) {
      throw std::out_of_range("logical::graph::path_to: not a vertex of the graph");
    }
    if (paths.reached.size() != paths.distance.size() || paths.parent.size() != paths.distance.size()) {
      throw std::invalid_argument("logical::graph::path_to: one parent and one reached flag per vertex are needed");
    }
    std::vector<std::uint32_t> path;
    if (!paths.reached[target]) {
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
  [[nodiscard]] constexpr shortest_paths unweighted_shortest_paths(const basic_graph<Directed>& g,
                                                                   std::uint32_t                source)
  {
    traversal         walk {bfs(g, source)};
    std::vector<bool> reached(g.vertex_count(), false);
    for (const std::uint32_t v : walk.order) {
      reached[v] = true;
    }
    return {.distance = std::move(walk.distance), .parent = std::move(walk.parent), .reached = std::move(reached)};
  }

  /*!
   * \brief Shortest paths from \p source with non-negative weights, by Dijkstra's algorithm over a radix heap.
   * \param g      The graph; its weights are the lengths.
   * \param source The source.
   * \return The distances and a shortest-path tree.
   * \throws std::out_of_range     if \p source is not a vertex, or a reachable vertex is farther than `INT64_MAX`.
   * \throws std::invalid_argument if some weight is negative.
   */
  template <bool Directed>
  [[nodiscard]] constexpr shortest_paths dijkstra(const basic_graph<Directed>& g,
                                                  std::uint32_t                source)
  {
    g.check_vertex(source);
    for (const edge& e : g.edges()) {
      if (e.weight < 0) {
        throw std::invalid_argument("logical::graph::dijkstra: a weight is negative");
      }
    }
    const std::size_t          n       {g.vertex_count()};
    const char* const          too_far {"logical::graph::dijkstra: a distance exceeds std::int64_t"};
    std::vector<std::int64_t>  distance(n, unreachable);
    std::vector<std::uint32_t> parent(n, no_vertex);
    std::vector<std::uint8_t>  seen(n, 0);
    std::vector<std::uint32_t> overflow;
    detail::radix_heap         heap;
    distance[source] = 0;
    seen[source]     = 1;
    heap.push(0, source);
    while (!heap.empty()) {
      const auto [key, u] = heap.pop();
      if (static_cast<std::uint64_t>(distance[u]) != key) {
        continue;
      }
      const std::int64_t d       {static_cast<std::int64_t>(key)};
      const auto         next    {g.neighbors(u)};
      const auto         weights {g.arc_weights(u)};
      for (std::size_t k {0}; k < next.size(); ++k) {
        const std::uint32_t               w         {next[k]};
        const std::optional<std::int64_t> candidate {detail::length_sum(d, weights[k], too_far)};
        if (!candidate) {
          overflow.push_back(w);
        }
        else if (seen[w] == 0 || *candidate < distance[w]) {
          distance[w] = *candidate;
          parent[w]   = u;
          seen[w]     = 1;
          heap.push(static_cast<std::uint64_t>(*candidate), w);
        }
      }
    }
    shortest_paths paths {.distance = std::move(distance),
                          .parent   = std::move(parent),
                          .reached  = std::vector<bool>(n, false)};
    for (std::size_t v {0}; v < n; ++v) {
      if (seen[v] != 0) {
        paths.reached[v] = true;
      }
    }
    if (!overflow.empty()) {
      std::vector<bool> beyond(n, false);
      for (const std::uint32_t v : overflow) {
        beyond[v] = true;
      }
      detail::check_too_far(paths.reached, beyond, too_far);
    }
    return paths;
  }

  //! \brief Bellman–Ford's answer: shortest paths, or a negative cycle reachable from the source.
  struct bellman_ford_result
  {
    shortest_paths             paths;                  //!< The shortest paths; meaningless if `negative_cycle`.
    bool                       negative_cycle {false}; //!< Whether a cycle of negative length is reachable.
    std::vector<std::uint32_t> cycle;                  //!< If so, its vertices in the order of its arcs (the last joined to the first).
  };

  /*!
   * \brief Shortest paths from \p source with weights of any sign, by Bellman–Ford with early exit; when a negative
   *        cycle is reachable from \p source, that cycle.
   *
   *        An undirected edge of negative weight is a negative cycle of two arcs.
   * \param g      The graph; its weights are the lengths.
   * \param source The source.
   * \return The paths, or the cycle.
   * \throws std::out_of_range if \p source is not a vertex, a reachable vertex is farther than `INT64_MAX`, or a
   *                           walk's length falls below `INT64_MIN` (a long negative cycle may, before it shows).
   */
  template <bool Directed>
  [[nodiscard]] constexpr bellman_ford_result bellman_ford(const basic_graph<Directed>& g,
                                                           std::uint32_t                source)
  {
    g.check_vertex(source);
    const std::size_t   n       {g.vertex_count()};
    const char* const   too_far {"logical::graph::bellman_ford: a distance exceeds std::int64_t"};
    bellman_ford_result result  {.paths          = {.distance = std::vector<std::int64_t>(n, unreachable),
                                                    .parent   = std::vector<std::uint32_t>(n, no_vertex),
                                                    .reached  = std::vector<bool>(n, false)},
                                 .negative_cycle              = false,
                                 .cycle                       = {}};
    std::vector<std::int64_t>&  distance {result.paths.distance};
    std::vector<std::uint32_t>& parent   {result.paths.parent};
    std::vector<bool>&          reached  {result.paths.reached};
    std::vector<bool>           beyond(n, false); // reachable by a walk longer than INT64_MAX
    distance[source] = 0;
    reached[source]  = true;
    std::uint32_t last_relaxed {no_vertex};
    for (std::size_t round {0}; round < n; ++round) {
      last_relaxed = no_vertex;
      for (std::size_t u {0}; u < n; ++u) {
        if (!reached[u]) {
          continue;
        }
        const auto next    {g.neighbors(detail::index(u))};
        const auto weights {g.arc_weights(detail::index(u))};
        for (std::size_t k {0}; k < next.size(); ++k) {
          const std::uint32_t                w         {next[k]};
          const std::optional<std::int64_t>  candidate {detail::length_sum(distance[u], weights[k], too_far)};
          if (!candidate) {
            beyond[w] = true;
          }
          else if (!reached[w] || *candidate < distance[w]) {
            distance[w]  = *candidate;
            parent[w]    = detail::index(u);
            reached[w]   = true;
            last_relaxed = w;
          }
        }
      }
      if (last_relaxed == no_vertex) {
        detail::check_too_far(reached, beyond, too_far);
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
    std::vector<std::int64_t>  distance;               //!< Row-major `n × n`: `distance[i n + j]`, or `unreachable`
                                                       //!< where `j` cannot be reached (see `reaches`).
    std::vector<std::uint32_t> next;                   //!< Row-major `n × n`: the vertex after `i` on a shortest path
                                                       //!< to `j`, or `no_vertex`.
    bool                       negative_cycle {false}; //!< Whether some cycle has negative length; if so, the
                                                       //!< distances are meaningless.
    std::vector<bool>          reachable;              //!< Row-major `n × n`: whether a path leads from `i` to `j`.

    /*!
     * \brief Whether a path leads from \p i to \p j (every distance, `INT64_MAX` included, is a reachable one's).
     * \throws std::out_of_range if \p i or \p j is not a vertex.
     */
    [[nodiscard]] constexpr bool reaches(std::uint32_t i,
                                         std::uint32_t j) const
    {
      check(i, j);
      return reachable[(i * vertex_count) + j];
    }

    /*!
     * \brief The distance from \p i to \p j, or `unreachable` when `reaches(i, j)` is false.
     * \throws std::out_of_range if \p i or \p j is not a vertex.
     */
    [[nodiscard]] constexpr std::int64_t at(std::uint32_t i,
                                            std::uint32_t j) const
    {
      check(i, j);
      return distance[(i * vertex_count) + j];
    }

    /*!
     * \brief The vertices of a shortest path from \p i to \p j; `{i}` if `i == j`, empty if \p j is unreachable.
     * \throws std::out_of_range     if \p i or \p j is not a vertex.
     * \throws std::invalid_argument if the graph has a negative cycle.
     */
    [[nodiscard]] constexpr std::vector<std::uint32_t> path(std::uint32_t i,
                                                            std::uint32_t j) const
    {
      check(i, j);
      if (negative_cycle) {
        throw std::invalid_argument("logical::graph::distance_matrix::path: the graph has a negative cycle");
      }
      std::vector<std::uint32_t> vertices;
      if (!reachable[(i * vertex_count) + j]) {
        return vertices;
      }
      vertices.push_back(i);
      for (std::uint32_t v {i}; v != j; v = next[(v * vertex_count) + j]) {
        vertices.push_back(next[(v * vertex_count) + j]);
      }
      return vertices;
    }

  private:

    constexpr void check(std::uint32_t i,
                         std::uint32_t j) const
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
   * \throws std::out_of_range if a reachable pair is farther apart than `INT64_MAX`, or a walk's length falls below
   *                           `INT64_MIN` (a long negative cycle may, before it shows).
   */
  template <bool Directed>
  [[nodiscard]] constexpr distance_matrix floyd_warshall(const basic_graph<Directed>& g)
  {
    const std::size_t n       {g.vertex_count()};
    const char* const too_far {"logical::graph::floyd_warshall: a distance exceeds std::int64_t"};
    distance_matrix   m       {.vertex_count   = n,
                               .distance       = std::vector<std::int64_t>(n * n, unreachable),
                               .next           = std::vector<std::uint32_t>(n * n, no_vertex),
                               .negative_cycle = false,
                               .reachable      = std::vector<bool>(n * n, false)};
    std::vector<bool> beyond(n * n, false); // pairs joined by a walk longer than INT64_MAX
    for (std::size_t i {0}; i < n; ++i) {
      m.distance[(i * n) + i]  = 0;
      m.next[(i * n) + i]      = detail::index(i);
      m.reachable[(i * n) + i] = true;
    }
    for (std::size_t u {0}; u < n; ++u) {
      const auto next    {g.neighbors(detail::index(u))};
      const auto weights {g.arc_weights(detail::index(u))};
      for (std::size_t k {0}; k < next.size(); ++k) {
        const std::size_t slot {(u * n) + next[k]};
        if (!m.reachable[slot] || weights[k] < m.distance[slot]) {
          m.distance[slot]  = weights[k];
          m.next[slot]      = next[k];
          m.reachable[slot] = true;
        }
      }
    }
    for (std::size_t k {0}; k < n; ++k) {
      for (std::size_t i {0}; i < n; ++i) {
        if (!m.reachable[(i * n) + k]) {
          continue;
        }
        const std::int64_t to_k {m.distance[(i * n) + k]};
        for (std::size_t j {0}; j < n; ++j) {
          if (!m.reachable[(k * n) + j]) {
            continue;
          }
          const std::size_t                 slot    {(i * n) + j};
          const std::optional<std::int64_t> through {detail::length_sum(to_k, m.distance[(k * n) + j], too_far)};
          if (!through) {
            beyond[slot] = true;
          }
          else if (!m.reachable[slot] || *through < m.distance[slot]) {
            m.distance[slot]  = *through;
            m.next[slot]      = m.next[(i * n) + k];
            m.reachable[slot] = true;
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
    detail::check_too_far(m.reachable, beyond, too_far);
    return m;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_SHORTEST_PATHS_HPP

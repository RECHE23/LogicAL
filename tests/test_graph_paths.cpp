// Shortest paths: by arc count, Dijkstra (and its refusal of negative weights and of overflowing distances),
// Bellman–Ford with its negative-cycle witness on directed and undirected graphs, Floyd–Warshall with its successor
// matrix and its negative-cycle stop, and path reconstruction with its refusals. Dijkstra runs at compile time.

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::digraph;
  using logical::graph::edge;
  using logical::graph::graph;
  using logical::graph::no_vertex;
  using logical::graph::unreachable;
  using u32 = std::vector<std::uint32_t>;
  using i64 = std::vector<std::int64_t>;

  constexpr graph roads()
  {
    return {6, {{0, 1, 7}, {0, 2, 9}, {0, 5, 14}, {1, 2, 10}, {1, 3, 15}, {2, 3, 11}, {2, 5, 2}, {3, 4, 6}, {4, 5, 9}}};
  }

  constexpr bool compile_time_dijkstra()
  {
    const auto paths {logical::graph::dijkstra(roads(), 0)};
    const auto route {logical::graph::path_to(paths, 4)};
    return paths.distance[4] == 20 && paths.distance[3] == 20 && route.size() == 4 && route[0] == 0 && route[1] == 2
           && route[2] == 5 && route[3] == 4;
  }

  static_assert(compile_time_dijkstra());

  //! \brief The total weight along \p cycle using, between consecutive vertices, the lightest arc of \p g.
  template <bool Directed>
  std::int64_t cycle_weight(const logical::graph::basic_graph<Directed>& g,
                            const u32&                                   cycle)
  {
    std::int64_t total {0};
    for (std::size_t k {0}; k < cycle.size(); ++k) {
      const std::uint32_t a    {cycle[k]};
      const std::uint32_t b    {cycle[(k + 1) % cycle.size()]};
      std::int64_t        best {std::numeric_limits<std::int64_t>::max()};
      const auto          next {g.neighbors(a)};
      for (std::size_t i {0}; i < next.size(); ++i) {
        if (next[i] == b && g.arc_weights(a)[i] < best) {
          best = g.arc_weights(a)[i];
        }
      }
      total += best;
    }
    return total;
  }
} // namespace

TEST(graph_unweighted_shortest_paths)
{
  const auto paths {logical::graph::unweighted_shortest_paths(roads(), 0)};
  EXPECT_EQ(paths.distance, (i64 {0, 1, 1, 2, 2, 1}));
  EXPECT_EQ(logical::graph::path_to(paths, 4), (u32 {0, 5, 4}));
  const digraph d(3,    {{0, 1}});
  const auto    one_way {logical::graph::unweighted_shortest_paths(d, 1)};
  EXPECT(logical::graph::path_to(one_way, 0).empty());
  EXPECT_EQ(logical::graph::path_to(one_way, 1), (u32 {1}));
  EXPECT_THROWS(logical::graph::path_to(one_way, 3), std::out_of_range);
}

TEST(graph_dijkstra)
{
  const auto paths {logical::graph::dijkstra(roads(), 0)};
  EXPECT_EQ(paths.distance, (i64 {0, 7, 9, 20, 20, 11}));
  EXPECT_EQ(paths.parent, (u32 {no_vertex, 0, 0, 2, 5, 2}));
  const digraph d(4,     {{0, 1, 5}, {0, 1, 2}, {1, 2, 0}, {3, 0, 1}});
  const auto    directed {logical::graph::dijkstra(d, 0)};
  EXPECT_EQ(directed.distance, (i64 {0, 2, 2, unreachable}));
  EXPECT_THROWS(logical::graph::dijkstra(digraph(2, {{0, 1, -1}}), 0), std::invalid_argument);
  EXPECT_THROWS(logical::graph::dijkstra(d, 4), std::out_of_range);
  const std::int64_t huge {std::numeric_limits<std::int64_t>::max() - 1};
  EXPECT_THROWS(logical::graph::dijkstra(digraph(3, {{0, 1, huge}, {1, 2, huge}}), 0), std::out_of_range);
  // A worse label is queued and then beaten: the stale heap entry must not win.
  const digraph chain(3,    {{0, 2, 10}, {0, 1, 1}, {1, 2, 1}});
  const auto    paths_chain {logical::graph::dijkstra(chain, 0)};
  EXPECT_EQ(paths_chain.distance, (i64 {0, 1, 2}));
  EXPECT_EQ(paths_chain.parent, (u32 {no_vertex, 0, 1}));
  // Zero-weight arcs share one bucket, and an isolated vertex stays unreached.
  const digraph zeros(3, {{0, 1, 0}, {1, 2, 0}});
  const auto    z        {logical::graph::dijkstra(zeros, 0)};
  EXPECT_EQ(z.distance, (i64 {0, 0, 0}));
  EXPECT_EQ(z.parent, (u32 {no_vertex, 0, 1}));
  EXPECT_EQ(logical::graph::dijkstra(digraph(3, {}), 1).distance, (i64 {unreachable, 0, unreachable}));
  // Two labels fall in one radix bucket, and the smaller key is not the first stored.
  const digraph spread(3, {{0, 1, 5}, {0, 2, 4}});
  EXPECT_EQ(logical::graph::dijkstra(spread, 0).distance, (i64 {0, 5, 4}));
  EXPECT_EQ(logical::graph::dijkstra(spread, 0).parent[2], 0);
}

TEST(graph_bellman_ford)
{
  const digraph d(5,   {{0, 1, 4}, {0, 2, 5}, {2, 1, -3}, {1, 3, 2}, {3, 4, -1}});
  const auto    result {logical::graph::bellman_ford(d, 0)};
  EXPECT(!result.negative_cycle);
  EXPECT(result.cycle.empty());
  EXPECT_EQ(result.paths.distance, (i64 {0, 2, 5, 4, 3}));
  EXPECT_EQ(logical::graph::path_to(result.paths, 4), (u32 {0, 2, 1, 3, 4}));

  const digraph cyclic(5, {{0, 1, 1}, {1, 2, 1}, {2, 3, -2}, {3, 1, -1}, {3, 4, 1}});
  const auto    bad       {logical::graph::bellman_ford(cyclic, 0)};
  EXPECT(bad.negative_cycle);
  EXPECT_EQ(bad.cycle.size(), 3);
  EXPECT(cycle_weight(cyclic, bad.cycle) < 0);
  EXPECT_THROWS(logical::graph::path_to(bad.paths, 2), std::invalid_argument);
  // The cycle unreachable from the source does not count.
  EXPECT(!logical::graph::bellman_ford(cyclic, 4).negative_cycle);

  const auto loop {logical::graph::bellman_ford(digraph(1, {{0, 0, -1}}), 0)};
  EXPECT(loop.negative_cycle);
  EXPECT_EQ(loop.cycle, (u32 {0}));

  const graph undirected(3, {{0, 1, 2}, {1, 2, -1}});
  const auto  both          {logical::graph::bellman_ford(undirected, 0)};
  EXPECT(both.negative_cycle);
  EXPECT(cycle_weight(undirected, both.cycle) < 0);
  EXPECT_THROWS(logical::graph::bellman_ford(d, 5), std::out_of_range);
  const std::int64_t low {std::numeric_limits<std::int64_t>::min() + 1};
  EXPECT_THROWS(logical::graph::bellman_ford(digraph(3, {{0, 1, low}, {1, 2, low}}), 0), std::out_of_range);
}

TEST(graph_floyd_warshall)
{
  const digraph d(4, {{0, 1, 3}, {1, 2, -2}, {0, 2, 4}, {2, 0, 1}, {2, 0, 5}});
  const auto    m    {logical::graph::floyd_warshall(d)};
  EXPECT(!m.negative_cycle);
  EXPECT_EQ(m.vertex_count, 4);
  EXPECT_EQ(m.at(0, 2), 1);
  EXPECT_EQ(m.at(1, 0), -1);
  EXPECT_EQ(m.at(2, 2), 0);
  EXPECT_EQ(m.at(0, 3), unreachable);
  EXPECT_EQ(m.path(1, 1), (u32 {1}));
  EXPECT_EQ(m.path(0, 2), (u32 {0, 1, 2}));
  EXPECT_EQ(m.path(1, 0), (u32 {1, 2, 0}));
  EXPECT(m.path(3, 0).empty());
  EXPECT_THROWS(m.at(4, 0), std::out_of_range);
  EXPECT_THROWS(m.at(0, 4), std::out_of_range);
  EXPECT_THROWS(m.path(0, 4), std::out_of_range);

  const auto all       {logical::graph::floyd_warshall(roads())};
  const auto from_zero {logical::graph::dijkstra(roads(), 0)};
  for (std::uint32_t v {0}; v < 6; ++v) {
    EXPECT_EQ(all.at(0, v), from_zero.distance[v]);
  }

  const auto bad {logical::graph::floyd_warshall(digraph(3, {{0, 1, 1}, {1, 2, -3}, {2, 1, 1}}))};
  EXPECT(bad.negative_cycle);
  EXPECT_THROWS(bad.path(0, 1), std::invalid_argument);
  EXPECT(logical::graph::floyd_warshall(graph(2, {{0, 1, -1}})).negative_cycle);
  EXPECT(logical::graph::floyd_warshall(digraph(2, {{1, 1, -1}})).negative_cycle);
  EXPECT_EQ(logical::graph::floyd_warshall(graph {}).vertex_count, 0);
  const std::int64_t huge {std::numeric_limits<std::int64_t>::max() - 1};
  EXPECT_THROWS(logical::graph::floyd_warshall(digraph(3, {{0, 1, huge}, {1, 2, huge}})), std::out_of_range);
}

TEST(graph_path_to_long_path)
{
  // Reconstructing a shortest path of 50000 arcs walks the parent chain in a loop, not by recursion.
  constexpr std::uint32_t n {50001};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const auto paths {logical::graph::unweighted_shortest_paths(digraph(n, edges), 0)};
  EXPECT_EQ(paths.distance[n - 1], static_cast<std::int64_t>(n - 1));
  const u32 route  {logical::graph::path_to(paths, n - 1)};
  EXPECT_EQ(route.size(), n);
  EXPECT_EQ(route.front(), 0);
  EXPECT_EQ(route.back(), n - 1);
}

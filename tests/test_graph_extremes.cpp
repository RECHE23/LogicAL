// Weights at the ends of std::int64_t: a distance of INT64_MAX is a distance, not "unreachable"; a walk longer than
// INT64_MAX is passed over when a shorter path exists and refused only when it is the only way; a spanning forest's
// total need fit, not its partial sums; an undirected edge of capacity INT64_MAX carries that flow; DSATUR on a clique
// with pendant leaves, the shape that once cost a cube of the clique's size. Some of it at compile time.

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
  using u32 = std::vector<std::uint32_t>;
  using i64 = std::vector<std::int64_t>;

  constexpr std::int64_t most  {std::numeric_limits<std::int64_t>::max()};
  constexpr std::int64_t least {std::numeric_limits<std::int64_t>::min()};

  constexpr bool compile_time_extremes()
  {
    const digraph far(3,  {{0, 1, most}, {1, 2, -1}});
    const auto    bf      {logical::graph::bellman_ford(far, 0)};
    const graph   path(4, {{0, 1, least}, {1, 2, -1}, {2, 3, most}});
    return bf.paths.reached[1] && bf.paths.distance[1] == most && bf.paths.distance[2] == most - 1
           && logical::graph::kruskal(path).total_weight == -2
           && logical::graph::max_flow(graph(2, {{0, 1, most}}), 0, 1).value == most;
  }

  static_assert(compile_time_extremes());
} // namespace

TEST(graph_extremes_distance_of_int64_max)
{
  const digraph far(3, {{0, 1, most}, {1, 2, -1}});
  const auto    bf     {logical::graph::bellman_ford(far, 0)};
  EXPECT(!bf.negative_cycle);
  EXPECT_EQ(bf.paths.distance, (i64 {0, most, most - 1}));
  EXPECT(bf.paths.reached[1]);
  EXPECT_EQ(logical::graph::path_to(bf.paths, 2), (u32 {0, 1, 2}));
  const auto m {logical::graph::floyd_warshall(far)};
  EXPECT_EQ(m.at(0, 1), most);
  EXPECT(m.reaches(0, 1));
  EXPECT_EQ(m.at(0, 2), most - 1);
  EXPECT(!m.reaches(1, 0));
  EXPECT_EQ(m.path(0, 2), (u32 {0, 1, 2}));
  EXPECT(m.path(2, 0).empty());
  EXPECT_THROWS(m.reaches(3, 0), std::out_of_range);
  const auto d {logical::graph::dijkstra(digraph(3, {{0, 1, most}}), 0)};
  EXPECT_EQ(logical::graph::path_to(d, 1), (u32 {0, 1}));
  EXPECT(!d.reached[2]);
  EXPECT(logical::graph::path_to(d, 2).empty());
  const auto unit {logical::graph::unweighted_shortest_paths(digraph(2, {}), 0)};
  EXPECT_EQ(unit.reached, (std::vector<bool> {true, false}));
  // Shortest paths assembled by hand must say what they reach.
  const logical::graph::shortest_paths partial {.distance = {0, 1}, .parent = {no_vertex, 0}, .reached = {}};
  EXPECT_THROWS(logical::graph::path_to(partial, 1), std::invalid_argument);
  const logical::graph::shortest_paths orphan  {.distance = {0, 1}, .parent = {}, .reached = {true, true}};
  EXPECT_THROWS(logical::graph::path_to(orphan, 1), std::invalid_argument);
}

TEST(graph_extremes_overflowing_walk_passed_over)
{
  const digraph detour(3, {{0, 1, most - 1}, {1, 2, 10}, {0, 2, 5}});
  EXPECT_EQ(logical::graph::dijkstra(detour, 0).distance, (i64 {0, most - 1, 5}));
  EXPECT_EQ(logical::graph::bellman_ford(detour, 0).paths.distance, (i64 {0, most - 1, 5}));
  const auto m {logical::graph::floyd_warshall(detour)};
  EXPECT_EQ(m.at(0, 2), 5);
  EXPECT_EQ(m.at(0, 1), most - 1);
  const graph both(3, {{0, 1, most - 1}, {1, 2, 10}, {0, 2, 5}});
  EXPECT_EQ(logical::graph::dijkstra(both, 0).distance, (i64 {0, 15, 5})); // back along 2 - 1
  EXPECT_EQ(logical::graph::floyd_warshall(both).at(1, 2), 10);
}

TEST(graph_extremes_distance_past_int64_max)
{
  // Vertex 2 is reachable, but only farther than INT64_MAX: its distance does not fit.
  const digraph far(3, {{0, 1, most}, {1, 2, 1}});
  EXPECT_THROWS(logical::graph::dijkstra(far, 0), std::out_of_range);
  EXPECT_THROWS(logical::graph::bellman_ford(far, 0), std::out_of_range);
  EXPECT_THROWS(logical::graph::floyd_warshall(far), std::out_of_range);
  // Below INT64_MIN is refused as it is met.
  EXPECT_THROWS(logical::graph::bellman_ford(digraph(3, {{0, 1, least + 1}, {1, 2, -5}}), 0), std::out_of_range);
  EXPECT_THROWS(logical::graph::floyd_warshall(digraph(3, {{0, 1, least + 1}, {1, 2, -5}})), std::out_of_range);
}

TEST(graph_extremes_both_kinds)
{
  // Each algorithm on the other kind of graph than above: a reached vertex not improved, an unreached one, a walk
  // past INT64_MAX passed over, a negative weight refused.
  EXPECT_EQ(logical::graph::dijkstra(digraph(3, {{0, 1, 1}, {0, 2, 5}, {1, 2, 10}}), 0).distance, (i64 {0, 1, 5}));
  EXPECT_THROWS(logical::graph::dijkstra(graph(2, {{0, 1, -1}}), 0), std::invalid_argument);
  const auto split {logical::graph::bellman_ford(graph(3, {{0, 1, 4}}), 0)};
  EXPECT(!split.paths.reached[2]);
  EXPECT_EQ(split.paths.distance[1], 4);
  EXPECT_THROWS(logical::graph::bellman_ford(graph(3, {{0, 1, most}, {1, 2, 1}}), 0), std::out_of_range);
  EXPECT_EQ(logical::graph::bellman_ford(graph(3, {{0, 1, most - 1}, {1, 2, 10}, {0, 2, 5}}), 0).paths.distance,
            (i64 {0, 15, 5}));
}

TEST(graph_extremes_spanning_total)
{
  const graph path(4, {{0, 1, least}, {1, 2, -1}, {2, 3, most}});
  EXPECT_EQ(logical::graph::kruskal(path).total_weight, -2);
  EXPECT_EQ(logical::graph::prim(path).total_weight, -2);
  EXPECT_EQ(logical::graph::kruskal(graph(2, {{0, 1, least}})).total_weight, least);
  EXPECT_THROWS(logical::graph::kruskal(graph(3, {{0, 1, least}, {1, 2, -1}})), std::out_of_range);
  EXPECT_THROWS(logical::graph::prim(graph(3, {{0, 1, most}, {1, 2, 1}})), std::out_of_range);
}

TEST(graph_extremes_flow)
{
  const auto one {logical::graph::max_flow(graph(2, {{0, 1, most}}), 0, 1)};
  EXPECT_EQ(one.value, most);
  EXPECT_EQ(one.flow, (i64 {most}));
  const auto reverse {logical::graph::max_flow(graph(2, {{0, 1, most}}), 1, 0)};
  EXPECT_EQ(reverse.flow, (i64 {-most}));
  // An undirected edge already carrying -c offers 2c the other way, capped: flow 0 -> 2 -> 1 -> 3 and back.
  const graph square(4,     {{0, 2, most}, {2, 1, most}, {1, 3, most}, {0, 1, 3}});
  EXPECT_EQ(logical::graph::max_flow(square, 0, 3).value, most);
  const digraph directed(2, {{0, 1, most}, {1, 0, most}});
  EXPECT_EQ(logical::graph::max_flow(directed, 0, 1).value, most);
  EXPECT_THROWS(logical::graph::max_flow(graph(2, {{0, 1, most}, {1, 0, 1}}), 0, 1), std::out_of_range);
  // Edge 0 - 1 carries flow from 1 to 0 and is then looked at the other way: c - f past INT64_MAX, capped.
  EXPECT_EQ(logical::graph::max_flow(graph(3, {{0, 1, most}, {0, 2, 3}}), 1, 2).value, 3);
  // The second phase's path cancels the first's flow on 1 -> 2: 0 4 2 1 5 3.
  const digraph cancel(6, {{0, 1}, {1, 2}, {2, 3}, {0, 4}, {4, 2}, {1, 5}, {5, 3}});
  const auto    cancelled {logical::graph::max_flow(cancel, 0, 3)};
  EXPECT_EQ(cancelled.value, 2);
  EXPECT_EQ(cancelled.flow[1], 0);
}

TEST(graph_extremes_flow_wide_excess)
{
  // Parallel INT64_MAX edges leaving the source push an intermediate vertex's excess past 2^64 twice
  // (exact 2^64 leaves lo == 0 with hi > 0), then drain a small flow to the sink and return the rest cleanly.
  const digraph wide_dir(3, {{0, 1, most}, {0, 1, most}, {0, 1, 2}, {0, 1, most}, {0, 1, most}, {0, 1, 2}, {1, 2, 5}});
  const auto    dir_res     {logical::graph::max_flow(wide_dir, 0, 2)};
  EXPECT_EQ(dir_res.value, 5);
  EXPECT_EQ(dir_res.flow[6], 5);
  EXPECT_EQ(dir_res.cut, (u32 {6}));

  // Same wide-excess scenario on an undirected graph.
  const graph wide_undir(3, {{0, 1, most}, {0, 1, most}, {0, 1, 2}, {1, 2, 5}});
  const auto  undir_res     {logical::graph::max_flow(wide_undir, 0, 2)};
  EXPECT_EQ(undir_res.value, 5);
  EXPECT_EQ(undir_res.flow[3], 5);

  // Three parallel INT64_MAX edges directly into the sink overflow the high 64-bit word of sink excess.
  EXPECT_THROWS(logical::graph::max_flow(digraph(2, {{0, 1, most}, {0, 1, most}, {0, 1, most}}), 0, 1),
                std::out_of_range);
}

TEST(graph_extremes_dsatur_clique_with_leaves)
{
  // K_k with k pendant leaves per clique vertex: the leaves see colours far above their degree.
  constexpr std::uint32_t k {120};
  std::vector<edge>       edges;
  for (std::uint32_t a {0}; a < k; ++a) {
    for (std::uint32_t b {a + 1}; b < k; ++b) {
      edges.emplace_back(a, b);
    }
    for (std::uint32_t leaf {0}; leaf < k; ++leaf) {
      edges.emplace_back(a, k + (a * k) + leaf);
    }
  }
  const graph g(std::size_t {k} + (std::size_t {k} *k), edges);
  const auto  c             {logical::graph::dsatur_coloring(g)};
  EXPECT_EQ(c.color_count, k);
  EXPECT(logical::graph::is_proper_coloring(g, c.color));
}

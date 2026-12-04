// Articulation points and bridges: a graph with both, parallel edges (never bridges), self-loops, a root that is or is
// not a cut vertex, several components, a long path walked without recursion. The bridges are found at compile time.

#include <cstdint>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::edge;
  using logical::graph::graph;
  using u32 = std::vector<std::uint32_t>;

  // Two triangles joined by the bridge 2 - 3, a pendant 6 on 5, and a separate edge 7 - 8.
  constexpr graph sample()
  {
    return {9, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {3, 4}, {4, 5}, {5, 3}, {5, 6}, {7, 8}}};
  }

  static_assert(logical::graph::bridges(sample()).size() == 3);
} // namespace

TEST(graph_articulation_points_and_bridges)
{
  const auto both {logical::graph::articulation_points_and_bridges(sample())};
  EXPECT_EQ(both.articulation_points, (u32 {2, 3, 5}));
  EXPECT_EQ(both.bridges, (u32 {3, 7, 8}));
  EXPECT_EQ(logical::graph::articulation_points(sample()), both.articulation_points);
  EXPECT_EQ(logical::graph::bridges(sample()), both.bridges);
}

TEST(graph_cut_structure_shapes)
{
  // The root 0 of a star is a cut vertex; doubling an edge removes its bridge, a self-loop changes nothing.
  const graph star(4, {{0, 1}, {0, 2}, {0, 3}, {2, 0}, {3, 3}});
  EXPECT_EQ(logical::graph::articulation_points(star), (u32 {0}));
  EXPECT_EQ(logical::graph::bridges(star), (u32 {0, 2}));
  const graph cycle(4, {{0, 1}, {1, 2}, {2, 3}, {3, 0}});
  EXPECT(logical::graph::articulation_points(cycle).empty());
  EXPECT(logical::graph::bridges(cycle).empty());
  EXPECT(logical::graph::bridges(graph {}).empty());
  EXPECT(logical::graph::articulation_points(graph(2, {{0, 0}})).empty());
}

TEST(graph_cut_structure_long_path)
{
  // A path of 50000 vertices: Tarjan's low-link walk keeps one frame per open vertex in a vector.
  constexpr std::uint32_t n {50000};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const graph g(n, edges);
  const auto  both {logical::graph::articulation_points_and_bridges(g)};
  EXPECT_EQ(both.articulation_points.size(), n - 2);
  EXPECT_EQ(both.bridges.size(), n - 1);
}

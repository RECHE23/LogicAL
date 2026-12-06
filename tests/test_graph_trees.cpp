// Minimum spanning forests: Kruskal and Prim agree on the weight, with negative weights, parallel edges, self-loops and
// several components; ties go to the smaller edge index; an overflowing total is refused. A forest's weight is
// computed at compile time.

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::graph;
  using u32 = std::vector<std::uint32_t>;

  constexpr graph sample()
  {
    return {7, {{0, 1, 7}, {0, 3, 5}, {1, 2, 8}, {1, 3, 9}, {1, 4, 7}, {2, 4, 5}, {3, 4, 15}, {3, 5, 6}, {4, 5, 8},
              {4, 6, 9}, {5, 6, 11}}};
  }

  static_assert(logical::graph::kruskal(sample()).total_weight == 39);
  static_assert(logical::graph::prim(sample()).total_weight == 39);

  // Weights a byte apart: the low byte is constant, so the radix sort must skip it and still break ties by index.
  constexpr graph byte_apart()
  {
    return {3, {{0, 1, 256}, {1, 2, 0}}};
  }

  static_assert(logical::graph::kruskal(byte_apart()).total_weight == 256);
} // namespace

TEST(graph_kruskal)
{
  const auto forest {logical::graph::kruskal(sample())};
  EXPECT_EQ(forest.edges, (u32 {1, 5, 7, 0, 4, 9}));
  EXPECT_EQ(forest.total_weight, 39);
  EXPECT_EQ(logical::graph::minimum_spanning_forest(sample()).edges, forest.edges);
}

TEST(graph_prim)
{
  const auto forest {logical::graph::prim(sample())};
  EXPECT_EQ(forest.edges.size(), 6);
  EXPECT_EQ(forest.total_weight, 39);
  EXPECT_EQ(forest.edges.front(), 1);
}

TEST(graph_spanning_forest_shapes)
{
  // Two components, a self-loop, parallel edges of different weights, a negative weight.
  const graph g(6, {{0, 1, 4}, {0, 1, -2}, {1, 2, 3}, {2, 2, -9}, {3, 4, 1}, {4, 3, 1}});
  const auto  k    {logical::graph::kruskal(g)};
  const auto  p    {logical::graph::prim(g)};
  EXPECT_EQ(k.edges, (u32 {1, 4, 2}));
  EXPECT_EQ(k.total_weight, 2);
  EXPECT_EQ(p.total_weight, 2);
  EXPECT_EQ(p.edges.size(), 3);
  EXPECT(logical::graph::kruskal(graph {}).edges.empty());
  EXPECT_EQ(logical::graph::prim(graph(3, {})).total_weight, 0);
}

TEST(graph_kruskal_weight_order)
{
  // Equal weights keep the smaller index; a lighter edge still wins whatever its index.
  const graph tied(3, {{0, 1, 5}, {1, 2, 5}, {0, 2, 5}});
  EXPECT_EQ(logical::graph::kruskal(tied).edges, (u32 {0, 1}));
  // 0 then 256: one radix byte is constant. 1 then 1000: two bytes both vary.
  EXPECT_EQ(logical::graph::kruskal(byte_apart()).edges, (u32 {1, 0}));
  const graph wide(3, {{0, 1, 1}, {1, 2, 1000}, {0, 2, 1000}});
  EXPECT_EQ(logical::graph::kruskal(wide).edges, (u32 {0, 1}));
  EXPECT_EQ(logical::graph::kruskal(wide).total_weight, 1001);
  // The first endpoint's component is the smaller one, so union by size swaps.
  const graph swapped(4, {{2, 3, 1}, {0, 3, 2}, {0, 1, 3}});
  EXPECT_EQ(logical::graph::kruskal(swapped).edges, (u32 {0, 1, 2}));
  EXPECT_EQ(logical::graph::kruskal(swapped).total_weight, 6);
  const graph negative(4, {{0, 1, 4}, {1, 2, -5}, {2, 3, 1}});
  EXPECT_EQ(logical::graph::kruskal(negative).edges, (u32 {1, 2, 0}));
  EXPECT_EQ(logical::graph::kruskal(negative).total_weight, 0);
}

TEST(graph_spanning_forest_overflow)
{
  const std::int64_t huge {std::numeric_limits<std::int64_t>::max()};
  const graph        g(3, {{0, 1, huge}, {1, 2, huge}});
  EXPECT_THROWS(logical::graph::kruskal(g), std::out_of_range);
  EXPECT_THROWS(logical::graph::prim(g), std::out_of_range);
}

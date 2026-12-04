// Vertex colourings: greedy in natural and given orders, DSATUR (two colours on bipartite graphs, where greedy may need
// more; an odd wheel's four), the check of a colouring, and the refusals (self-loops, orders that are not
// permutations). A DSATUR colouring runs at compile time.

#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::edge;
  using logical::graph::graph;
  using logical::graph::no_vertex;
  using u32 = std::vector<std::uint32_t>;

  //! \brief The "crown" on 2k vertices: u_i adjacent to v_j for i ≠ j, ordered u0 v0 u1 v1 … (greedy's worst case).
  constexpr graph crown(std::uint32_t k)
  {
    std::vector<edge> edges;
    for (std::uint32_t i {0}; i < k; ++i) {
      for (std::uint32_t j {0}; j < k; ++j) {
        if (i != j) {
          edges.emplace_back(2 * i, (2 * j) + 1);
        }
      }
    }
    return {2 * std::size_t {k}, edges};
  }

  static_assert(logical::graph::dsatur_coloring(crown(5)).color_count == 2);
  static_assert(logical::graph::greedy_coloring(crown(5)).color_count == 5);

  //! \brief The wheel: a hub joined to a rim cycle of \p rim vertices.
  graph wheel(std::uint32_t rim)
  {
    std::vector<edge> edges;
    for (std::uint32_t i {0}; i < rim; ++i) {
      edges.emplace_back(rim, i);
      edges.emplace_back(i, (i + 1) % rim);
    }
    return {std::size_t {rim} + 1, edges};
  }
} // namespace

TEST(graph_greedy_coloring)
{
  const auto c {logical::graph::greedy_coloring(crown(4))};
  EXPECT_EQ(c.color_count, 4);
  EXPECT(logical::graph::is_proper_coloring(crown(4), c.color));
  const u32  order   {0, 2, 4, 6, 1, 3, 5, 7};
  const auto ordered {logical::graph::greedy_coloring(crown(4), order)};
  EXPECT_EQ(ordered.color_count, 2);
  EXPECT(logical::graph::is_proper_coloring(crown(4), ordered.color));
  const graph parallel(2, {{0, 1}, {1, 0}});
  EXPECT_EQ(logical::graph::greedy_coloring(parallel).color, (u32 {0, 1}));
  EXPECT_EQ(logical::graph::greedy_coloring(graph {}).color_count, 0);
  // Vertex 3 has one neighbour, of colour 2: a colour past what its own degree could block.
  const graph tail(4, {{0, 1}, {1, 2}, {2, 0}, {2, 3}});
  EXPECT_EQ(logical::graph::greedy_coloring(tail).color, (u32 {0, 1, 2, 0}));
}

TEST(graph_dsatur_coloring)
{
  const auto odd {logical::graph::dsatur_coloring(wheel(5))};
  EXPECT_EQ(odd.color_count, 4);
  EXPECT(logical::graph::is_proper_coloring(wheel(5), odd.color));
  const auto even {logical::graph::dsatur_coloring(wheel(6))};
  EXPECT_EQ(even.color_count, 3);
  EXPECT(logical::graph::is_proper_coloring(wheel(6), even.color));
  const auto bipartite {logical::graph::dsatur_coloring(crown(6))};
  EXPECT_EQ(bipartite.color_count, 2);
  EXPECT_EQ(logical::graph::dsatur_coloring(graph(3, {})).color, (u32 {0, 0, 0}));
}

TEST(graph_is_proper_coloring)
{
  const graph triangle(3, {{0, 1}, {1, 2}, {2, 0}});
  EXPECT(logical::graph::is_proper_coloring(triangle, u32 {0, 1, 2}));
  EXPECT(!logical::graph::is_proper_coloring(triangle, u32 {0, 1, 0}));
  EXPECT(!logical::graph::is_proper_coloring(triangle, u32 {0, 1, no_vertex}));
  EXPECT(!logical::graph::is_proper_coloring(graph(1, {{0, 0}}), u32 {0}));
  EXPECT_THROWS(logical::graph::is_proper_coloring(triangle, u32 {0, 1}), std::invalid_argument);
}

TEST(graph_coloring_refusals)
{
  const graph loop(2, {{0, 1}, {1, 1}});
  EXPECT_THROWS(logical::graph::greedy_coloring(loop), std::invalid_argument);
  EXPECT_THROWS(logical::graph::dsatur_coloring(loop), std::invalid_argument);
  const graph g(3, {{0, 1}});
  EXPECT_THROWS(logical::graph::greedy_coloring(g, u32 {0, 1}), std::invalid_argument);
  EXPECT_THROWS(logical::graph::greedy_coloring(g, u32 {0, 1, 1}), std::invalid_argument);
  EXPECT_THROWS(logical::graph::greedy_coloring(g, u32 {0, 1, 3}), std::invalid_argument);
}

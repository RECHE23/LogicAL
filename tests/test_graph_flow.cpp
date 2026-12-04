// Maximum flow and minimum cut: a classic network, conservation and capacity of the flow returned, the cut's weight
// equal to the flow's value, undirected edges carrying flow either way, parallel edges and self-loops, an unreachable
// sink, and the refusals (source equal to sink, a negative capacity, an overflowing flow). A flow's value is computed
// at compile time.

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
  using u32 = std::vector<std::uint32_t>;

  constexpr digraph network()
  {
    return {6, {{0, 1, 16}, {0, 2, 13}, {1, 2, 10}, {2, 1, 4}, {1, 3, 12}, {3, 2, 9}, {2, 4, 14}, {4, 3, 7},
              {3, 5, 20}, {4, 5, 4}}};
  }

  static_assert(logical::graph::max_flow(network(), 0, 5).value == 23);

  //! \brief Whether \p result is a feasible flow of its value whose cut has that capacity.
  template <bool Directed>
  bool certified(const logical::graph::basic_graph<Directed>& g,
                 std::uint32_t                                s,
                 std::uint32_t                                t,
                 const logical::graph::flow_result&           result)
  {
    std::vector<std::int64_t> net(g.vertex_count(), 0);
    for (std::size_t i {0}; i < g.edge_count(); ++i) {
      const edge&        e {g.edges()[i]};
      const std::int64_t f {result.flow[i]};
      if (f > e.weight || (Directed ? f < 0 : f < -e.weight)) {
        return false;
      }
      net[e.source] -= f;
      net[e.target] += f;
    }
    for (std::size_t v {0}; v < g.vertex_count(); ++v) {
      if (v != s && v != t && net[v] != 0) {
        return false;
      }
    }
    std::int64_t cut {0};
    for (const std::uint32_t i : result.cut) {
      cut += g.edges()[i].weight;
    }
    return net[t] == result.value && cut == result.value;
  }
} // namespace

TEST(graph_max_flow_directed)
{
  const auto result {logical::graph::max_flow(network(), 0, 5)};
  EXPECT_EQ(result.value, 23);
  EXPECT(certified(network(), 0, 5, result));
  EXPECT_EQ(result.source_side, (u32 {0, 1, 2, 4}));
  EXPECT_EQ(result.cut, (u32 {4, 7, 9}));
}

TEST(graph_max_flow_undirected)
{
  const graph g(4,   {{0, 1, 3}, {1, 3, 2}, {0, 2, 2}, {2, 1, 5}, {2, 3, 3}, {3, 3, 8}});
  const auto  result {logical::graph::max_flow(g, 0, 3)};
  EXPECT_EQ(result.value, 5);
  EXPECT(certified(g, 0, 3, result));
  const auto reverse {logical::graph::max_flow(g, 3, 0)};
  EXPECT_EQ(reverse.value, 5);
  EXPECT(certified(g, 3, 0, reverse));
}

TEST(graph_max_flow_shapes)
{
  const digraph parallel(2, {{0, 1, 2}, {0, 1, 3}, {1, 1, 4}, {1, 0, 9}});
  const auto    both        {logical::graph::max_flow(parallel, 0, 1)};
  EXPECT_EQ(both.value, 5);
  EXPECT(certified(parallel, 0, 1, both));
  const digraph cut_off(3, {{0, 1, 4}, {2, 1, 1}});
  const auto    none       {logical::graph::max_flow(cut_off, 0, 2)};
  EXPECT_EQ(none.value, 0);
  EXPECT_EQ(none.source_side, (u32 {0, 1}));
  EXPECT(none.cut.empty());
  // Both arcs of the one path saturate together.
  const digraph twice(3, {{0, 1, 4}, {1, 2, 4}});
  const auto    equal    {logical::graph::max_flow(twice, 0, 2)};
  EXPECT_EQ(equal.value, 4);
  EXPECT_EQ(equal.cut, (u32 {0}));
  const auto zero {logical::graph::max_flow(digraph(2, {{0, 1, 0}}), 0, 1)};
  EXPECT_EQ(zero.value, 0);
  EXPECT_EQ(zero.cut, (u32 {0}));
}

TEST(graph_max_flow_refusals)
{
  EXPECT_THROWS(logical::graph::max_flow(network(), 2, 2), std::invalid_argument);
  EXPECT_THROWS(logical::graph::max_flow(network(), 6, 2), std::out_of_range);
  EXPECT_THROWS(logical::graph::max_flow(network(), 0, 6), std::out_of_range);
  EXPECT_THROWS(logical::graph::max_flow(digraph(2, {{0, 1, -1}}), 0, 1), std::invalid_argument);
  EXPECT_THROWS(logical::graph::max_flow(graph(2, {{0, 1, -1}}), 0, 1), std::invalid_argument);
  EXPECT_THROWS(logical::graph::max_flow(graph(2, {{0, 1, 1}}), 1, 1), std::invalid_argument);
  const std::int64_t huge {std::numeric_limits<std::int64_t>::max()};
  EXPECT_THROWS(logical::graph::max_flow(digraph(2, {{0, 1, huge}, {0, 1, huge}}), 0, 1), std::out_of_range);
  EXPECT_THROWS(logical::graph::max_flow(graph(3, {{0, 1, huge}, {0, 2, huge}, {2, 1, 1}}), 0, 1), std::out_of_range);
}

TEST(graph_max_flow_long_path)
{
  // Dinic on a directed path of 50000 unit-capacity arcs: the blocking-flow walk uses an explicit path vector.
  constexpr std::uint32_t n {50001};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v, 1);
  }
  const digraph g(n, edges);
  const auto    result {logical::graph::max_flow(g, 0, n - 1)};
  EXPECT_EQ(result.value, 1);
  EXPECT(certified(g, 0, n - 1, result));
}

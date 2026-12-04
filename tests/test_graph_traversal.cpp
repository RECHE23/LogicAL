// Walks over a graph: breadth-first order, distances and tree; depth-first preorder from a vertex and over the whole
// graph, on a path long enough to overflow a recursive walk; connected, weakly and strongly connected components;
// topological order and its refusal of cycles; bipartition with a two-colouring or an odd cycle. The strongly
// connected components of a 10-vertex digraph are computed at compile time, and a topological order is frozen.

#include <cstdint>
#include <optional>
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

  // Three cycles of different lengths chained one way, a two-cycle and a lone arc.
  constexpr digraph ten_vertices()
  {
    return {10, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {3, 4}, {4, 5}, {5, 3}, {5, 6}, {6, 7}, {7, 6}, {8, 9}, {9, 9}}};
  }

  constexpr bool ten_vertex_components()
  {
    const auto  scc {logical::graph::strongly_connected_components(ten_vertices())};
    const auto& l   {scc.label};
    // Reverse topological order: the sink {6, 7} before {3, 4, 5} before {0, 1, 2}; {9} before {8}.
    return scc.count == 5 && l[0] == l[1] && l[1] == l[2] && l[3] == l[4] && l[4] == l[5] && l[6] == l[7]
           && l[6] < l[3] && l[3] < l[0] && l[9] < l[8];
  }

  static_assert(ten_vertex_components());

  constexpr auto frozen_order {logical::freeze <[] {
                                 return logical::graph::topological_order(digraph(6, {{5, 2}, {5, 0}, {4, 0}, {4, 1}, {2, 3}, {3, 1}})).value();
                               } > ()};
  static_assert(frozen_order.size() == 6 && frozen_order[0] == 4 && frozen_order[1] == 5);

  //! \brief Whether \p order puts the tail of every arc of \p g before its head.
  bool respects(const digraph& g,
                const u32&     order)
  {
    std::vector<std::size_t> at(g.vertex_count(), 0);
    for (std::size_t k {0}; k < order.size(); ++k) {
      at[order[k]] = k;
    }
    for (const edge& e : g.edges()) {
      if (at[e.source] >= at[e.target]) {
        return false;
      }
    }
    return order.size() == g.vertex_count();
  }
} // namespace

TEST(graph_bfs)
{
  const graph g(6, {{0, 1}, {0, 2}, {1, 3}, {2, 3}, {3, 4}});
  const auto  walk {logical::graph::bfs(g, 0)};
  EXPECT_EQ(walk.order, (u32 {0, 1, 2, 3, 4}));
  EXPECT_EQ(walk.distance, (std::vector<std::int64_t> {0, 1, 1, 2, 3, unreachable}));
  EXPECT_EQ(walk.parent, (u32 {no_vertex, 0, 0, 1, 3, no_vertex}));
  const auto from_five {logical::graph::bfs(g, 5)};
  EXPECT_EQ(from_five.order, (u32 {5}));
  EXPECT_THROWS(logical::graph::bfs(g, 6), std::out_of_range);
  const digraph d(3, {{1, 0}, {0, 2}});
  EXPECT_EQ(logical::graph::bfs(d, 0).order, (u32 {0, 2}));
}

TEST(graph_dfs)
{
  const graph g(7, {{0, 1}, {0, 2}, {1, 3}, {3, 2}, {2, 4}, {5, 6}});
  EXPECT_EQ(logical::graph::dfs_order(g, 0), (u32 {0, 1, 3, 2, 4}));
  EXPECT_EQ(logical::graph::dfs_order(g), (u32 {0, 1, 3, 2, 4, 5, 6}));
  EXPECT_EQ(logical::graph::dfs_order(g, 6), (u32 {6, 5}));
  EXPECT_THROWS(logical::graph::dfs_order(g, 7), std::out_of_range);
  const digraph d(3, {{2, 1}, {1, 0}});
  EXPECT_EQ(logical::graph::dfs_order(d), (u32 {0, 1, 2}));
  EXPECT(logical::graph::dfs_order(graph {}).empty());
}

TEST(graph_dfs_long_path)
{
  // A path of 50000 vertices: a recursive walk would exhaust a 1 MiB call stack far sooner.
  constexpr std::uint32_t n {50000};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const digraph d(n, edges);
  const u32     order {logical::graph::dfs_order(d, 0)};
  EXPECT_EQ(order.size(), n);
  EXPECT_EQ(order.back(), n - 1);
  const auto scc {logical::graph::strongly_connected_components(d)};
  EXPECT_EQ(scc.count, n);
}

TEST(graph_components)
{
  const graph g(7, {{4, 1}, {1, 6}, {3, 2}, {5, 5}});
  const auto  cc   {logical::graph::connected_components(g)};
  EXPECT_EQ(cc.count, 4);
  EXPECT_EQ(cc.label, (u32 {0, 1, 2, 2, 1, 3, 1}));
  const digraph d(4, {{0, 1}, {2, 1}});
  const auto    weak {logical::graph::weakly_connected_components(d)};
  EXPECT_EQ(weak.count, 2);
  EXPECT_EQ(weak.label, (u32 {0, 0, 0, 1}));
  EXPECT_EQ(logical::graph::connected_components(graph {}).count, 0);
}

TEST(graph_strongly_connected_components)
{
  const digraph g   {ten_vertices()};
  const auto    scc {logical::graph::strongly_connected_components(g)};
  EXPECT_EQ(scc.count, 5);
  // Every arc between components goes from a higher number to a lower one.
  for (const edge& e : g.edges()) {
    EXPECT(scc.label[e.source] >= scc.label[e.target]);
  }
  const digraph dag(3, {{0, 1}, {1, 2}, {0, 2}});
  EXPECT_EQ(logical::graph::strongly_connected_components(dag).label, (u32 {2, 1, 0}));
}

TEST(graph_topological_order)
{
  const digraph dag(5, {{0, 2}, {1, 2}, {2, 3}, {0, 4}, {4, 3}, {0, 2}});
  const auto    order  {logical::graph::topological_order(dag)};
  EXPECT(order.has_value());
  EXPECT(respects(dag, *order));
  EXPECT_EQ(*order, (u32 {0, 1, 4, 2, 3}));
  EXPECT(!logical::graph::topological_order(digraph(3, {{0, 1}, {1, 2}, {2, 0}})).has_value());
  EXPECT(!logical::graph::topological_order(digraph(2, {{1, 1}})).has_value());
  EXPECT(logical::graph::topological_order(digraph {})->empty());
  EXPECT_EQ(frozen_order.size(), 6);
}

TEST(graph_bipartition)
{
  const graph even(6, {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}});
  const auto  yes     {logical::graph::bipartition(even)};
  EXPECT(yes.bipartite);
  EXPECT_EQ(yes.side, (std::vector<std::uint8_t> {0, 1, 0, 1, 0, 1}));
  EXPECT(yes.odd_cycle.empty());

  const graph pentagon(6, {{5, 0}, {0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 0}});
  const auto  no          {logical::graph::bipartition(pentagon)};
  EXPECT(!no.bipartite);
  EXPECT(no.side.empty());
  EXPECT_EQ(no.odd_cycle.size(), 5);
  // Consecutive vertices of the witness, the last with the first, are adjacent.
  for (std::size_t k {0}; k < no.odd_cycle.size(); ++k) {
    const std::uint32_t a        {no.odd_cycle[k]};
    const std::uint32_t b        {no.odd_cycle[(k + 1) % no.odd_cycle.size()]};
    bool                adjacent {false};
    for (const std::uint32_t w : pentagon.neighbors(a)) {
      adjacent = adjacent || w == b;
    }
    EXPECT(adjacent);
  }

  const auto loop {logical::graph::bipartition(graph(3, {{0, 1}, {2, 2}}))};
  EXPECT(!loop.bipartite);
  EXPECT_EQ(loop.odd_cycle, (u32 {2}));

  const auto triangle {logical::graph::bipartition(graph(3, {{0, 1}, {1, 2}, {2, 0}}))};
  EXPECT_EQ(triangle.odd_cycle.size(), 3);
  EXPECT(logical::graph::bipartition(graph {}).bipartite);
}

TEST(graph_bipartition_and_topo_long_path)
{
  // A path of 50000 vertices: bipartition's BFS and Kahn's topological order stay on the heap.
  constexpr std::uint32_t n {50000};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const graph   undirected(n, edges);
  const digraph directed(n, edges);
  const auto    parts {logical::graph::bipartition(undirected)};
  EXPECT(parts.bipartite);
  EXPECT_EQ(parts.side[0], 0);
  EXPECT_EQ(parts.side[1], 1);
  EXPECT_EQ(parts.side[n - 1], static_cast<std::uint8_t>((n - 1) % 2));
  const auto order {logical::graph::topological_order(directed)};
  EXPECT(order.has_value());
  EXPECT_EQ(order->size(), n);
  EXPECT_EQ(order->front(), 0);
  EXPECT_EQ(order->back(), n - 1);
}

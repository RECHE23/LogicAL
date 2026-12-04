// The graph representation and the union–find: compressed sparse rows built from an edge list (arcs in edge order,
// both arcs of an undirected edge, self-loops and parallel edges kept), the accessors and their refusals, transpose
// and the underlying graph; the disjoint-set forest's merges, sizes and refusals; both at compile time.

#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::digraph;
  using logical::graph::edge;
  using logical::graph::graph;
  using logical::graph::union_find;

  template <typename Span>
  std::vector<typename Span::value_type> as_vector(Span s)
  {
    return {s.begin(), s.end()};
  }

  // The CSR layout, read during compilation.
  constexpr bool csr_layout()
  {
    const graph g(3,   {{0, 1, 4}, {1, 2, 5}, {2, 2, 6}});
    const auto  around {g.neighbors(2)};
    return g.vertex_count() == 3 && g.arc_count() == 6 && g.degree(2) == 3 && around[0] == 1 && around[1] == 2
           && around[2] == 2 && g.arc_weights(2)[0] == 5 && g.arc_edges(2)[2] == 2;
  }

  static_assert(csr_layout());

  constexpr std::size_t merged_sets()
  {
    union_find sets(10);
    for (std::uint32_t i {0}; i + 2 < 10; i += 2) {
      sets.unite(i, i + 2);
    }
    return (sets.set_count() * 100) + sets.set_size(4);
  }

  static_assert(merged_sets() == 605);
} // namespace

TEST(graph_basic_empty)
{
  const graph g;
  EXPECT_EQ(g.vertex_count(), 0);
  EXPECT_EQ(g.edge_count(), 0);
  EXPECT_EQ(g.arc_count(), 0);
  EXPECT_THROWS(g.neighbors(0), std::out_of_range);
  const digraph d(3, {});
  EXPECT_EQ(d.vertex_count(), 3);
  EXPECT_EQ(d.degree(1), 0);
  EXPECT(d.neighbors(2).empty());
}

TEST(graph_basic_directed_csr)
{
  const digraph d(4, {{0, 1, 3}, {2, 0, -1}, {0, 3, 7}, {0, 1, 2}, {3, 3, 0}});
  EXPECT(digraph::directed);
  EXPECT_EQ(d.edge_count(), 5);
  EXPECT_EQ(d.arc_count(), 5);
  EXPECT_EQ(d.degree(0), 3);
  EXPECT_EQ(as_vector(d.neighbors(0)), (std::vector<std::uint32_t> {1, 3, 1}));
  EXPECT_EQ(as_vector(d.arc_weights(0)), (std::vector<std::int64_t> {3, 7, 2}));
  EXPECT_EQ(as_vector(d.arc_edges(0)), (std::vector<std::uint32_t> {0, 2, 3}));
  EXPECT_EQ(as_vector(d.neighbors(3)), (std::vector<std::uint32_t> {3}));
  EXPECT_EQ(d.degree(1), 0);
  EXPECT(d.edges()[1] == (edge {2, 0, -1}));
  EXPECT_THROWS(d.arc_weights(4), std::out_of_range);
  EXPECT_THROWS(d.arc_edges(4), std::out_of_range);
  EXPECT_THROWS(d.degree(4), std::out_of_range);
}

TEST(graph_basic_undirected_csr)
{
  const graph g(3, {{0, 1}, {1, 2, 9}, {1, 1}});
  EXPECT(!graph::directed);
  EXPECT_EQ(g.arc_count(), 6);
  EXPECT_EQ(as_vector(g.neighbors(1)), (std::vector<std::uint32_t> {0, 2, 1, 1}));
  EXPECT_EQ(as_vector(g.arc_edges(1)), (std::vector<std::uint32_t> {0, 1, 2, 2}));
  EXPECT_EQ(as_vector(g.arc_weights(2)), (std::vector<std::int64_t> {9}));
  EXPECT_EQ(g.degree(1), 4);
  EXPECT_EQ(g.edges()[0].weight, 1);
  const edge e;
  EXPECT_EQ(e.source, 0);
  EXPECT_EQ(e.target, 0);
  EXPECT_EQ(e.weight, 1);
}

TEST(graph_basic_refusals)
{
  EXPECT_THROWS(digraph(2, {{0, 2}}), std::out_of_range);
  EXPECT_THROWS(graph(2, {{5, 0}}), std::out_of_range);
  EXPECT_THROWS(digraph(2, {{3, 0}}), std::out_of_range);
  EXPECT_THROWS(graph(2, {{0, 3}}), std::out_of_range);
  EXPECT_THROWS(digraph(0xFFFFFFFFULL, {}), std::length_error);
  EXPECT_THROWS(graph(0xFFFFFFFFULL, {}), std::length_error);
}

TEST(graph_basic_transpose_and_underlying)
{
  const digraph d(3, {{0, 1, 4}, {1, 2, 5}});
  const digraph t    {logical::graph::transpose(d)};
  EXPECT_EQ(t.edge_count(), 2);
  EXPECT(t.edges()[0] == (edge {1, 0, 4}));
  EXPECT_EQ(as_vector(t.neighbors(2)), (std::vector<std::uint32_t> {1}));
  const graph u {logical::graph::underlying(d)};
  EXPECT_EQ(u.arc_count(), 4);
  EXPECT_EQ(as_vector(u.neighbors(1)), (std::vector<std::uint32_t> {0, 2}));
}

TEST(graph_union_find)
{
  union_find sets(6);
  EXPECT_EQ(sets.element_count(), 6);
  EXPECT_EQ(sets.set_count(), 6);
  EXPECT(sets.unite(0, 1));
  EXPECT(sets.unite(2, 3));
  EXPECT(sets.unite(3, 1));
  EXPECT(!sets.unite(0, 2));
  EXPECT(sets.same(0, 3));
  EXPECT(!sets.same(0, 4));
  EXPECT_EQ(sets.set_size(2), 4);
  EXPECT_EQ(sets.set_size(5), 1);
  EXPECT_EQ(sets.set_count(), 3);
  EXPECT(sets.unite(5, 0)); // the smaller set joins the larger
  EXPECT_EQ(sets.find(5), sets.find(1));
  EXPECT_THROWS(sets.find(6), std::out_of_range);
  EXPECT_THROWS(sets.unite(0, 9), std::out_of_range);
  EXPECT_THROWS(union_find(0xFFFFFFFFULL), std::length_error);
  const union_find none;
  EXPECT_EQ(none.element_count(), 0);
  EXPECT_EQ(none.set_count(), 0);
}

TEST(graph_union_find_long_chain)
{
  // Path halving keeps a long chain of merges shallow; every element ends in one set.
  constexpr std::uint32_t n {50000};
  union_find              sets(n);
  for (std::uint32_t i {1}; i < n; ++i) {
    sets.unite(i - 1, i);
  }
  EXPECT_EQ(sets.set_count(), 1);
  EXPECT_EQ(sets.set_size(n - 1), n);
}

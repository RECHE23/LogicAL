// Transitive closure: a vertex reaches itself only on a cycle or a self-loop; chains of components; agreement with a
// breadth-first search from every vertex on random digraphs. A closure is computed at compile time.

#include <cstdint>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::digraph;
  using logical::graph::edge;

  constexpr bool compile_time_closure()
  {
    const auto reach {logical::graph::transitive_closure(digraph(4, {{0, 1}, {1, 2}, {2, 1}, {3, 3}}))};
    return reach[0].count() == 2 && !reach[0].test(0) && reach[1].test(1) && reach[3].count() == 1
           && !reach[2].test(0);
  }

  static_assert(compile_time_closure());
} // namespace

TEST(graph_transitive_closure)
{
  const digraph chain(5, {{0, 1}, {1, 2}, {2, 3}, {3, 2}, {4, 4}});
  const auto    reach    {logical::graph::transitive_closure(chain)};
  EXPECT_EQ(reach.size(), 5);
  EXPECT(!reach[0].test(0));
  EXPECT(reach[0].test(3));
  EXPECT_EQ(reach[0].count(), 3);
  EXPECT(!reach[1].test(1));
  EXPECT(reach[2].test(2));
  EXPECT(reach[3].test(3));
  EXPECT_EQ(reach[4].count(), 1);
  EXPECT(logical::graph::transitive_closure(digraph {}).empty());
}

TEST(graph_transitive_closure_random)
{
  for (std::uint64_t seed {0}; seed < 30; ++seed) {
    logical::splitmix64 rng {seed};
    const std::uint32_t n   {static_cast<std::uint32_t>(1 + rng.below(70))};
    std::vector<edge>   edges;
    const std::uint64_t m   {rng.below(2 * std::uint64_t {n})};
    for (std::uint64_t k {0}; k < m; ++k) {
      edges.emplace_back(static_cast<std::uint32_t>(rng.below(n)), static_cast<std::uint32_t>(rng.below(n)));
    }
    const digraph g(n, edges);
    const auto    reach {logical::graph::transitive_closure(g)};
    for (std::uint32_t v {0}; v < n; ++v) {
      // The vertices reached by a non-empty path: those a breadth-first search reaches from v's successors.
      std::vector<bool> seen(n, false);
      for (const std::uint32_t w : g.neighbors(v)) {
        for (const std::uint32_t x : logical::graph::bfs(g, w).order) {
          seen[x] = true;
        }
      }
      for (std::uint32_t w {0}; w < n; ++w) {
        EXPECT_EQ(reach[v].test(w), seen[w]);
      }
    }
  }
}

TEST(graph_transitive_closure_long_path)
{
  // A path of 1500 vertices (reachability bitsets are Θ(n²)): Tarjan and the component unions stay iterative; a
  // recursive SCC walk would already exhaust a 1 MiB stack at far smaller n.
  constexpr std::uint32_t n {1500};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const auto reach {logical::graph::transitive_closure(digraph(n, edges))};
  EXPECT_EQ(reach.size(), n);
  EXPECT_EQ(reach[0].count(), n - 1);
  EXPECT(reach[0].test(n - 1));
  EXPECT(!reach[0].test(0));
  EXPECT_EQ(reach[n - 1].count(), 0);
}

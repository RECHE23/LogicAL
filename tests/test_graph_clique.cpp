// Maximum clique: small graphs with a known clique number, self-loops and parallel edges ignored, graphs without
// edges, a random graph checked against an exhaustive search, a dense graph whose search exhausts a small budget, and
// a large sparse graph whose degeneracy keeps every search small. A clique is found at compile time.

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <limits>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::edge;
  using logical::graph::graph;
  using u32 = std::vector<std::uint32_t>;

  constexpr graph two_triangles_and_k4()
  {
    return {9, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {3, 4}, {4, 2}, {5, 6}, {5, 7}, {5, 8}, {6, 7}, {6, 8}, {7, 8}}};
  }

  constexpr bool compile_time_clique()
  {
    const auto found {logical::graph::maximum_clique(two_triangles_and_k4())};
    return found.optimal && found.clique.size() == 4 && found.clique[0] == 5 && found.clique[3] == 8;
  }

  static_assert(compile_time_clique());

  //! \brief A random graph G(n, p) with p = num / 64, from a fixed seed.
  graph random_graph(std::uint32_t n,
                     std::uint64_t num,
                     std::uint64_t seed)
  {
    logical::splitmix64 rng {seed};
    std::vector<edge>   edges;
    for (std::uint32_t a {0}; a < n; ++a) {
      for (std::uint32_t b {a + 1}; b < n; ++b) {
        if (rng.below(64) < num) {
          edges.emplace_back(a, b);
        }
      }
    }
    return {n, edges};
  }

  //! \brief The clique number by trying every subset (n ≤ 16).
  std::size_t brute_force_clique(const graph& g)
  {
    const std::size_t          n {g.vertex_count()};
    std::vector<std::uint32_t> mask(n, 0);
    for (const edge& e : g.edges()) {
      mask[e.source] |= 1U << e.target;
      mask[e.target] |= 1U << e.source;
    }
    std::size_t best {0};
    for (std::uint32_t subset {0}; subset < (1U << n); ++subset) {
      bool clique {true};
      for (std::size_t v {0}; v < n && clique; ++v) {
        if ((subset >> v) & 1U) {
          clique = ((subset & ~(1U << v)) & ~mask[v]) == 0;
        }
      }
      if (clique) {
        best = std::max<std::size_t>(best, static_cast<std::size_t>(std::popcount(subset)));
      }
    }
    return best;
  }

  //! \brief Whether \p vertices are pairwise adjacent in \p g.
  bool is_clique(const graph& g,
                 const u32&   vertices)
  {
    for (const std::uint32_t a : vertices) {
      for (const std::uint32_t b : vertices) {
        bool adjacent {a == b};
        for (const std::uint32_t w : g.neighbors(a)) {
          adjacent = adjacent || w == b;
        }
        if (!adjacent) {
          return false;
        }
      }
    }
    return true;
  }
} // namespace

TEST(graph_maximum_clique_small)
{
  const auto found {logical::graph::maximum_clique(two_triangles_and_k4())};
  EXPECT_EQ(found.clique, (u32 {5, 6, 7, 8}));
  EXPECT(found.optimal);
  EXPECT(found.nodes > 0);
  EXPECT_EQ(logical::graph::maximum_clique(graph {}).clique.size(), 0);
  EXPECT_EQ(logical::graph::maximum_clique(graph(3, {})).clique, (u32 {0}));
  const graph loops(3, {{0, 0}, {0, 1}, {1, 0}, {2, 2}});
  EXPECT_EQ(logical::graph::maximum_clique(loops).clique, (u32 {0, 1}));
}

TEST(graph_maximum_clique_random)
{
  for (std::uint64_t seed {0}; seed < 40; ++seed) {
    const graph g     {random_graph(13, 8 + ((seed % 6) * 9), seed)};
    const auto  found {logical::graph::maximum_clique(g)};
    EXPECT(found.optimal);
    EXPECT(is_clique(g, found.clique));
    EXPECT_EQ(found.clique.size(), brute_force_clique(g));
  }
}

TEST(graph_maximum_clique_budget)
{
  const graph g       {random_graph(60, 40, 7)};
  const auto  limited {logical::graph::maximum_clique(g, 20)};
  EXPECT(!limited.optimal);
  EXPECT(is_clique(g, limited.clique));
  const auto none {logical::graph::maximum_clique(g, 0)};
  EXPECT(!none.optimal);
  EXPECT(none.clique.empty());
  const auto full {logical::graph::maximum_clique(g)};
  EXPECT(full.optimal);
  EXPECT(full.clique.size() >= limited.clique.size());
  // A stop flag: unset, the search runs to its end; set, it stops at once, unproved.
  std::atomic<bool> stop    {false};
  const auto        watched {logical::graph::maximum_clique(g, std::numeric_limits<std::uint64_t>::max(), &stop)};
  EXPECT(watched.optimal);
  EXPECT_EQ(watched.clique, full.clique);
  stop.store(true);
  const auto stopped {logical::graph::maximum_clique(g, std::numeric_limits<std::uint64_t>::max(), &stop)};
  EXPECT(!stopped.optimal);
  EXPECT_EQ(stopped.nodes, 0);
}

TEST(graph_maximum_clique_sparse)
{
  // 200000 vertices on a ring with chords two apart: every search is over four later neighbours at most.
  constexpr std::uint32_t n {200000};
  std::vector<edge>       edges;
  for (std::uint32_t v {0}; v < n; ++v) {
    edges.emplace_back(v, (v + 1) % n);
    edges.emplace_back(v, (v + 2) % n);
  }
  const graph g(n, edges);
  const auto  found {logical::graph::maximum_clique(g)};
  EXPECT(found.optimal);
  EXPECT_EQ(found.clique.size(), 3);
}

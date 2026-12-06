// Maximum matchings: Hopcroft–Karp on bipartite adjacency lists (perfect, deficient, repeated entries, empty sides,
// the augmenting paths the greedy phase misses, the refusals) and Edmonds' blossom algorithm on general graphs (odd
// cycles, blossoms within blossoms, self-loops, the Petersen graph's perfect matching). Both run at compile time.

#include <algorithm>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::edge;
  using logical::graph::graph;
  using logical::graph::no_vertex;
  using u32       = std::vector<std::uint32_t>;
  using adjacency = std::vector<std::vector<std::uint32_t>>;

  constexpr std::size_t bipartite_size()
  {
    const adjacency lists {{0, 1}, {0}, {1, 2}, {2, 3}, {3}};
    return logical::graph::hopcroft_karp(5, 4, lists).size;
  }

  static_assert(bipartite_size() == 4);

  constexpr graph petersen()
  {
    return {10, {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 0}, {0, 5}, {1, 6}, {2, 7}, {3, 8}, {4, 9}, {5, 7}, {7, 9},
              {9, 6}, {6, 8}, {8, 5}}};
  }

  static_assert(logical::graph::maximum_matching(petersen()).size == 5);

  //! \brief Whether \p left_mate and \p right_mate describe the same matching of \p size pairs along \p lists.
  bool valid_bipartite(const adjacency&                          lists,
                       const logical::graph::bipartite_matching& m)
  {
    std::size_t pairs {0};
    for (std::size_t u {0}; u < m.left_mate.size(); ++u) {
      const std::uint32_t v {m.left_mate[u]};
      if (v == no_vertex) {
        continue;
      }
      bool listed {false};
      for (const std::uint32_t w : lists[u]) {
        listed = listed || w == v;
      }
      if (!listed || m.right_mate[v] != u) {
        return false;
      }
      ++pairs;
    }
    return pairs == m.size;
  }

  //! \brief Whether \p m is a matching of \p g with `m.size` edges.
  bool valid_general(const graph&                    g,
                     const logical::graph::matching& m)
  {
    std::size_t ends {0};
    for (std::uint32_t v {0}; v < g.vertex_count(); ++v) {
      const std::uint32_t w {m.mate[v]};
      if (w == no_vertex) {
        continue;
      }
      bool adjacent {false};
      for (const std::uint32_t x : g.neighbors(v)) {
        adjacent = adjacent || x == w;
      }
      if (!adjacent || w == v || m.mate[w] != v) {
        return false;
      }
      ++ends;
    }
    return ends == 2 * m.size;
  }

  //! \brief The size of a maximum matching by trying, for the lowest unmatched vertex, every partner (n ≤ 12).
  std::size_t brute_force_matching(const std::vector<std::uint32_t>& mask,
                                   std::uint32_t                     free)
  {
    if (free == 0) {
      return 0;
    }
    const auto  v    {static_cast<std::uint32_t>(std::countr_zero(free))};
    const auto  rest {free & ~(1U << v)};
    std::size_t best {brute_force_matching(mask, rest)};
    for (std::uint32_t partners {mask[v] & rest}; partners != 0; partners &= partners - 1) {
      const auto w {static_cast<std::uint32_t>(std::countr_zero(partners))};
      best = std::max(best, 1 + brute_force_matching(mask, rest & ~(1U << w)));
    }
    return best;
  }
} // namespace

TEST(graph_hopcroft_karp)
{
  const adjacency lists {{0, 1}, {0}, {1, 2}, {2, 3}, {3}};
  const auto      m     {logical::graph::hopcroft_karp(5, 4, lists)};
  EXPECT_EQ(m.size, 4);
  EXPECT(valid_bipartite(lists, m));
  const adjacency crowded {{0, 0}, {0}, {0, 1}};
  const auto      c       {logical::graph::hopcroft_karp(3, 2, crowded)};
  EXPECT_EQ(c.size, 2);
  EXPECT(valid_bipartite(crowded, c));
  const adjacency chain {{0}, {0, 1}, {1, 2}, {2, 3}};
  EXPECT_EQ(logical::graph::hopcroft_karp(4, 4, chain).size, 4);
  EXPECT_EQ(logical::graph::hopcroft_karp(0, 3, {}).size, 0);
  const auto lonely {logical::graph::hopcroft_karp(2, 0, adjacency {{}, {}})};
  EXPECT_EQ(lonely.size, 0);
  EXPECT_EQ(lonely.left_mate, (u32 {no_vertex, no_vertex}));
}

TEST(graph_hopcroft_karp_warm_start)
{
  const adjacency lists {{0, 1}, {0}, {1, 2}, {2, 3}, {3}};
  // A full warm start is kept as it is.
  const auto full       {logical::graph::hopcroft_karp(5, 4, lists, u32 {1, 0, 2, 3, no_vertex})};
  EXPECT_EQ(full.size, 4);
  EXPECT_EQ(full.left_mate, (u32 {1, 0, 2, 3, no_vertex}));
  // Pairs no longer allowed, out of range, or on a right vertex already taken are dropped; the result is maximum.
  const auto stale {logical::graph::hopcroft_karp(5, 4, lists, u32 {0, 0, 7, 1, 3})};
  EXPECT_EQ(stale.size, 4);
  EXPECT(valid_bipartite(lists, stale));
  EXPECT_THROWS(logical::graph::hopcroft_karp(5, 4, lists, u32 {0}), std::invalid_argument);
}

TEST(graph_hopcroft_karp_refusals)
{
  EXPECT_THROWS(logical::graph::hopcroft_karp(2, 2, adjacency {{0}}), std::invalid_argument);
  EXPECT_THROWS(logical::graph::hopcroft_karp(1, 2, adjacency {{2}}), std::out_of_range);
  EXPECT_THROWS(logical::graph::hopcroft_karp(0xFFFFFFFFULL, 1, adjacency {}), std::length_error);
  EXPECT_THROWS(logical::graph::hopcroft_karp(1, 0xFFFFFFFFULL, adjacency {{}}), std::length_error);
}

TEST(graph_maximum_matching)
{
  const auto p {logical::graph::maximum_matching(petersen())};
  EXPECT_EQ(p.size, 5);
  EXPECT(valid_general(petersen(), p));
  // A triangle with a pendant at each corner: the greedy start must be undone through the blossom.
  const graph flower(6, {{0, 1}, {1, 2}, {2, 0}, {0, 3}, {1, 4}, {2, 5}});
  const auto  f         {logical::graph::maximum_matching(flower)};
  EXPECT_EQ(f.size, 3);
  EXPECT(valid_general(flower, f));
  const graph loops(3, {{0, 0}, {1, 1}, {1, 2}});
  const auto  l        {logical::graph::maximum_matching(loops)};
  EXPECT_EQ(l.size, 1);
  EXPECT_EQ(l.mate[0], no_vertex);
  EXPECT(valid_general(loops, l));
  EXPECT_EQ(logical::graph::maximum_matching(graph {}).size, 0);
}

TEST(graph_maximum_matching_blossom)
{
  // The pentagon b c d e a (0 1 2 3 4) with f (5) hanging from b. The greedy start matches b - c and d - e; the only
  // augmenting path from a, a e d c b f, runs round the odd cycle the other way, so the search must contract it.
  const graph g(6, {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 0}, {0, 5}});
  const auto  m    {logical::graph::maximum_matching(g)};
  EXPECT_EQ(m.size, 3);
  EXPECT(valid_general(g, m));
  EXPECT_EQ(m.mate[5], 0);
}

TEST(graph_maximum_matching_nested_blossoms)
{
  // Odd cycles sharing vertices and a stem: augmenting paths must pass through contracted blossoms.
  const graph g(10, {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 0}, {2, 5}, {5, 6}, {6, 2}, {6, 7}, {7, 8}, {8, 9}, {9, 7},
                  {4, 9}});
  const auto  m     {logical::graph::maximum_matching(g)};
  EXPECT_EQ(m.size, 5);
  EXPECT(valid_general(g, m));
  // The path 2 - 0 - 1 - 3, whose greedy matching takes the middle edge and leaves both ends free.
  const graph path(4, {{0, 1}, {2, 0}, {1, 3}});
  EXPECT_EQ(logical::graph::maximum_matching(path).size, 2);
}

TEST(graph_maximum_matching_blossom_in_blossom)
{
  // A blossom inside a blossom. The search from 14 contracts {10, 9, 8, 7, 6} on its base 10, then the edge 0 - 21
  // closes a cycle whose path to the root passes through 8, deep inside the first blossom: contracting it flips 11
  // even, and only then can the augmenting path from 14 to 15 thread both blossoms (11 - 10 - 9 - 8 - 3 - ...).
  const graph g(24, {{14, 13}, {13, 12}, {12, 11}, {11, 10}, {10, 9}, {9, 8}, {10, 7}, {7, 6}, {6, 8}, {8, 3},
                  {3, 2}, {2, 1}, {1, 0}, {4, 5}, {12, 16}, {16, 17}, {17, 18}, {18, 19}, {19, 20}, {20, 21},
                  {21, 22}, {22, 23}, {0, 21}, {11, 15}});
  const auto  m     {logical::graph::maximum_matching(g)};
  EXPECT_EQ(m.size, 12);
  EXPECT(valid_general(g, m));
}

TEST(graph_matching_random)
{
  for (std::uint64_t seed {0}; seed < 400; ++seed) {
    logical::splitmix64 rng            {seed};
    // A general graph on up to 12 vertices against the exhaustive search.
    const auto                 n       {static_cast<std::uint32_t>(1 + rng.below(12))};
    const std::uint64_t        density {1 + rng.below(63)};
    std::vector<edge>          edges;
    std::vector<std::uint32_t> mask(n, 0);
    for (std::uint32_t a {0}; a < n; ++a) {
      for (std::uint32_t b {a + 1}; b < n; ++b) {
        if (rng.below(64) < density) {
          const bool flip {rng.below(2) == 0};
          edges.emplace_back(flip ? b : a, flip ? a : b);
          mask[a] |= 1U << b;
          mask[b] |= 1U << a;
        }
      }
    }
    const graph g(n, edges);
    const auto  m {logical::graph::maximum_matching(g)};
    EXPECT(valid_general(g, m));
    EXPECT_EQ(m.size, brute_force_matching(mask, (1U << n) - 1));

    // A bipartite graph: Hopcroft–Karp against the blossom algorithm on the same edges.
    const auto        left  {static_cast<std::uint32_t>(rng.below(15))};
    const auto        right {static_cast<std::uint32_t>(rng.below(15))};
    adjacency         lists(left);
    std::vector<edge> joined;
    for (std::uint32_t u {0}; u < left; ++u) {
      for (std::uint32_t v {0}; v < right; ++v) {
        if (rng.below(64) < density / 2) {
          lists[u].push_back(v);
          joined.emplace_back(u, left + v);
        }
      }
    }
    const auto hk {logical::graph::hopcroft_karp(left, right, lists)};
    EXPECT(valid_bipartite(lists, hk));
    EXPECT_EQ(hk.size, logical::graph::maximum_matching(graph(std::size_t {left} + right, joined)).size);
  }
}

TEST(graph_hopcroft_karp_long_augmenting_path)
{
  // A warm start that leaves one free left vertex and one free right vertex joined by an alternating path of length
  // 2n − 1: a recursive DFS would nest n frames; the search keeps its path in vectors.
  constexpr std::uint32_t    n {50000};
  adjacency                  lists(n);
  std::vector<std::uint32_t> warm(n, no_vertex);
  for (std::uint32_t i {0}; i < n; ++i) {
    lists[i].push_back(i);
  }
  for (std::uint32_t i {0}; i + 1 < n; ++i) {
    warm[i + 1] = i;
  }
  const auto m {logical::graph::hopcroft_karp(n, n, lists, warm)};
  EXPECT_EQ(m.size, n);
  EXPECT(valid_bipartite(lists, m));
}

TEST(graph_maximum_matching_long_path)
{
  // A path of 50000 vertices: Edmonds' search walks parent and mate chains iteratively.
  constexpr std::uint32_t n {50000};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const graph g(n, edges);
  const auto  m {logical::graph::maximum_matching(g)};
  EXPECT_EQ(m.size, n / 2);
  EXPECT(valid_general(g, m));
}

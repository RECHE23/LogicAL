// Maximum flow and minimum cut: a classic network, conservation and capacity of the flow returned, the cut's weight
// equal to the flow's value, undirected edges carrying flow either way, parallel edges and self-loops, an unreachable
// sink, and the refusals (source equal to sink, a negative capacity, an overflowing flow). A flow's value is computed
// at compile time.

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/core/random.hpp"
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

  constexpr bool compile_time_undirected_and_cut()
  {
    const graph g(4, {{0, 1, 3}, {1, 3, 2}, {0, 2, 2}, {2, 1, 5}, {2, 3, 3}});
    const auto  r    {logical::graph::max_flow(g, 0, 3)};
    return r.value == 5 && r.source_side.size() == 1 && r.source_side[0] == 0 && r.cut.size() == 2;
  }

  static_assert(compile_time_undirected_and_cut());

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

TEST(graph_max_flow_edge_shapes_and_cuts)
{
  // Undirected unreachable sink with zero-weight edges off both source and untouched vertices.
  const graph u_unreach(4, {{0, 1, 5}, {1, 0, 0}, {1, 2, 3}, {1, 3, 0}});
  const auto  r_u_unreach  {logical::graph::max_flow(u_unreach, 0, 3)};
  EXPECT_EQ(r_u_unreach.value, 0);
  EXPECT(certified(u_unreach, 0, 3, r_u_unreach));
  EXPECT_EQ(r_u_unreach.source_side, (u32 {0, 1, 2}));
  EXPECT_EQ(r_u_unreach.cut, (u32 {3}));

  // Directed source with zero-weight arc, dead branch (untouched in phase 1, with zero-weight cut edge), and live path.
  const digraph d_branch(6, {{0, 1, 5}, {1, 0, 5}, {1, 2, 3}, {1, 3, 0}, {0, 5, 0}, {0, 4, 5}, {4, 5, 5}});
  const auto    r_d_branch  {logical::graph::max_flow(d_branch, 0, 5)};
  EXPECT_EQ(r_d_branch.value, 5);
  EXPECT(certified(d_branch, 0, 5, r_d_branch));

  // Undirected source with zero-weight edge, dead branch, and live path.
  const graph u_branch(6, {{0, 1, 5}, {1, 2, 3}, {1, 3, 0}, {0, 5, 0}, {0, 4, 5}, {4, 5, 5}});
  const auto  r_u_branch  {logical::graph::max_flow(u_branch, 0, 5)};
  EXPECT_EQ(r_u_branch.value, 5);
  EXPECT(certified(u_branch, 0, 5, r_u_branch));

  // Directed min-cut BFS traversing a positive-flow reverse residual arc (2 -> 1 along 1 -> 2):
  // edge 0 -> 2 precedes 1 -> 2 so phase 2 returns excess on 0 -> 2, leaving 0 -> 2 open and 1 -> 2 carrying flow.
  const digraph d_revcut(4, {{0, 2, 5}, {0, 1, 2}, {1, 2, 2}, {2, 3, 6}});
  const auto    r_d_revcut  {logical::graph::max_flow(d_revcut, 0, 3)};
  EXPECT_EQ(r_d_revcut.value, 6);
  EXPECT(certified(d_revcut, 0, 3, r_d_revcut));
  EXPECT_EQ(r_d_revcut.source_side, (u32 {0, 1, 2}));
  EXPECT_EQ(r_d_revcut.cut, (u32 {3}));

  // Directed partial reverse push (delta < cap leaving current[u] > out_n) followed by resuming from in_start > 0:
  // parallel chain 6..9 keeps heights 1..4 populated so 3 drains at k=0 (setting current[3] = out_n + 1), receives
  // flow back from 4, and resumes its incoming scan at in_start = 1 with delta < cap.
  const digraph d_revresume(10, {{0, 1, 10}, {0, 2, 10}, {1, 3, 10}, {2, 3, 10}, {3, 4, 10}, {4, 5, 1},
                              {6, 7, 1}, {7, 8, 1}, {8, 9, 1}, {9, 5, 1}});
  const auto    r_d_revresume   {logical::graph::max_flow(d_revresume, 0, 5)};
  EXPECT_EQ(r_d_revresume.value, 1);
  EXPECT(certified(d_revresume, 0, 5, r_d_revresume));

  // Undirected gap killing a vertex already queued in FIFO and phase 2 skipping an already-black excess vertex.
  const graph u_gap(6, {{0, 1, 10}, {0, 2, 10}, {2, 1, 5}, {1, 3, 1}, {3, 4, 1}, {4, 5, 1}});
  const auto  r_u_gap  {logical::graph::max_flow(u_gap, 0, 5)};
  EXPECT_EQ(r_u_gap.value, 1);
  EXPECT(certified(u_gap, 0, 5, r_u_gap));

  // Directed and undirected relabel with a self-loop and isolation to height >= n without opening a gap.
  const digraph d_iso(4, {{0, 1, 10}, {1, 1, 5}, {1, 3, 1}, {0, 2, 10}, {2, 3, 1}});
  const auto    r_d_iso  {logical::graph::max_flow(d_iso, 0, 3)};
  EXPECT_EQ(r_d_iso.value, 2);
  EXPECT(certified(d_iso, 0, 3, r_d_iso));

  const graph u_iso(4, {{0, 1, 10}, {1, 1, 5}, {1, 3, 1}, {0, 2, 10}, {2, 3, 1}});
  const auto  r_u_iso  {logical::graph::max_flow(u_iso, 0, 3)};
  EXPECT_EQ(r_u_iso.value, 2);
  EXPECT(certified(u_iso, 0, 3, r_u_iso));
}

TEST(graph_max_flow_global_relabel_and_cycles)
{
  // Deterministic dense-ish directed and undirected graphs with excess trapped behind small sink cuts,
  // exercising global relabeling, FIFO compaction, reverse pushes, and phase-2 positive-flow cycle canceling.
  logical::splitmix64 rng {20261205U};
  for (int trial {0}; trial < 20; ++trial) {
    const std::uint32_t n {24};
    const std::uint32_t s {0};
    const std::uint32_t t {n - 1};
    std::vector<edge>   edges;
    for (std::uint32_t v {1}; v <= 6; ++v) {
      edges.emplace_back(s, v, 200);
      edges.emplace_back(v, s, 5);
    }
    // Untouched vertices feeding the sink so global relabel sees untouched vertices alongside touched ones.
    edges.emplace_back(n - 3, t, 5);
    edges.emplace_back(n - 2, t, 5);
    edges.emplace_back(n - 4, n - 3, 10);
    edges.emplace_back(n - 4, n - 2, 0);
    edges.emplace_back(s, n - 4, 0);
    for (int k {0}; k < 140; ++k) {
      const auto u {static_cast<std::uint32_t>(1 + rng.below(n - 5))};
      const auto v {static_cast<std::uint32_t>(1 + rng.below(n - 5))};
      const auto w {static_cast<std::int64_t>(rng.below(40))};
      edges.emplace_back(u, v, w);
    }
    edges.emplace_back(n - 6, t, 3);
    edges.emplace_back(n - 5, t, 4);

    const digraph dg(n, edges);
    const auto    dr {logical::graph::max_flow(dg, s, t)};
    EXPECT(certified(dg, s, t, dr));

    const graph ug(n, edges);
    const auto  ur {logical::graph::max_flow(ug, s, t)};
    EXPECT(certified(ug, s, t, ur));
  }
}

TEST(graph_max_flow_repeated_gaps)
{
  // A chain from height 26 down to sink (0) with high-capacity source injections along descending even heights
  // triggers > 8 mid-height gaps so the lazy gap lists are constructed and exercised on subsequent gaps.
  constexpr std::uint32_t chain {26};
  constexpr std::uint32_t s     {chain + 1};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v <= chain; ++v) {
    edges.emplace_back(v, v - 1, 1);
  }
  for (std::uint32_t v {chain - 2}; v >= 2; v -= 2) {
    edges.emplace_back(s, v, 50);
  }
  const digraph dg(s + 1, edges);
  const auto    dr {logical::graph::max_flow(dg, s, 0)};
  EXPECT_EQ(dr.value, 1);
  EXPECT(certified(dg, s, 0, dr));

  // A wider comb that first builds gap lists via >= 8 mid-height gaps, then triggers a global relabel with
  // active gap lists, and then hits >= 8 more mid-height gaps (reusing already-allocated gap_head storage).
  std::vector<edge>       comb;
  constexpr std::uint32_t len   {30};
  constexpr std::uint32_t extra {16};
  constexpr std::uint32_t cs    {len + extra + 1};
  for (std::uint32_t v {1}; v <= len; ++v) {
    comb.emplace_back(v, v - 1, 1);
  }
  for (std::uint32_t v {len - 2}; v >= 2; v -= 2) {
    comb.emplace_back(cs, v, 50);
  }
  // Attach a small dense cluster at height 2 so work crosses work_threshold after the gap lists are active.
  for (std::uint32_t i {0}; i < extra; ++i) {
    const std::uint32_t a {len + 1 + i};
    comb.emplace_back(cs, a, 200);
    comb.emplace_back(a, 1, 1);
    for (std::uint32_t j {0}; j < extra; ++j) {
      if (i != j) {
        comb.emplace_back(a, len + 1 + j, 20);
      }
    }
  }
  const digraph cg(cs + 1, comb);
  const auto    cr {logical::graph::max_flow(cg, cs, 0)};
  EXPECT(certified(cg, cs, 0, cr));

  // Two-stage gap comb: spine 1 (heights 22..40) triggers 9 mid-height gaps that build gap_head (with multi-node
  // buckets at height 2 so gap_remove hits next != no_vertex); a small cluster at height 2 then triggers
  // global_relabel resetting gap_head; spine 2 (heights 1..20) then triggers 9 more mid-height gaps reusing gap_head.
  {
    std::vector<edge>       e;
    constexpr std::uint32_t s2 {80};
    // Spine 2: vertices 1..20 at heights 1..20 into sink 0.
    for (std::uint32_t v {1}; v <= 20; ++v) {
      e.emplace_back(v, v - 1, 1);
    }
    // Spine 1: vertices 21..40 extending above height 20 (21 -> 20, ..., 40 -> 39) at heights 21..40.
    for (std::uint32_t v {21}; v <= 40; ++v) {
      e.emplace_back(v, v - 1, 1);
    }
    // Cluster 41..55 at height 2 (via 41..55 -> 1): relabeling these triggers gap_remove with next != no_vertex
    // (reverse source injection order hits the list head first) and pushes work past work_threshold.
    for (std::uint32_t i {0}; i < 15; ++i) {
      const std::uint32_t a {41 + i};
      e.emplace_back(a, 1, 1);
      for (std::uint32_t j {0}; j < 15; ++j) {
        if (i != j) {
          e.emplace_back(a, 41 + j, 20);
        }
      }
    }
    // Source injection order sets the initial FIFO order:
    // 1) Spine 1 even heights 38..22 (9 mid-height gaps -> builds gap lists while heights 1..21 stay alive);
    for (std::uint32_t v {38}; v >= 22; v -= 2) {
      e.emplace_back(s2, v, 50);
    }
    // 2) Cluster in reverse BFS order (55 down to 41) so list-head vertices relabel first (next != no_vertex)
    //    and trigger global_relabel with use_gap_lists == true;
    for (std::uint32_t i {15}; i > 0; --i) {
      e.emplace_back(s2, 40 + i, 300);
    }
    // 3) Spine 2 even heights 18..2 (9 more mid-height gaps after global_relabel -> reuses allocated gap_head).
    for (std::uint32_t v {18}; v >= 2; v -= 2) {
      e.emplace_back(s2, v, 50);
    }
    const digraph g2(s2 + 1, e);
    const auto    r2 {logical::graph::max_flow(g2, s2, 0)};
    EXPECT(certified(g2, s2, 0, r2));
  }
}

TEST(graph_max_flow_phase2_cycle_canceling)
{
  // Construct a network where phase 1 leaves a positive-flow cycle 1 -> 2 -> 3 -> 1 behind a saturated sink cut:
  // heights start as 5:0, 4:1, 3:2, 2:3, 1:4, with a parallel chain 6..9 keeping heights 1..4 populated so no gap
  // cuts off 1..3 before 3 relabels to 5 and pushes along 3 -> 1. Test both stack-edge and back-edge bottlenecks.
  for (const std::int64_t back_cap : {std::int64_t {15}, std::int64_t {5}}) {
    const std::vector<edge> edges {
      {0, 1, 20}, {0, 2, 20}, {0, 3, 20},
      {1, 2, 20}, {2, 6, 25}, {2, 3, 10}, {3, 4, 1}, {4, 5, 1}, {3, 1, back_cap},
      {6, 7, 1}, {7, 8, 1}, {8, 9, 1}, {9, 5, 1}
    };
    const digraph dg(10, edges);
    const auto    dr {logical::graph::max_flow(dg, 0, 5)};
    EXPECT_EQ(dr.value, 2);
    EXPECT(certified(dg, 0, 5, dr));

    const graph ug(10, edges);
    const auto  ur {logical::graph::max_flow(ug, 0, 5)};
    EXPECT_EQ(ur.value, 2);
    EXPECT(certified(ug, 0, 5, ur));
  }
  // Undirected 4-cycle 1 - 2 - 3 - 10 - 1 behind a saturated sink cut so h[1] = 4 is preserved undirected.
  for (const std::int64_t back_cap : {std::int64_t {15}, std::int64_t {5}}) {
    const graph ug(11, {{0, 1, 20}, {0, 2, 20}, {0, 3, 20},
                     {1, 2, 20}, {2, 6, 25}, {2, 3, 10}, {3, 4, 1}, {4, 5, 1},
                     {3, 10, back_cap}, {10, 1, back_cap},
                     {6, 7, 1}, {7, 8, 1}, {8, 9, 1}, {9, 5, 1}});
    const auto  ur {logical::graph::max_flow(ug, 0, 5)};
    EXPECT_EQ(ur.value, 2);
    EXPECT(certified(ug, 0, 5, ur));
  }
}

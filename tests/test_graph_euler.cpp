// Euler walks: circuits and paths in directed and undirected graphs, with self-loops and parallel edges; the degree
// conditions that forbid them; edges split across components; graphs without edges. A circuit is built at compile
// time.

#include <cstdint>
#include <optional>
#include <vector>

#include <sciforge/test/framework.hpp>
#include "logical/graph/graph.hpp"

namespace {

  using logical::graph::digraph;
  using logical::graph::edge;
  using logical::graph::euler_walk;
  using logical::graph::graph;
  using u32 = std::vector<std::uint32_t>;

  constexpr bool compile_time_circuit()
  {
    const auto walk {logical::graph::eulerian_circuit(graph(5, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {3, 4}, {4, 2}}))};
    return walk.has_value() && walk->edges.size() == 6 && walk->vertices.front() == 0 && walk->vertices.back() == 0;
  }

  static_assert(compile_time_circuit());

  //! \brief Whether \p walk uses every edge of \p g once, each between the vertices around it.
  template <bool Directed>
  bool valid_walk(const logical::graph::basic_graph<Directed>& g,
                  const euler_walk&                            walk)
  {
    if (walk.edges.size() != g.edge_count() || walk.vertices.size() != walk.edges.size() + 1) {
      return false;
    }
    std::vector<bool> used(g.edge_count(), false);
    for (std::size_t k {0}; k < walk.edges.size(); ++k) {
      const edge&         e        {g.edges()[walk.edges[k]]};
      const std::uint32_t a        {walk.vertices[k]};
      const std::uint32_t b        {walk.vertices[k + 1]};
      const bool          forward  {e.source == a && e.target == b};
      const bool          backward {!Directed && e.source == b && e.target == a};
      if (used[walk.edges[k]] || !(forward || backward)) {
        return false;
      }
      used[walk.edges[k]] = true;
    }
    return true;
  }
} // namespace

TEST(graph_euler_undirected)
{
  const graph bowtie(5, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {3, 4}, {4, 2}, {3, 3}, {0, 1}, {1, 0}});
  const auto  circuit   {logical::graph::eulerian_circuit(bowtie)};
  EXPECT(circuit.has_value());
  EXPECT(valid_walk(bowtie, *circuit));
  EXPECT_EQ(circuit->vertices.front(), circuit->vertices.back());
  const auto path {logical::graph::eulerian_path(bowtie)};
  EXPECT(path.has_value());
  EXPECT(valid_walk(bowtie, *path));

  const graph open(4, {{0, 1}, {1, 2}, {2, 3}, {3, 1}});
  EXPECT(!logical::graph::eulerian_circuit(open).has_value());
  const auto trail    {logical::graph::eulerian_path(open)};
  EXPECT(trail.has_value());
  EXPECT(valid_walk(open, *trail));
  EXPECT_EQ(trail->vertices.front(), 0);
  EXPECT_EQ(trail->vertices.back(), 1);

  const graph star(4,  {{0, 1}, {0, 2}, {0, 3}});
  EXPECT(!logical::graph::eulerian_path(star).has_value());
  const graph split(6, {{0, 1}, {1, 2}, {2, 0}, {3, 4}, {4, 5}, {5, 3}});
  EXPECT(!logical::graph::eulerian_circuit(split).has_value());
  EXPECT(!logical::graph::eulerian_path(split).has_value());
}

TEST(graph_euler_directed)
{
  const digraph loop(3, {{0, 1}, {1, 2}, {2, 0}, {1, 1}, {0, 2}, {2, 0}});
  const auto    circuit {logical::graph::eulerian_circuit(loop)};
  EXPECT(circuit.has_value());
  EXPECT(valid_walk(loop, *circuit));

  const digraph open(4, {{1, 2}, {2, 3}, {3, 1}, {0, 1}});
  EXPECT(!logical::graph::eulerian_circuit(open).has_value());
  const auto trail      {logical::graph::eulerian_path(open)};
  EXPECT(trail.has_value());
  EXPECT(valid_walk(open, *trail));
  EXPECT_EQ(trail->vertices.front(), 0);

  EXPECT(!logical::graph::eulerian_path(digraph(3, {{0, 1}, {0, 2}})).has_value());                    // out - in = 2
  EXPECT(!logical::graph::eulerian_path(digraph(3, {{1, 0}, {2, 0}})).has_value());                    // two starts
  EXPECT(!logical::graph::eulerian_path(digraph(3, {{0, 1}, {2, 1}, {1, 1}})).has_value());            // in - out = 2
  EXPECT(!logical::graph::eulerian_path(digraph(4, {{0, 1}, {2, 3}})).has_value());                    // two pieces
  EXPECT(!logical::graph::eulerian_circuit(digraph(2, {{0, 1}})).has_value());                         // not closed
  EXPECT(!logical::graph::eulerian_circuit(digraph(4, {{0, 1}, {1, 0}, {2, 3}, {3, 2}})).has_value()); // two pieces
}

TEST(graph_euler_without_edges)
{
  EXPECT(logical::graph::eulerian_circuit(graph(3, {}))->vertices.empty());
  EXPECT(logical::graph::eulerian_path(digraph {})->edges.empty());
  EXPECT(logical::graph::eulerian_circuit(digraph(2, {}))->edges.empty());
  EXPECT(logical::graph::eulerian_path(graph(2, {}))->vertices.empty());
  const auto single {logical::graph::eulerian_circuit(digraph(4, {{2, 2}}))};
  EXPECT_EQ(single->vertices, (u32 {2, 2}));
}

TEST(graph_euler_long_path)
{
  // Hierholzer on a directed path of 50000 arcs: the open walk is held in an explicit stack.
  constexpr std::uint32_t n {50001};
  std::vector<edge>       edges;
  for (std::uint32_t v {1}; v < n; ++v) {
    edges.emplace_back(v - 1, v);
  }
  const digraph g(n, edges);
  const auto    walk {logical::graph::eulerian_path(g)};
  EXPECT(walk.has_value());
  EXPECT_EQ(walk->edges.size(), n - 1);
  EXPECT_EQ(walk->vertices.front(), 0);
  EXPECT_EQ(walk->vertices.back(), n - 1);
  EXPECT(valid_walk(g, *walk));
}

// logical::graph benchmarks, collected by <sciforge/bench.hpp> and written as one sciforge.bench run (JSON) on standard
// output: building the compressed sparse rows, breadth-first search, strongly connected components, Dijkstra, Kruskal,
// cut vertices and bridges, DSATUR and the maximum clique on random sparse graphs of 10^4 to 10^6 edges; Dinic's
// maximum flow on a layered network and Hopcroft–Karp on random bipartite graphs. Instances are deterministic
// (logical::splitmix64 seeds), so runs compare.
//
//   bench_graph [samples]      default 10 samples per case
#include <logical/graph/graph.hpp>
#include <sciforge/bench.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

  namespace lg    = logical::graph;
  namespace bench = sciforge::bench;
  using fields    = std::vector<std::pair<std::string, std::string>>;

  //! \brief G(n, m): m random edges over n vertices, without self-loops, weights in [1, 100].
  std::vector<lg::edge> random_edges(std::size_t   n,
                                     std::size_t   m,
                                     std::uint64_t seed)
  {
    logical::splitmix64   random {seed};
    std::vector<lg::edge> edges;
    edges.reserve(m);
    for (std::size_t k {0}; k < m; ++k) {
      const auto u {static_cast<std::uint32_t>(random.below(n))};
      const auto v {static_cast<std::uint32_t>((u + 1 + random.below(n - 1)) % n)}; // no self-loop: colourable
      edges.emplace_back(u, v, static_cast<std::int64_t>(1 + random.below(100)));
    }
    return edges;
  }

  //! \brief A network of `layers` layers of `width` vertices, each joined to 4 random vertices of the next, between
  //!        a source (vertex 0) and a sink (the last vertex).
  lg::digraph layered_network(std::size_t   layers,
                              std::size_t   width,
                              std::uint64_t seed)
  {
    logical::splitmix64   random {seed};
    const std::size_t     n {(layers * width) + 2};
    const auto            sink {static_cast<std::uint32_t>(n - 1)};
    std::vector<lg::edge> edges;
    const auto            at = [width](std::size_t layer, std::size_t k) {
                                 return static_cast<std::uint32_t>(1 + (layer * width) + k);
                               };
    for (std::size_t k {0}; k < width; ++k) {
      edges.emplace_back(0, at(0, k), 1000);
      edges.emplace_back(at(layers - 1, k), sink, 1000);
    }
    for (std::size_t layer {0}; layer + 1 < layers; ++layer) {
      for (std::size_t k {0}; k < width; ++k) {
        for (int j {0}; j < 4; ++j) {
          edges.emplace_back(at(layer, k), at(layer + 1, random.below(width)),
                             static_cast<std::int64_t>(1 + random.below(100)));
        }
      }
    }
    return {n, std::move(edges)};
  }

  fields size_fields(std::size_t n,
                     std::size_t m)
  {
    return {{"vertices", bench::json_integer(n)}, {"edges", bench::json_integer(m)}};
  }
} // namespace

int main(int    argc,
         char** argv)
{
  const int                samples {argc > 1 ? std::atoi(argv[1]) : 10};
  std::vector<std::string> cases;

  for (const std::size_t m : {10000U, 100000U, 1000000U}) {
    const std::size_t           n {m / 4};
    const std::vector<lg::edge> edges {random_edges(n, m, m)};
    const std::string           tag {"_" + std::to_string(m)};
    const auto                  add = [&](const std::string& name, auto&& run) {
                                        cases.push_back(bench::emit_case(name + tag, "s", bench::collect(run, samples, 1), size_fields(n, m)));
                                      };
    add("build_digraph", [&] { return lg::digraph(n, edges).arc_count(); });
    const lg::digraph d(n, edges);
    const lg::graph   g(n, edges);
    add("bfs", [&] { return lg::bfs(d, 0).order.size(); });
    add("strongly_connected_components", [&] { return lg::strongly_connected_components(d).count; });
    add("dijkstra", [&] { return lg::dijkstra(d, 0).distance.size(); });
    add("kruskal", [&] { return lg::kruskal(g).total_weight; });
    add("articulation_points_and_bridges", [&] { return lg::articulation_points_and_bridges(g).bridges.size(); });
    add("dsatur_coloring", [&] { return lg::dsatur_coloring(g).color_count; });
    add("maximum_clique", [&] { return lg::maximum_clique(g).clique.size(); });
  }

  for (const std::size_t width : {100U, 1000U}) {
    const lg::digraph network {layered_network(20, width, width)};
    const auto        sink    {static_cast<std::uint32_t>(network.vertex_count() - 1)};
    const auto        raw     {bench::collect([&] { return lg::max_flow(network, 0, sink).value; }, samples, 1)};
    cases.push_back(bench::emit_case("max_flow_layered_" + std::to_string(width), "s", raw,
                                     size_fields(network.vertex_count(), network.edge_count())));
  }

  for (const std::size_t side : {1000U, 10000U, 100000U}) {
    logical::splitmix64                     random {side};
    std::vector<std::vector<std::uint32_t>> adjacency(side);
    for (auto& list : adjacency) {
      for (int k {0}; k < 5; ++k) {
        list.push_back(static_cast<std::uint32_t>(random.below(side)));
      }
    }
    const auto raw {bench::collect([&] { return lg::hopcroft_karp(side, side, adjacency).size; }, samples, 1)};
    cases.push_back(bench::emit_case("hopcroft_karp_" + std::to_string(side), "s", raw,
                                     size_fields(2 * side, 5 * side)));
  }

  const std::string meta {
    bench::json_object({{"library", bench::json_string("logical")}, {"layer", bench::json_string("graph")}})};
  const std::string run  {bench::emit_run(meta, cases)};
  std::fwrite(run.data(), 1, run.size(), stdout);
  std::fputc('\n', stdout);
  return 0;
}

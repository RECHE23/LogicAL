// Native graph runner for LogicAL's graph layer: reads a SNAP edge-list file, normalises vertex IDs to 0..n-1
// (dropping self-loops and parallel edges for exact comparability with simple-graph libraries), runs one requested
// algorithm, and prints one JSON line:
//   {"tool":"logical","instance":...,"answer":...,"seconds":...,"peak_rss_kb":...}
//
// Usage:
//   graph_runner <file.txt> <algo> [--source <u>] [--sink <v>] [--instance <name>]
//
// Supported algorithms:
//   bfs, scc, wcc, cc, dijkstra, mst, bridges, maxflow, matching, bipartite_matching
#include "common.hpp"
#include "snap_load.hpp"

#include <logical/graph/graph.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  namespace lg      = logical::graph;
  namespace compete = logical::compete;

  std::vector<lg::edge> to_logical_edges(const std::vector<compete::snap_edge>& edges)
  {
    std::vector<lg::edge> out;
    out.reserve(edges.size());
    for (const compete::snap_edge& e : edges) {
      out.emplace_back(e.source, e.target, e.weight);
    }
    return out;
  }

  std::size_t max_component_size(const lg::components& c)
  {
    std::vector<std::size_t> sizes(c.count, 0);
    for (const std::uint32_t label : c.label) {
      ++sizes[label];
    }
    std::size_t largest {0};
    for (const std::size_t s : sizes) {
      largest = std::max(largest, s);
    }
    return largest;
  }
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 3) {
    (void)std::fprintf(stderr,
                       "usage: graph_runner <file.txt> <algo> [--source <u>] [--sink <v>] [--instance <name>]\n");
    return 2;
  }
  const std::string            path     {argv[1]};
  const std::string            algo     {argv[2]};
  std::string                  instance {compete::base_name(path) + ":" + algo};
  std::optional<std::uint32_t> source_opt;
  std::optional<std::uint32_t> sink_opt;

  try {
    for (int i {3}; i < argc; ++i) {
      const std::string_view arg {argv[i]};
      if (arg == "--source" && i + 1 < argc) {
        source_opt = static_cast<std::uint32_t>(compete::parse_u64(argv[++i]));
      }
      else if (arg == "--sink" && i + 1 < argc) {
        sink_opt = static_cast<std::uint32_t>(compete::parse_u64(argv[++i]));
      }
      else if (arg == "--instance" && i + 1 < argc) {
        instance = argv[++i];
      }
      else {
        (void)std::fprintf(stderr, "graph_runner: unknown or incomplete option '%s'\n", argv[i]);
        return 2;
      }
    }

    const bool                          undirected {compete::snap_undirected_algo(algo)};
    const auto                          t_load_0   {std::chrono::steady_clock::now()};
    const compete::snap_graph           loaded     {compete::load_snap_file(path, undirected)};
    const std::size_t                   n          {loaded.vertex_count};
    const std::size_t                   m          {loaded.edges.size()};
    const std::uint32_t                 source     {source_opt.value_or(loaded.default_source)};
    const std::uint32_t                 sink       {sink_opt.value_or(loaded.default_sink)};
    std::vector<lg::edge>               edges      {to_logical_edges(loaded.edges)};

    std::string                         answer;
    double                              load_s     {0.0};
    double                              algo_s     {0.0};

    if (algo == "bipartite_matching") {
      std::vector<std::vector<std::uint32_t>> adjacency(n);
      for (const lg::edge& e : edges) {
        adjacency[e.source].push_back(e.target);
      }
      const auto t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      const auto matching {lg::hopcroft_karp(n, n, adjacency)};
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
      answer = "size=" + std::to_string(matching.size);
    }
    else if (undirected) {
      const lg::graph g        {n, std::move(edges)};
      const auto      t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      if (algo == "cc") {
        const auto c {lg::connected_components(g)};
        answer = "count=" + std::to_string(c.count) + ",max_size=" + std::to_string(max_component_size(c));
      }
      else if (algo == "mst") {
        const auto tree {lg::kruskal(g)};
        answer = "edges=" + std::to_string(tree.edges.size()) + ",weight=" + std::to_string(tree.total_weight);
      }
      else if (algo == "bridges") {
        const auto cuts {lg::articulation_points_and_bridges(g)};
        answer = "bridges=" + std::to_string(cuts.bridges.size()) + ",articulation_points="
                 + std::to_string(cuts.articulation_points.size());
      }
      else { // matching
        const auto mat {lg::maximum_matching(g)};
        answer = "size=" + std::to_string(mat.size);
      }
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else {
      const lg::digraph g        {n, std::move(edges)};
      const auto        t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      if (algo == "bfs") {
        const auto   walk {lg::bfs(g, source)};
        std::int64_t sum  {0};
        for (const std::uint32_t v : walk.order) {
          sum += walk.distance[v];
        }
        answer = "reached=" + std::to_string(walk.order.size()) + ",dist_sum=" + std::to_string(sum);
      }
      else if (algo == "scc") {
        const auto c {lg::strongly_connected_components(g)};
        answer = "count=" + std::to_string(c.count) + ",max_size=" + std::to_string(max_component_size(c));
      }
      else if (algo == "wcc") {
        const auto c {lg::weakly_connected_components(g)};
        answer = "count=" + std::to_string(c.count) + ",max_size=" + std::to_string(max_component_size(c));
      }
      else if (algo == "dijkstra") {
        const auto   paths   {lg::dijkstra(g, source)};
        std::size_t  reached {0};
        std::int64_t sum     {0};
        for (std::size_t v {0}; v < n; ++v) {
          if (paths.reached[v]) {
            ++reached;
            sum += paths.distance[v];
          }
        }
        answer = "reached=" + std::to_string(reached) + ",dist_sum=" + std::to_string(sum);
      }
      else if (algo == "maxflow") {
        const auto flow {lg::max_flow(g, source, sink)};
        answer = "flow=" + std::to_string(flow.value);
      }
      else {
        throw std::invalid_argument("unknown graph algorithm: " + algo);
      }
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }

    compete::emit_json_line(
      "logical",
      instance,
      answer,
      algo_s,
      compete::peak_rss_kb(),
    {
      {"algo", compete::json_string(algo)},
      {"load_seconds", compete::json_double(load_s)},
      {"vertices", std::to_string(n)},
      {"edges", std::to_string(m)},
      {"source", std::to_string(source)},
      {"sink", std::to_string(sink)},
    });
    return 0;
  } catch (const std::exception& err) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

// LEMON competitor for the same SNAP tasks as graph_runner. Built only when CMake finds lemon/list_graph.h
// (Debian package liblemon-dev) and defines LOGICAL_COMPETE_LEMON. This translation unit is C++17: LEMON 1.3.1
// calls std::allocator::construct, which C++20 removed. Load is outside the timed section; `seconds` is the
// algorithm call. The algorithms used here are header-only, so the runner does not link liblemon.
#include "common.hpp"

#if !defined(LOGICAL_COMPETE_LEMON)

int main(int    argc,
         char** argv)
{
  const std::string instance {argc >= 3 ? (std::string {argv[1]} + ":" + argv[2]) : "graph_lemon_runner"};
  logical::compete::emit_json_line("lemon", instance, "UNSUPPORTED", 0.0, logical::compete::peak_rss_kb());
  return 3;
}

#else

#include "snap_load.hpp"

#include <lemon/bfs.h>
#include <lemon/connectivity.h>
#include <lemon/dijkstra.h>
#include <lemon/kruskal.h>
#include <lemon/list_graph.h>
#include <lemon/matching.h>
#include <lemon/preflow.h>

#include <algorithm>
#include <memory>
#include <chrono>
#include <cstdint>
#include <exception>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  namespace compete = logical::compete;

  struct directed
  {
    lemon::ListDigraph                              graph;
    std::vector<lemon::ListDigraph::Node>           node;
    lemon::ListDigraph::ArcMap<std::int64_t>        length;

    explicit directed(std::size_t n) : graph(), node(), length(graph)
    {
      node.reserve(n);
      for (std::size_t i {0}; i < n; ++i) {
        node.push_back(graph.addNode());
      }
    }
  };
  struct undirected
  {
    lemon::ListGraph                           graph;
    std::vector<lemon::ListGraph::Node>        node;
    lemon::ListGraph::EdgeMap<std::int64_t>    weight;

    explicit undirected(std::size_t n) : graph(), node(), weight(graph)
    {
      node.reserve(n);
      for (std::size_t i {0}; i < n; ++i) {
        node.push_back(graph.addNode());
      }
    }
  };

  // ListGraph and its maps are neither copyable nor movable, so the built graphs stay behind unique_ptr.
  std::unique_ptr<directed> make_directed(const compete::snap_graph& loaded)
  {
    auto out {std::make_unique<directed>(loaded.vertex_count)};
    for (const compete::snap_edge& e : loaded.edges) {
      const auto arc = out->graph.addArc(out->node[e.source], out->node[e.target]);
      out->length[arc] = e.weight;
    }
    return out;
  }

  std::unique_ptr<undirected> make_undirected(const compete::snap_graph& loaded)
  {
    auto out {std::make_unique<undirected>(loaded.vertex_count)};
    for (const compete::snap_edge& e : loaded.edges) {
      const auto edge = out->graph.addEdge(out->node[e.source], out->node[e.target]);
      out->weight[edge] = e.weight;
    }
    return out;
  }

  std::unique_ptr<undirected> make_bipartite(const compete::snap_graph& loaded)
  {
    auto              out {std::make_unique<undirected>(loaded.vertex_count * 2U)};
    const std::size_t n   {loaded.vertex_count};
    for (const compete::snap_edge& e : loaded.edges) {
      out->graph.addEdge(out->node[e.source], out->node[n + static_cast<std::size_t>(e.target)]);
    }
    return out;
  }

  std::size_t max_label(const lemon::ListGraph&               graph,
                        const lemon::ListGraph::NodeMap<int>& label,
                        int                                   count)
  {
    std::vector<std::size_t> sizes(static_cast<std::size_t>(count), 0);
    for (lemon::ListGraph::NodeIt it {graph}; it != lemon::INVALID; ++it) {
      ++sizes[static_cast<std::size_t>(label[it])];
    }
    std::size_t largest {0};
    for (const std::size_t s : sizes) {
      largest = std::max(largest, s);
    }
    return largest;
  }

  std::size_t max_label(const lemon::ListDigraph&               graph,
                        const lemon::ListDigraph::NodeMap<int>& label,
                        int                                     count)
  {
    std::vector<std::size_t> sizes(static_cast<std::size_t>(count), 0);
    for (lemon::ListDigraph::NodeIt it {graph}; it != lemon::INVALID; ++it) {
      ++sizes[static_cast<std::size_t>(label[it])];
    }
    std::size_t largest {0};
    for (const std::size_t s : sizes) {
      largest = std::max(largest, s);
    }
    return largest;
  }

  std::string run_directed(const directed&  g,
                           std::string_view algo,
                           std::uint32_t    source)
  {
    if (algo == "bfs") {
      lemon::Bfs<lemon::ListDigraph> bfs {g.graph};
      bfs.run(g.node[source]);
      std::size_t  reached               {0};
      std::int64_t sum                   {0};
      for (lemon::ListDigraph::NodeIt it {g.graph}; it != lemon::INVALID; ++it) {
        if (bfs.reached(it)) {
          ++reached;
          sum += bfs.dist(it);
        }
      }
      return "reached=" + std::to_string(reached) + ",dist_sum=" + std::to_string(sum);
    }
    if (algo == "scc") {
      lemon::ListDigraph::NodeMap<int> label {g.graph};
      const int                        count {lemon::stronglyConnectedComponents(g.graph, label)};
      return "count=" + std::to_string(count) + ",max_size=" + std::to_string(max_label(g.graph, label, count));
    }
    if (algo == "wcc") {
      undirected under {static_cast<std::size_t>(lemon::countNodes(g.graph))};
      for (lemon::ListDigraph::ArcIt arc {g.graph}; arc != lemon::INVALID; ++arc) {
        const int u {g.graph.id(g.graph.source(arc))};
        const int v {g.graph.id(g.graph.target(arc))};
        if (u != v) {
          under.graph.addEdge(under.node[static_cast<std::size_t>(u)], under.node[static_cast<std::size_t>(v)]);
        }
      }
      lemon::ListGraph::NodeMap<int> label {under.graph};
      const int                      count {lemon::connectedComponents(under.graph, label)};
      return "count=" + std::to_string(count) + ",max_size=" + std::to_string(max_label(under.graph, label, count));
    }
    if (algo == "dijkstra") {
      lemon::Dijkstra<lemon::ListDigraph, lemon::ListDigraph::ArcMap<std::int64_t>> dij {g.graph, g.length};
      dij.run(g.node[source]);
      std::size_t  reached                                                              {0};
      std::int64_t sum                                                                  {0};
      for (lemon::ListDigraph::NodeIt it {g.graph}; it != lemon::INVALID; ++it) {
        if (dij.reached(it)) {
          ++reached;
          sum += dij.dist(it);
        }
      }
      return "reached=" + std::to_string(reached) + ",dist_sum=" + std::to_string(sum);
    }
    throw std::invalid_argument("unknown graph algorithm: " + std::string {algo});
  }

  std::string run_undirected(const undirected& g,
                             std::string_view  algo)
  {
    if (algo == "cc") {
      lemon::ListGraph::NodeMap<int> label {g.graph};
      const int                      count {lemon::connectedComponents(g.graph, label)};
      return "count=" + std::to_string(count) + ",max_size=" + std::to_string(max_label(g.graph, label, count));
    }
    if (algo == "mst") {
      std::vector<lemon::ListGraph::Edge> tree;
      const std::int64_t                  total {lemon::kruskal(g.graph, g.weight, std::back_inserter(tree))};
      return "edges=" + std::to_string(tree.size()) + ",weight=" + std::to_string(total);
    }
    if (algo == "bridges") {
      lemon::ListGraph::EdgeMap<bool> cut_edge {g.graph, false};
      const int                       bridges  {lemon::biEdgeConnectedCutEdges(g.graph, cut_edge)};
      lemon::ListGraph::NodeMap<bool> cut_node {g.graph, false};
      const int                       arts     {lemon::biNodeConnectedCutNodes(g.graph, cut_node)};
      return "bridges=" + std::to_string(bridges) + ",articulation_points=" + std::to_string(arts);
    }
    if (algo == "matching") {
      lemon::MaxMatching<lemon::ListGraph> matching {g.graph};
      matching.run();
      return "size=" + std::to_string(matching.matchingSize());
    }
    throw std::invalid_argument("unknown graph algorithm: " + std::string {algo});
  }
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 3) {
    (void)std::fprintf(
      stderr,
      "usage: graph_lemon_runner <file.txt> <algo> [--source <u>] [--sink <v>] [--instance <name>]\n");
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
        (void)std::fprintf(stderr, "graph_lemon_runner: unknown or incomplete option '%s'\n", argv[i]);
        return 2;
      }
    }

    const bool                undirected {compete::snap_undirected_algo(algo)};
    const auto                t_load_0   {std::chrono::steady_clock::now()};
    const compete::snap_graph loaded     {compete::load_snap_file(path, undirected)};
    const std::size_t         n          {loaded.vertex_count};
    const std::size_t         m          {loaded.edges.size()};
    const std::uint32_t       source     {source_opt.value_or(loaded.default_source)};
    const std::uint32_t       sink       {sink_opt.value_or(loaded.default_sink)};

    std::string answer;
    double      load_s {0.0};
    double      algo_s {0.0};

    if (algo == "bipartite_matching") {
      const auto bg                                 {make_bipartite(loaded)};
      const auto t_algo_0                           {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      lemon::MaxMatching<lemon::ListGraph> matching {bg->graph};
      matching.run();
      answer = "size=" + std::to_string(matching.matchingSize());
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else if (algo == "maxflow") {
      const auto g                                                                         {make_directed(loaded)};
      const auto t_algo_0                                                                  {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      lemon::Preflow<lemon::ListDigraph, lemon::ListDigraph::ArcMap<std::int64_t>> preflow {
        g->graph, g->length, g->node[source], g->node[sink]};
      preflow.run();
      answer = "flow=" + std::to_string(preflow.flowValue());
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else if (undirected) {
      const auto g        {make_undirected(loaded)};
      const auto t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      answer = run_undirected(*g, algo);
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else {
      const auto g        {make_directed(loaded)};
      const auto t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      answer = run_directed(*g, algo, source);
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }

    compete::emit_json_line(
      "lemon",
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
    compete::emit_json_line("lemon", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

#endif

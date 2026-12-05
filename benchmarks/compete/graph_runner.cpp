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

  struct raw_edge
  {
    std::uint64_t u {0};
    std::uint64_t v {0};
  };
  struct loaded_graph
  {
    std::size_t                      vertex_count   {0};
    std::vector<lg::edge>            edges;
    std::uint32_t                    default_source {0};
    std::uint32_t                    default_sink   {0};
  };

  //! \brief Deterministic positive edge weight/capacity in [1, 100], identical in C++ and Python competitors.
  std::int64_t edge_weight(std::uint32_t u,
                           std::uint32_t v) noexcept
  {
    const std::uint64_t h {(static_cast<std::uint64_t>(u) * 31ULL) + (static_cast<std::uint64_t>(v) * 17ULL)};
    return static_cast<std::int64_t>((h % 100ULL) + 1ULL);
  }

  bool is_space(char c) noexcept
  {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  }

  //! \brief Parses a SNAP edge list (`#` comments, whitespace-separated `u v` lines).
  std::vector<raw_edge> parse_snap_edges(std::string_view text)
  {
    std::vector<raw_edge> raw;
    std::size_t           pos {0};
    while (pos < text.size()) {
      std::size_t end {text.find('\n', pos)};
      if (end == std::string_view::npos) {
        end = text.size();
      }
      const std::string_view line {text.substr(pos, end - pos)};
      pos = end + 1;

      std::size_t i {0};
      while (i < line.size() && is_space(line[i])) {
        ++i;
      }
      if (i == line.size() || line[i] == '#') {
        continue;
      }
      const std::size_t u_start {i};
      while (i < line.size() && !is_space(line[i])) {
        ++i;
      }
      const std::uint64_t u {compete::parse_u64(line.substr(u_start, i - u_start))};
      while (i < line.size() && is_space(line[i])) {
        ++i;
      }
      if (i == line.size()) {
        throw std::invalid_argument("malformed edge line: missing target vertex");
      }
      const std::size_t v_start {i};
      while (i < line.size() && !is_space(line[i])) {
        ++i;
      }
      const std::uint64_t v {compete::parse_u64(line.substr(v_start, i - v_start))};
      raw.push_back({u, v});
    }
    return raw;
  }

  //! \brief Remaps raw SNAP vertex IDs densely to 0..n-1, removes self-loops and parallel edges, and picks canonical
  //!        hub source/sink vertices from the directed degree product (out_deg * in_deg).
  loaded_graph build_loaded_graph(const std::vector<raw_edge>& raw,
                                  bool                         undirected)
  {
    std::vector<std::uint64_t> nodes;
    nodes.reserve(raw.size() * 2);
    for (const raw_edge& e : raw) {
      nodes.push_back(e.u);
      nodes.push_back(e.v);
    }
    std::ranges::sort(nodes);
    const auto dup_nodes {std::ranges::unique(nodes)};
    nodes.erase(dup_nodes.begin(), dup_nodes.end());

    const std::size_t n {nodes.size()};
    if (n == 0) {
      throw std::invalid_argument("empty graph");
    }

    auto remap = [&](std::uint64_t id) -> std::uint32_t {
                   const auto it {std::ranges::lower_bound(nodes, id)};
                   return static_cast<std::uint32_t>(it - nodes.begin());
                 };

    std::vector<std::pair<std::uint32_t, std::uint32_t>> dir_pairs;
    dir_pairs.reserve(raw.size());
    for (const raw_edge& e : raw) {
      const std::uint32_t u {remap(e.u)};
      const std::uint32_t v {remap(e.v)};
      if (u != v) {
        dir_pairs.emplace_back(u, v);
      }
    }
    std::ranges::sort(dir_pairs);
    const auto dup_dir {std::ranges::unique(dir_pairs)};
    dir_pairs.erase(dup_dir.begin(), dup_dir.end());

    // Canonical hub selection uses directed degrees before any undirected collapse, so all algorithms on the same
    // SNAP file agree on source and sink.
    std::vector<std::uint64_t> out_deg(n, 0);
    std::vector<std::uint64_t> in_deg(n, 0);
    for (const auto& [u, v] : dir_pairs) {
      ++out_deg[u];
      ++in_deg[v];
    }

    auto better_hub = [&](std::uint32_t a, std::uint32_t b) {
                        const std::uint64_t pa {out_deg[a] * in_deg[a]};
                        const std::uint64_t pb {out_deg[b] * in_deg[b]};
                        if (pa != pb) {
                          return pa > pb;
                        }
                        if (out_deg[a] != out_deg[b]) {
                          return out_deg[a] > out_deg[b];
                        }
                        return a < b;
                      };

    std::uint32_t best1 {0};
    for (std::uint32_t v {1}; v < static_cast<std::uint32_t>(n); ++v) {
      if (better_hub(v, best1)) {
        best1 = v;
      }
    }
    std::uint32_t best2 {best1 == 0 && n > 1 ? 1U : 0U};
    if (n > 1) {
      bool has_product {false};
      for (std::uint32_t v {0}; v < static_cast<std::uint32_t>(n); ++v) {
        if (v != best1 && out_deg[v] * in_deg[v] > 0) {
          has_product = true;
          break;
        }
      }
      for (std::uint32_t v {0}; v < static_cast<std::uint32_t>(n); ++v) {
        if (v == best1) {
          continue;
        }
        if (has_product) {
          if (better_hub(v, best2)) {
            best2 = v;
          }
        }
        else if (in_deg[v] > in_deg[best2] || (in_deg[v] == in_deg[best2] && v < best2)) {
          best2 = v;
        }
      }
    }

    loaded_graph out;
    out.vertex_count   = n;
    out.default_source = best1;
    out.default_sink   = best2;

    if (undirected) {
      std::vector<std::pair<std::uint32_t, std::uint32_t>> undir;
      undir.reserve(dir_pairs.size());
      for (const auto& [u, v] : dir_pairs) {
        undir.emplace_back(std::min(u, v), std::max(u, v));
      }
      std::ranges::sort(undir);
      const auto dup_undir {std::ranges::unique(undir)};
      undir.erase(dup_undir.begin(), dup_undir.end());
      out.edges.reserve(undir.size());
      for (const auto& [u, v] : undir) {
        out.edges.emplace_back(u, v, edge_weight(u, v));
      }
    }
    else {
      out.edges.reserve(dir_pairs.size());
      for (const auto& [u, v] : dir_pairs) {
        out.edges.emplace_back(u, v, edge_weight(u, v));
      }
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

  bool is_undirected_algo(std::string_view algo) noexcept
  {
    return algo == "cc" || algo == "mst" || algo == "bridges" || algo == "matching";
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

    const bool                          undirected {is_undirected_algo(algo)};
    const auto                          t_load_0   {std::chrono::steady_clock::now()};
    const std::string                   text       {compete::read_file_text(path)};
    const std::vector<raw_edge>         raw        {parse_snap_edges(text)};
    loaded_graph                        loaded     {build_loaded_graph(raw, undirected)};
    const std::size_t                   n          {loaded.vertex_count};
    const std::size_t                   m          {loaded.edges.size()};
    const std::uint32_t                 source     {source_opt.value_or(loaded.default_source)};
    const std::uint32_t                 sink       {sink_opt.value_or(loaded.default_sink)};

    std::string                         answer;
    double                              load_s     {0.0};
    double                              algo_s     {0.0};

    if (algo == "bipartite_matching") {
      std::vector<std::vector<std::uint32_t>> adjacency(n);
      for (const lg::edge& e : loaded.edges) {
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
      const lg::graph g        {n, std::move(loaded.edges)};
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
      const lg::digraph g        {n, std::move(loaded.edges)};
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

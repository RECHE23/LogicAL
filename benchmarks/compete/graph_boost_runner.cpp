// Boost Graph Library competitor for the same SNAP tasks as graph_runner. Built only when CMake finds
// boost/graph/adjacency_list.hpp (Debian package libboost-graph-dev) and defines LOGICAL_COMPETE_BOOST.
// Load (parse, canonicalise, build the BGL graph) is outside the timed section; `seconds` is the algorithm call.
#include "common.hpp"

#if !defined(LOGICAL_COMPETE_BOOST)

int main(int    argc,
         char** argv)
{
  const std::string instance {argc >= 3 ? (std::string {argv[1]} + ":" + argv[2]) : "graph_boost_runner"};
  logical::compete::emit_json_line("boost", instance, "UNSUPPORTED", 0.0, logical::compete::peak_rss_kb());
  return 3;
}

#else

#include "snap_load.hpp"

#include <boost/graph/adjacency_list.hpp>
#include <boost/graph/biconnected_components.hpp>
#include <boost/graph/breadth_first_search.hpp>
#include <boost/graph/connected_components.hpp>
#include <boost/graph/dijkstra_shortest_paths.hpp>
#include <boost/graph/kruskal_min_spanning_tree.hpp>
#include <boost/graph/max_cardinality_matching.hpp>
#include <boost/graph/push_relabel_max_flow.hpp>
#include <boost/graph/strong_components.hpp>
#include <boost/pending/disjoint_sets.hpp>
#include <boost/range/iterator_range.hpp>
#include <boost/property_map/property_map.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  namespace compete = logical::compete;

  using weight_prop  = boost::property<boost::edge_weight_t, std::int64_t>;
  using indexed_prop = boost::property<boost::edge_weight_t,
                                       std::int64_t,
                                       boost::property<boost::edge_index_t, std::size_t>>;
  using digraph = boost::adjacency_list<boost::vecS, boost::vecS, boost::directedS, boost::no_property, weight_prop>;
  using ugraph  = boost::adjacency_list<boost::vecS, boost::vecS, boost::undirectedS, boost::no_property, indexed_prop>;

  using flow_traits = boost::adjacency_list_traits<boost::vecS, boost::vecS, boost::directedS>;
  struct flow_edge
  {
    std::int64_t                   capacity {0};
    std::int64_t                   residual {0};
    flow_traits::edge_descriptor   reverse  {};
  };
  using flow_graph = boost::adjacency_list<boost::vecS, boost::vecS, boost::directedS, boost::no_property, flow_edge>;

  template <typename Graph>
  typename boost::graph_traits<Graph>::vertex_descriptor vx(std::uint32_t id)
  {
    return static_cast<typename boost::graph_traits<Graph>::vertex_descriptor>(id);
  }

  std::size_t max_of(const std::vector<int>& label,
                     int                     count)
  {
    std::vector<std::size_t> sizes(static_cast<std::size_t>(count), 0);
    for (const int id : label) {
      ++sizes[static_cast<std::size_t>(id)];
    }
    std::size_t largest {0};
    for (const std::size_t s : sizes) {
      largest = std::max(largest, s);
    }
    return largest;
  }

  digraph make_digraph(const compete::snap_graph& loaded)
  {
    digraph g {loaded.vertex_count};
    for (const compete::snap_edge& e : loaded.edges) {
      boost::add_edge(vx<digraph>(e.source), vx<digraph>(e.target), e.weight, g);
    }
    return g;
  }

  ugraph make_ugraph(const compete::snap_graph& loaded)
  {
    ugraph      g     {loaded.vertex_count};
    std::size_t index {0};
    for (const compete::snap_edge& e : loaded.edges) {
      const auto ed = boost::add_edge(vx<ugraph>(e.source), vx<ugraph>(e.target), g).first;
      boost::put(boost::edge_weight, g, ed, e.weight);
      boost::put(boost::edge_index, g, ed, index);
      ++index;
    }
    return g;
  }

  flow_graph make_flow(const compete::snap_graph& loaded)
  {
    flow_graph g {loaded.vertex_count};
    for (const compete::snap_edge& e : loaded.edges) {
      const auto fwd = boost::add_edge(vx<flow_graph>(e.source), vx<flow_graph>(e.target), g).first;
      const auto rev = boost::add_edge(vx<flow_graph>(e.target), vx<flow_graph>(e.source), g).first;
      g[fwd].capacity = e.weight;
      g[fwd].residual = e.weight;
      g[fwd].reverse  = rev;
      g[rev].capacity = 0;
      g[rev].residual = 0;
      g[rev].reverse  = fwd;
    }
    return g;
  }

  ugraph make_bipartite(const compete::snap_graph& loaded)
  {
    const auto  n = static_cast<typename boost::graph_traits<ugraph>::vertex_descriptor>(loaded.vertex_count);
    ugraph      g     {loaded.vertex_count * 2U};
    std::size_t index {0};
    for (const compete::snap_edge& e : loaded.edges) {
      const auto ed = boost::add_edge(vx<ugraph>(e.source), vx<ugraph>(e.target) + n, g).first;
      boost::put(boost::edge_index, g, ed, index);
      ++index;
    }
    return g;
  }

  std::size_t matching_edges(const ugraph& g)
  {
    using vertex = boost::graph_traits<ugraph>::vertex_descriptor;
    std::vector<vertex> mate(boost::num_vertices(g), boost::graph_traits<ugraph>::null_vertex());
    boost::edmonds_maximum_cardinality_matching(g, mate.data());
    return static_cast<std::size_t>(boost::matching_size(g, mate.data()));
  }

  std::string run_directed(const digraph&   g,
                           std::string_view algo,
                           std::uint32_t    source)
  {
    const auto n   = static_cast<std::size_t>(boost::num_vertices(g));
    const auto src = vx<digraph>(source);
    if (algo == "bfs") {
      std::vector<std::int64_t> dist(n, std::numeric_limits<std::int64_t>::max());
      dist[src] = 0;
      boost::breadth_first_search(
        g,
        src,
        boost::visitor(boost::make_bfs_visitor(boost::record_distances(dist.data(), boost::on_tree_edge()))));
      std::size_t  reached {0};
      std::int64_t sum     {0};
      for (const std::int64_t d : dist) {
        if (d != std::numeric_limits<std::int64_t>::max()) {
          ++reached;
          sum += d;
        }
      }
      return "reached=" + std::to_string(reached) + ",dist_sum=" + std::to_string(sum);
    }
    if (algo == "scc") {
      std::vector<int> label(n, 0);
      const int        count {static_cast<int>(boost::strong_components(g, label.data()))};
      return "count=" + std::to_string(count) + ",max_size=" + std::to_string(max_of(label, count));
    }
    if (algo == "wcc") {
      // Weak connectivity: BGL's disjoint sets, one union per arc of the digraph itself, no copy (what
      // incremental_components does; called directly, its edge iterator trips GCC's -Wmaybe-uninitialized).
      std::vector<std::size_t>                         rank(n, 0);
      std::vector<std::size_t>                         parent(n, 0);
      boost::disjoint_sets<std::size_t*, std::size_t*> sets {rank.data(), parent.data()};
      for (std::size_t v {0}; v < n; ++v) {
        sets.make_set(v);
      }
      for (std::size_t u {0}; u < n; ++u) {
        for (const auto arc : boost::make_iterator_range(boost::out_edges(u, g))) {
          sets.union_set(u, boost::target(arc, g));
        }
      }
      std::vector<std::size_t> size(n, 0);
      std::size_t              count {0};
      std::size_t              most  {0};
      for (std::size_t v {0}; v < n; ++v) {
        const std::size_t root {sets.find_set(v)};
        count += (size[root] == 0U) ? 1U : 0U;
        ++size[root];
        most = std::max(most, size[root]);
      }
      return "count=" + std::to_string(count) + ",max_size=" + std::to_string(most);
    }
    if (algo == "dijkstra") {
      std::vector<std::int64_t> dist(n, std::numeric_limits<std::int64_t>::max());
      boost::dijkstra_shortest_paths(
        g,
        src,
        boost::distance_map(dist.data()).weight_map(boost::get(boost::edge_weight, g)));
      std::size_t  reached {0};
      std::int64_t sum     {0};
      for (const std::int64_t d : dist) {
        if (d != std::numeric_limits<std::int64_t>::max()) {
          ++reached;
          sum += d;
        }
      }
      return "reached=" + std::to_string(reached) + ",dist_sum=" + std::to_string(sum);
    }
    throw std::invalid_argument("unknown graph algorithm: " + std::string {algo});
  }

  std::string run_undirected(const ugraph&    g,
                             std::string_view algo)
  {
    const auto n = static_cast<std::size_t>(boost::num_vertices(g));
    if (algo == "cc") {
      std::vector<int> label(n, 0);
      const int        count {static_cast<int>(boost::connected_components(g, label.data()))};
      return "count=" + std::to_string(count) + ",max_size=" + std::to_string(max_of(label, count));
    }
    if (algo == "mst") {
      using edge = boost::graph_traits<ugraph>::edge_descriptor;
      std::vector<edge> tree;
      boost::kruskal_minimum_spanning_tree(g, std::back_inserter(tree));
      std::int64_t total {0};
      for (const edge ed : tree) {
        total += boost::get(boost::edge_weight, g, ed);
      }
      return "edges=" + std::to_string(tree.size()) + ",weight=" + std::to_string(total);
    }
    if (algo == "bridges") {
      const auto  m = static_cast<std::size_t>(boost::num_edges(g));
      std::size_t bridges {0};
      if (m > 0) {
        std::vector<std::size_t> component(m, 0);
        boost::biconnected_components(
          g,
          boost::make_iterator_property_map(component.begin(), boost::get(boost::edge_index, g)));
        const std::size_t        top {*std::max_element(component.begin(), component.end())};
        std::vector<std::size_t> freq(top + 1U, 0);
        for (const std::size_t id : component) {
          ++freq[id];
        }
        for (const std::size_t f : freq) {
          if (f == 1U) {
            ++bridges;
          }
        }
      }
      using vertex = boost::graph_traits<ugraph>::vertex_descriptor;
      std::vector<vertex> cuts;
      boost::articulation_points(g, std::back_inserter(cuts));
      std::ranges::sort(cuts);
      const auto dup {std::ranges::unique(cuts)};
      cuts.erase(dup.begin(), dup.end());
      return "bridges=" + std::to_string(bridges) + ",articulation_points=" + std::to_string(cuts.size());
    }
    if (algo == "matching") {
      return "size=" + std::to_string(matching_edges(g));
    }
    throw std::invalid_argument("unknown graph algorithm: " + std::string {algo});
  }
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 3) {
    (void)std::fprintf(stderr,
                       "usage: graph_boost_runner <file.txt> <algo> [--source <u>] [--sink <v>] [--instance <name>]\n");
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
        (void)std::fprintf(stderr, "graph_boost_runner: unknown or incomplete option '%s'\n", argv[i]);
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
      const ugraph bg        {make_bipartite(loaded)};
      const auto   t_algo_0  {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      answer = "size=" + std::to_string(matching_edges(bg));
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else if (algo == "maxflow") {
      flow_graph         fg       {make_flow(loaded)};
      const auto         t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      const std::int64_t flow     {boost::push_relabel_max_flow(
                                     fg,
                                     vx<flow_graph>(source),
                                     vx<flow_graph>(sink),
                                     boost::get(&flow_edge::capacity, fg),
                                     boost::get(&flow_edge::residual, fg),
                                     boost::get(&flow_edge::reverse, fg),
                                     boost::get(boost::vertex_index, fg))};
      answer = "flow=" + std::to_string(flow);
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else if (undirected) {
      const ugraph g        {make_ugraph(loaded)};
      const auto   t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      answer = run_undirected(g, algo);
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }
    else {
      const digraph g        {make_digraph(loaded)};
      const auto    t_algo_0 {std::chrono::steady_clock::now()};
      load_s = std::chrono::duration<double> {t_algo_0 - t_load_0}.count();
      answer = run_directed(g, algo, source);
      const auto t_algo_1 {std::chrono::steady_clock::now()};
      algo_s = std::chrono::duration<double> {t_algo_1 - t_algo_0}.count();
    }

    compete::emit_json_line(
      "boost",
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
    compete::emit_json_line("boost", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

#endif

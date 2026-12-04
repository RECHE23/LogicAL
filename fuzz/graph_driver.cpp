// The graph layer's fuzz driver: reads problems on standard input, writes one answer line per problem on standard
// output. fuzz/graph.py writes the problems and checks the answers against networkx and against their certificates.
//
// A problem is whitespace-separated integers after an operation name:
//
//   <op> <directed> <n> <m> <a> <b>
//   <u> <v> <w>        (m edge lines: endpoints and integer weight)
//
// `directed` is 0 or 1; `a` and `b` are the operation's parameters (a source, a sink, a budget), 0 when unused.
// An absent vertex is written -1 (no_vertex), an unreachable distance "inf". The answers, by operation:
//
//   bfs       a = source       k order[k] distance[n] parent[n]
//   dfs       a = source       k order[k]
//   dfsall                     n order[n]
//   cc                         count label[n]        (weakly connected when directed)
//   scc                        count label[n]
//   topo                       "cycle" | order[n]
//   bipartite                  "yes" side[n] | "no" k cycle[k]
//   unweighted a = source      distance[n] parent[n]
//   dijkstra  a = source       distance[n] parent[n]
//   bellman   a = source       "cycle" k cycle[k] | "ok" distance[n] parent[n]
//   floyd                      "cycle" | distance[n*n]
//   mst                        kruskal_total prim_total k kruskal_edges[k] prim_k
//   maxflow   a = s, b = t     value flow[m] k side[k] c cut[c]
//   hk        a = right count  size left_mate[n]      (n left vertices; edges u v join left u to right v)
//   matching                   size mate[n]
//   clique    a = budget       optimal k clique[k]    (budget 0: unlimited)
//   color                      greedy_count greedy[n] dsatur_count dsatur[n]
//   cuts                       k points[k] c bridges[c]
//   euler                      circuit path, each "none" | "walk" k vertices[k+1] edges[k]
//   closure                    per vertex: k reached[k]
//
// An exception is answered "error <kind>" (invalid_argument, out_of_range, length_error). With `--time`, the time
// each problem took to solve (input parsing excluded) is written to standard error as "<op> <seconds>".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "logical/graph/graph.hpp"

namespace {

  namespace lg = logical::graph;

  //! \brief The whole of standard input.
  std::string read_all()
  {
    std::string text;
    char        buffer[1 << 16];
    std::size_t got {0};
    while ((got = std::fread(buffer, 1, sizeof(buffer), stdin)) > 0) {
      text.append(buffer, got);
    }
    return text;
  }

  //! \brief A cursor over whitespace-separated tokens.
  class tokens
  {
  public:

    explicit tokens(std::string_view text) : text_ {text}
    {}

    bool next(std::string_view& out)
    {
      while (at_ < text_.size() && std::strchr(" \t\r\n", text_[at_]) != nullptr) {
        ++at_;
      }
      if (at_ == text_.size()) {
        return false;
      }
      const std::size_t start {at_};
      while (at_ < text_.size() && std::strchr(" \t\r\n", text_[at_]) == nullptr) {
        ++at_;
      }
      out = text_.substr(start, at_ - start);
      return true;
    }

    std::int64_t integer()
    {
      std::string_view token;
      if (!next(token)) {
        std::fprintf(stderr, "graph_driver: truncated problem\n");
        std::exit(2);
      }
      return std::strtoll(std::string(token).c_str(), nullptr, 10);
    }

  private:

    std::string_view text_;
    std::size_t      at_ {0};
  };

  //! \brief The answer line being built.
  class line
  {
  public:

    line& operator<<(std::int64_t value)
    {
      text_ += std::to_string(value);
      text_ += ' ';
      return *this;
    }

    line& operator<<(std::string_view word)
    {
      text_ += word;
      text_ += ' ';
      return *this;
    }

    //! \brief A vertex or a count, `no_vertex` written -1.
    line& vertex(std::uint32_t v)
    {
      return *this << (v == lg::no_vertex ? std::int64_t {-1} : std::int64_t {v});
    }

    //! \brief A distance, written "inf" where nothing is \p reached.
    line& distance(std::int64_t d,
                   bool         reached)
    {
      return reached ? *this << d : *this << std::string_view {"inf"};
    }

    line& vertices(const std::vector<std::uint32_t>& vs,
                   bool                              counted)
    {
      if (counted) {
        *this << static_cast<std::int64_t>(vs.size());
      }
      for (const std::uint32_t v : vs) {
        vertex(v);
      }
      return *this;
    }

    line& size(std::size_t n)
    {
      return *this << static_cast<std::int64_t>(n);
    }

    void emit()
    {
      if (!text_.empty()) {
        text_.back() = '\n';
      }
      else {
        text_ = "\n";
      }
      std::fputs(text_.c_str(), stdout);
    }

  private:

    std::string text_;
  };

  void write_paths(line&                     out,
                   const lg::shortest_paths& paths)
  {
    for (std::size_t v {0}; v < paths.distance.size(); ++v) {
      out.distance(paths.distance[v], paths.reached[v]);
    }
    out.vertices(paths.parent, false);
  }

  template <bool Directed>
  void write_walk(line&                                out,
                  const std::optional<lg::euler_walk>& walk)
  {
    if (!walk) {
      out << "none";
      return;
    }
    out << "walk";
    out.size(walk->edges.size());
    out.vertices(walk->vertices, false);
    out.vertices(walk->edges, false);
  }

  //! \brief Answers the operations that read a graph of either kind.
  template <bool Directed>
  void solve_either(std::string_view                 op,
                    const lg::basic_graph<Directed>& g,
                    std::uint32_t                    a,
                    std::uint32_t                    b,
                    line&                            out)
  {
    if (op == "bfs") {
      const auto walk {lg::bfs(g, a)};
      out.vertices(walk.order, true);
      std::vector<bool> reached(g.vertex_count(), false);
      for (const std::uint32_t v : walk.order) {
        reached[v] = true;
      }
      write_paths(out, {.distance = walk.distance, .parent = walk.parent, .reached = reached});
    }
    else if (op == "dfs") {
      out.vertices(lg::dfs_order(g, a), true);
    }
    else if (op == "dfsall") {
      out.vertices(lg::dfs_order(g), true);
    }
    else if (op == "unweighted") {
      write_paths(out, lg::unweighted_shortest_paths(g, a));
    }
    else if (op == "dijkstra") {
      write_paths(out, lg::dijkstra(g, a));
    }
    else if (op == "bellman") {
      const auto result {lg::bellman_ford(g, a)};
      if (result.negative_cycle) {
        out << "cycle";
        out.vertices(result.cycle, true);
      }
      else {
        out << "ok";
        write_paths(out, result.paths);
      }
    }
    else if (op == "floyd") {
      const auto m {lg::floyd_warshall(g)};
      if (m.negative_cycle) {
        out << "cycle";
      }
      else {
        for (std::size_t k {0}; k < m.distance.size(); ++k) {
          out.distance(m.distance[k], m.reachable[k]);
        }
      }
    }
    else if (op == "maxflow") {
      const auto result {lg::max_flow(g, a, b)};
      out << result.value;
      for (const std::int64_t f : result.flow) {
        out << f;
      }
      out.vertices(result.source_side, true);
      out.vertices(result.cut, true);
    }
    else if (op == "euler") {
      write_walk<Directed>(out, lg::eulerian_circuit(g));
      write_walk<Directed>(out, lg::eulerian_path(g));
    }
    else {
      throw std::invalid_argument("unknown operation for this kind of graph");
    }
  }

  void solve_undirected(std::string_view op,
                        const lg::graph& g,
                        std::uint32_t    a,
                        std::uint32_t    b,
                        line&            out)
  {
    if (op == "cc") {
      const auto c {lg::connected_components(g)};
      out.size(c.count).vertices(c.label, false);
    }
    else if (op == "bipartite") {
      const auto result {lg::bipartition(g)};
      if (result.bipartite) {
        out << "yes";
        for (const std::uint8_t s : result.side) {
          out << std::int64_t {s};
        }
      }
      else {
        out << "no";
        out.vertices(result.odd_cycle, true);
      }
    }
    else if (op == "mst") {
      const auto k {lg::kruskal(g)};
      const auto p {lg::prim(g)};
      out << k.total_weight << p.total_weight;
      out.vertices(k.edges, true);
      out.size(p.edges.size());
    }
    else if (op == "matching") {
      const auto m {lg::maximum_matching(g)};
      out.size(m.size).vertices(m.mate, false);
    }
    else if (op == "clique") {
      const auto c {a == 0 ? lg::maximum_clique(g) : lg::maximum_clique(g, a)};
      out << std::int64_t {c.optimal ? 1 : 0};
      out.vertices(c.clique, true);
    }
    else if (op == "color") {
      const auto greedy {lg::greedy_coloring(g)};
      const auto dsatur {lg::dsatur_coloring(g)};
      out.size(greedy.color_count).vertices(greedy.color, false);
      out.size(dsatur.color_count).vertices(dsatur.color, false);
    }
    else if (op == "cuts") {
      const auto both {lg::articulation_points_and_bridges(g)};
      out.vertices(both.articulation_points, true).vertices(both.bridges, true);
    }
    else {
      solve_either(op, g, a, b, out);
    }
  }

  void solve_directed(std::string_view   op,
                      const lg::digraph& g,
                      std::uint32_t      a,
                      std::uint32_t      b,
                      line&              out)
  {
    if (op == "cc") {
      const auto c {lg::weakly_connected_components(g)};
      out.size(c.count).vertices(c.label, false);
    }
    else if (op == "scc") {
      const auto c {lg::strongly_connected_components(g)};
      out.size(c.count).vertices(c.label, false);
    }
    else if (op == "topo") {
      const auto order {lg::topological_order(g)};
      if (order) {
        out.vertices(*order, false);
      }
      else {
        out << "cycle";
      }
    }
    else if (op == "closure") {
      for (const auto& reach : lg::transitive_closure(g)) {
        out.size(reach.count());
        for (std::size_t w {reach.find_first()}; w != logical::dynamic_bitset::npos; w = reach.find_next(w)) {
          out.size(w);
        }
      }
    }
    else {
      solve_either(op, g, a, b, out);
    }
  }
} // namespace

int main(int    argc,
         char** argv)
{
  const bool        timed {argc > 1 && std::string_view {argv[1]} == "--time"};
  const std::string text  {read_all()};
  tokens            input {text};
  std::string_view  op;
  while (input.next(op)) {
    const std::string      name     {op};
    const bool             directed {input.integer() != 0};
    const auto             n        {static_cast<std::size_t>(input.integer())};
    const auto             m        {static_cast<std::size_t>(input.integer())};
    const auto             a        {static_cast<std::uint32_t>(input.integer())};
    const auto             b        {static_cast<std::uint32_t>(input.integer())};
    std::vector<lg::edge>  edges;
    edges.reserve(m);
    for (std::size_t k {0}; k < m; ++k) {
      const auto u {static_cast<std::uint32_t>(input.integer())};
      const auto v {static_cast<std::uint32_t>(input.integer())};
      edges.emplace_back(u, v, input.integer());
    }
    line       out;
    const auto start {std::chrono::steady_clock::now()};
    try {
      if (name == "hk") {
        std::vector<std::vector<std::uint32_t>> adjacency(n);
        for (const lg::edge& e : edges) {
          if (e.source >= n) {
            throw std::out_of_range("not a left vertex");
          }
          adjacency[e.source].push_back(e.target);
        }
        const auto matching {lg::hopcroft_karp(n, a, adjacency)};
        out.size(matching.size).vertices(matching.left_mate, false);
      }
      else if (directed) {
        solve_directed(name, lg::digraph(n, std::move(edges)), a, b, out);
      }
      else {
        solve_undirected(name, lg::graph(n, std::move(edges)), a, b, out);
      }
    } catch (const std::invalid_argument&) {
      out = line {};
      out << "error invalid_argument";
    } catch (const std::out_of_range&) {
      out = line {};
      out << "error out_of_range";
    } catch (const std::length_error&) {
      out = line {};
      out << "error length_error";
    }
    const std::chrono::duration<double> spent {std::chrono::steady_clock::now() - start};
    if (timed) {
      std::fprintf(stderr, "%s %.9f\n", name.c_str(), spent.count());
    }
    out.emit();
  }
  return 0;
}

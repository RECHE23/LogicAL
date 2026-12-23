// LogicAL: the Python extension module, its `graph` layer: the immutable CSR graphs as two types (Graph, DiGraph) and
// the algorithms as functions over them. Vertices cross the boundary as indices 0 … n-1 and edges by their index in
// the edge list; logical.graph is the Python surface that adds vertex labels and networkx's shapes.
#include "binding.hpp"

#include <logical/graph/graph.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lg = logical::graph;

// A function bound with `def` may take or return a graph itself.
SCIFORGE_WRAPPED(lg::graph)
SCIFORGE_WRAPPED(lg::digraph)

namespace logical_binding {

  namespace {

    // ----------------------------------------------------------------------------------------------------------------
    // Construction.
    // ----------------------------------------------------------------------------------------------------------------

    //! An edge read from Python: `(u, v)` or `(u, v, w)`, a tuple or any iterable.
    lg::edge read_edge(PyObject  * item,
                       std::size_t vertex_count,
                       bool        weighted_elsewhere)
    {
      std::vector<PyObject*> parts;
      std::vector<ref>       held; // keeps a non-tuple's items alive
      if (PyTuple_Check(item)) {
        const Py_ssize_t size {PyTuple_Size(item)};
        for (Py_ssize_t i {0}; i < size; ++i) {
          parts.push_back(PyTuple_GetItem(item, i));
        }
      }
      else {
        for_each_item(item, "an edge", [&](PyObject* part) {
                        held.emplace_back(Py_NewRef(part));
                        parts.push_back(part);
                      });
      }
      if (parts.size() != 2 && parts.size() != 3) {
        raise(PyExc_ValueError, "an edge must be (u, v) or (u, v, weight), got " + std::to_string(parts.size()) +
              " items");
      }
      if (parts.size() == 3 && weighted_elsewhere) {
        raise(PyExc_ValueError, "an edge (u, v, weight) given with weights: give the weights once");
      }
      lg::edge e;
      e.source = read_index(parts[0], "vertex", vertex_count);
      e.target = read_index(parts[1], "vertex", vertex_count);
      e.weight = parts.size() == 3 ? read_int64(parts[2], "a weight") : 1;
      return e;
    }

    /*!
     * The graph over `n` vertices with `edges` (an iterable of `(u, v)` or `(u, v, w)`), the weights from `weights`
     * (an iterable parallel to the edges) when it is not None. The CSR is built without the GIL when large.
     */
    template <bool Directed>
    lg::basic_graph<Directed> make_graph(PyObject* n,
                                         PyObject* edges,
                                         PyObject* weights)
    {
      return translated([&] {
                          const std::size_t     vertex_count {read_count(n, "n", std::size_t {lg::no_vertex} - 1)};
                          const bool            weighted {weights != Py_None};
                          std::vector<lg::edge> list;
                          for_each_item(edges, "the edges", [&](PyObject* item) { list.push_back(read_edge(item, vertex_count, weighted)); });
                          if (weighted) {
                            std::size_t i {0};
                            for_each_item(weights, "the weights", [&](PyObject* item) {
                                            if (i == list.size()) {
                                              raise(PyExc_ValueError, "more weights than edges");
                                            }
                                            list[i].weight = read_int64(item, "a weight");
                                            ++i;
                                          });
                            if (i != list.size()) {
                              raise(PyExc_ValueError, "fewer weights than edges");
                            }
                          }
                          const std::size_t work {vertex_count + list.size()};
                          return without_gil(releases_gil(work), [&] { return lg::basic_graph<Directed> {vertex_count, std::move(list)}; });
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Reading a graph argument.
    // ----------------------------------------------------------------------------------------------------------------

    template <bool Directed>
    bool is_a(PyObject* object)
    {
      PyObject* type {sb::class_type<lg::basic_graph<Directed>>()};
      return type != nullptr && PyObject_TypeCheck(object, reinterpret_cast<PyTypeObject*>(type)) != 0;
    }

    //! `visit(g)` for the Graph or DiGraph `object` is; TypeError for anything else.
    template <class F>
    decltype(auto) visit_graph(PyObject * object, F && visit)
    {
      if (is_a<false>(object)) {
        return visit(sb::class_unwrap<lg::graph>(object));
      }
      if (is_a<true>(object)) {
        return visit(sb::class_unwrap<lg::digraph>(object));
      }
      raise(PyExc_TypeError, "expected a Graph or a DiGraph, got " + sb::py_type_name(object));
    }

    //! The undirected graph `object` must be: TypeError for a DiGraph or anything else.
    const lg::graph& undirected(PyObject  * object,
                                const char* what)
    {
      if (!is_a<false>(object)) {
        raise(PyExc_TypeError, std::string {what} + " needs an undirected Graph, got " + sb::py_type_name(object));
      }
      return sb::class_unwrap<lg::graph>(object);
    }

    //! The directed graph `object` must be: TypeError for a Graph or anything else.
    const lg::digraph& directed(PyObject  * object,
                                const char* what)
    {
      if (!is_a<true>(object)) {
        raise(PyExc_TypeError, std::string {what} + " needs a DiGraph, got " + sb::py_type_name(object));
      }
      return sb::class_unwrap<lg::digraph>(object);
    }

    template <bool Directed>
    std::size_t size_of(const lg::basic_graph<Directed>& g) noexcept
    {
      return g.vertex_count() + g.arc_count();
    }

    //! Whether a computation cubic in the vertex count releases the GIL: from about 48 vertices (n³ past 10⁵).
    bool releases_gil_cubic(std::size_t n) noexcept
    {
      return n >= 48;
    }

    ref new_vertices(const std::vector<std::uint32_t>& vertices)
    {
      return new_int_list(vertices);
    }

    ref new_parents(const std::vector<std::uint32_t>& parents)
    {
      return new_index_list(parents, lg::no_vertex);
    }

    //! The distances, None where `reached` says no path leads (a reached vertex may lie at INT64_MAX itself).
    template <class Reached>
    ref new_distances(const std::vector<std::int64_t>& distances,
                      const Reached&                   reached,
                      std::size_t                      offset = 0)
    {
      ref list {checked(PyList_New(static_cast<Py_ssize_t>(distances.size())))};
      for (std::size_t v {0}; v < distances.size(); ++v) {
        PyList_SetItem(list.get(), static_cast<Py_ssize_t>(v),
                       (reached[offset + v] ? new_int(distances[v]) : new_none()).release());
      }
      return list;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The types' methods.
    // ----------------------------------------------------------------------------------------------------------------

    template <bool Directed>
    PyObject* vertex_count(const lg::basic_graph<Directed>& g)
    {
      return translated([&] { return new_uint(g.vertex_count()).release(); });
    }

    template <bool Directed>
    PyObject* edge_count(const lg::basic_graph<Directed>& g)
    {
      return translated([&] { return new_uint(g.edge_count()).release(); });
    }

    template <bool Directed>
    PyObject* edges_of(const lg::basic_graph<Directed>& g)
    {
      return translated([&] {
                          return new_list(g.edges(), [](const lg::edge& e) {
                                            return new_tuple(new_uint(e.source), new_uint(e.target), new_int(e.weight));
                                          })
                                 .release();
                        });
    }

    template <bool Directed>
    PyObject* neighbors_of(const lg::basic_graph<Directed>& g,
                           PyObject                       * v)
    {
      return translated([&] {
                          const std::uint32_t vertex {read_index(v, "vertex", g.vertex_count())};
                          return new_int_list(g.neighbors(vertex)).release();
                        });
    }

    template <bool Directed>
    PyObject* degree_of(const lg::basic_graph<Directed>& g,
                        PyObject                       * v)
    {
      return translated([&] {
                          const std::uint32_t vertex {read_index(v, "vertex", g.vertex_count())};
                          return new_uint(g.degree(vertex)).release();
                        });
    }

    template <bool Directed>
    PyObject* degrees_of(const lg::basic_graph<Directed>& g)
    {
      return translated([&] {
                          std::vector<std::size_t> degrees(g.vertex_count());
                          for (std::size_t v {0}; v < degrees.size(); ++v) {
                            degrees[v] = g.degree(static_cast<std::uint32_t>(v));
                          }
                          return new_int_list(degrees).release();
                        });
    }

    lg::digraph transpose_of(const lg::digraph& g)
    {
      return translated([&] { return without_gil(releases_gil(size_of(g)), [&] { return lg::transpose(g); }); });
    }

    lg::graph underlying_of(const lg::digraph& g)
    {
      return translated([&] { return without_gil(releases_gil(size_of(g)), [&] { return lg::underlying(g); }); });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Traversals and components.
    // ----------------------------------------------------------------------------------------------------------------

    PyObject* bfs(PyObject* graph,
                  PyObject* source)
    {
      return translated([&] {
                          return visit_graph(graph, [&](const auto& g) {
                                               const std::uint32_t s {read_index(source, "source", g.vertex_count())};
                                               const lg::traversal walk {without_gil(releases_gil(size_of(g)), [&] { return lg::bfs(g, s); })};
                                               return new_tuple(new_vertices(walk.order), new_parents(walk.parent)).release();
                                             });
                        });
    }

    PyObject* dfs(PyObject* graph,
                  PyObject* source)
    {
      return translated([&] {
                          return visit_graph(graph, [&](const auto& g) {
                                               std::optional<std::uint32_t> s;
                                               if (source != Py_None) {
                                                 s = read_index(source, "source", g.vertex_count());
                                               }
                                               const std::vector<std::uint32_t> order {without_gil(releases_gil(size_of(g)), [&] {
                                                                                                     return s ? lg::dfs_order(g, *s) : lg::dfs_order(g);
                                                                                                   })};
                                               return new_vertices(order).release();
                                             });
                        });
    }

    ref new_components(const lg::components& c)
    {
      return new_tuple(new_uint(c.count), new_int_list(c.label));
    }

    PyObject* connected_components(PyObject* graph)
    {
      return translated([&] {
                          if (is_a<true>(graph)) {
                            const lg::digraph& g {sb::class_unwrap<lg::digraph>(graph)};
                            return new_components(without_gil(releases_gil(size_of(g)), [&] { return lg::weakly_connected_components(g); }))
                                   .release();
                          }
                          const lg::graph& g {undirected(graph, "connected_components")};
                          return new_components(without_gil(releases_gil(size_of(g)), [&] { return lg::connected_components(g); })).release();
                        });
    }

    PyObject* strongly_connected_components(PyObject* graph)
    {
      return translated([&] {
                          const lg::digraph& g {directed(graph, "strongly_connected_components")};
                          return new_components(without_gil(releases_gil(size_of(g)), [&] { return lg::strongly_connected_components(g); }))
                                 .release();
                        });
    }

    PyObject* topological_order(PyObject* graph)
    {
      return translated([&] {
                          const lg::digraph& g {directed(graph, "topological_sort")};
                          const auto order {without_gil(releases_gil(size_of(g)), [&] { return lg::topological_order(g); })};
                          return order ? new_vertices(*order).release() : new_none().release();
                        });
    }

    PyObject* bipartition(PyObject* graph)
    {
      return translated([&] {
                          const lg::graph&             g {undirected(graph, "bipartition")};
                          const lg::bipartition_result r {without_gil(releases_gil(size_of(g)), [&] { return lg::bipartition(g); })};
                          return r.bipartite ? new_tuple(new_bool(true), new_int_list(r.side)).release()
                           : new_tuple(new_bool(false), new_vertices(r.odd_cycle)).release();
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Paths.
    // ----------------------------------------------------------------------------------------------------------------

    //! Shortest paths from `source`: method 0 by arc count, 1 Dijkstra, 2 Bellman–Ford. `(distances, parents, cycle)`,
    //! distances None where unreachable, parents -1 where none, the cycle None unless Bellman–Ford found one.
    PyObject* shortest_paths(PyObject* graph,
                             PyObject* source,
                             PyObject* method)
    {
      return translated([&] {
                          const long long how {read_integer(method, "method")};
                          if (how < 0 || how > 2) {
                            raise(PyExc_ValueError, "method must be 0 (unweighted), 1 (Dijkstra) or 2 (Bellman-Ford)");
                          }
                          return visit_graph(graph, [&](const auto& g) {
                                               const std::uint32_t s {read_index(source, "source", g.vertex_count())};
                                               const bool          release {releases_gil(size_of(g))};
                                               if (how == 2) {
                                                 const lg::bellman_ford_result r {
                                                   overflow_checked([&] { return without_gil(release, [&] { return lg::bellman_ford(g, s); }); })};
                                                 if (r.negative_cycle) {
                                                   return new_tuple(new_none(), new_none(), new_vertices(r.cycle)).release();
                                                 }
                                                 return new_tuple(new_distances(r.paths.distance, r.paths.reached), new_parents(r.paths.parent), new_none()).release();
                                               }
                                               const lg::shortest_paths p {overflow_checked([&] {
                                                                                              return without_gil(release, [&] { return how == 0 ? lg::unweighted_shortest_paths(g, s) : lg::dijkstra(g, s); });
                                                                                            })};
                                               return new_tuple(new_distances(p.distance, p.reached), new_parents(p.parent), new_none()).release();
                                             });
                        });
    }

    //! Every pair's distance (Floyd–Warshall): `(negative_cycle, rows)`, a row per vertex, None where unreachable.
    PyObject* floyd_warshall(PyObject* graph)
    {
      return translated([&] {
                          return visit_graph(graph, [&](const auto& g) {
                                               const lg::distance_matrix d {overflow_checked([&] {
                                                                                               return without_gil(releases_gil_cubic(g.vertex_count()), [&] { return lg::floyd_warshall(g); });
                                                                                             })};
                                               if (d.negative_cycle) {
                                                 return new_tuple(new_bool(true), new_none()).release();
                                               }
                                               const std::size_t n {d.vertex_count};
                                               ref               rows {checked(PyList_New(static_cast<Py_ssize_t>(n)))};
                                               for (std::size_t i {0}; i < n; ++i) {
                                                 const std::vector<std::int64_t> row(d.distance.begin() + static_cast<std::ptrdiff_t>(i * n),
                                                                                     d.distance.begin() + static_cast<std::ptrdiff_t>((i + 1) * n));
                                                 PyList_SetItem(rows.get(), static_cast<Py_ssize_t>(i), new_distances(row, d.reachable, i * n).release());
                                               }
                                               return new_tuple(new_bool(false), rows).release();
                                             });
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Trees, flows, matchings, colourings, cliques.
    // ----------------------------------------------------------------------------------------------------------------

    //! A minimum spanning forest: `(edge indices in the order chosen, total weight)`.
    PyObject* minimum_spanning_forest(PyObject* graph,
                                      bool      prim)
    {
      return translated([&] {
                          const lg::graph&          g {undirected(graph, "minimum_spanning_tree")};
                          const lg::spanning_forest f {overflow_checked([&] {
                                                                          return without_gil(releases_gil(size_of(g)), [&] { return prim ? lg::prim(g) : lg::kruskal(g); });
                                                                        })};
                          return new_tuple(new_int_list(f.edges), new_int(f.total_weight)).release();
                        });
    }

    //! `(value, flow per edge, source side, cut edge indices)`.
    PyObject* max_flow(PyObject* graph,
                       PyObject* source,
                       PyObject* sink)
    {
      return translated([&] {
                          return visit_graph(graph, [&](const auto& g) {
                                               const std::uint32_t s {read_index(source, "source", g.vertex_count())};
                                               const std::uint32_t t {read_index(sink, "sink", g.vertex_count())};
                                               const lg::flow_result r {overflow_checked([&] {
                                                                                           return without_gil(releases_gil(size_of(g)), [&] { return lg::max_flow(g, s, t); });
                                                                                         })};
                                               return new_tuple(new_int(r.value), new_int_list(r.flow), new_vertices(r.source_side), new_int_list(r.cut))
                                                      .release();
                                             });
                        });
    }

    //! A maximum bipartite matching: per left vertex its right mate, -1 when free.
    PyObject* hopcroft_karp(PyObject* left_count,
                            PyObject* right_count,
                            PyObject* adjacency)
    {
      return translated([&] {
                          const std::size_t left {read_count(left_count, "left_count", std::size_t {lg::no_vertex} - 1)};
                          const std::size_t right {read_count(right_count, "right_count", std::size_t {lg::no_vertex} - 1)};
                          std::vector<std::vector<std::uint32_t>> lists;
                          std::size_t                             arcs {0};
                          for_each_item(adjacency, "the adjacency", [&](PyObject* row) {
                                          std::vector<std::uint32_t> targets;
                                          for_each_item(row, "a left vertex's neighbours", [&](PyObject* item) {
                                                          targets.push_back(read_index(item, "right vertex", right));
                                                        });
                                          arcs += targets.size();
                                          lists.push_back(std::move(targets));
                                        });
                          if (lists.size() != left) {
                            raise(PyExc_ValueError, "the adjacency has " + std::to_string(lists.size()) + " rows for " +
                                  std::to_string(left) + " left vertices");
                          }
                          const lg::bipartite_matching r {without_gil(releases_gil(left + right + arcs), [&] {
                                                                        return lg::hopcroft_karp(left, right, lists);
                                                                      })};
                          return new_index_list(r.left_mate, lg::no_vertex).release();
                        });
    }

    //! A maximum-cardinality matching: per vertex its mate, -1 when free.
    PyObject* maximum_matching(PyObject* graph)
    {
      return translated([&] {
                          const lg::graph&    g {undirected(graph, "maximum_matching")};
                          const lg::matching r {without_gil(releases_gil_cubic(g.vertex_count()) || releases_gil(size_of(g)),
                                                            [&] { return lg::maximum_matching(g); })};
                          return new_index_list(r.mate, lg::no_vertex).release();
                        });
    }

    //! A colouring: `order` None and `dsatur` false for index order, a permutation for that order, `dsatur` for
    //! DSATUR. `(colour count, colour per vertex)`.
    PyObject* coloring(PyObject* graph,
                       PyObject* order,
                       bool      dsatur)
    {
      return translated([&] {
                          const lg::graph&           g {undirected(graph, "greedy_color")};
                          std::vector<std::uint32_t> sequence;
                          if (order != Py_None) {
                            sequence = read_vector<std::uint32_t>(order, "the order",
                                                                  [&](PyObject* item) { return read_index(item, "vertex", g.vertex_count()); });
                          }
                          const lg::coloring c {without_gil(releases_gil(size_of(g)), [&] {
                                                              if (dsatur) {
                                                                return lg::dsatur_coloring(g);
                                                              }
                                                              return order == Py_None ? lg::greedy_coloring(g) : lg::greedy_coloring(g, sequence);
                                                            })};
                          return new_tuple(new_uint(c.color_count), new_int_list(c.color)).release();
                        });
    }

    //! `(clique, proved optimal, search nodes)` within `node_limit` nodes (None: no limit).
    PyObject* max_clique(PyObject* graph,
                         PyObject* node_limit)
    {
      return translated([&] {
                          const lg::graph& g {undirected(graph, "max_clique")};
                          std::uint64_t    limit {std::numeric_limits<std::uint64_t>::max()};
                          if (node_limit != Py_None) {
                            limit = read_count(node_limit, "node_limit", largest_count);
                          }
                          // Ctrl-C stops a long search: max_clique raises KeyboardInterrupt.
                          const lg::clique_result r {interruptible(g.vertex_count() >= 32 || releases_gil(size_of(g)),
                                                                   [&](logical::stop_flag stop) { return lg::maximum_clique(g, limit, stop); })};
                          return new_tuple(new_vertices(r.clique), new_bool(r.optimal), new_uint(r.nodes)).release();
                        });
    }

    //! `(articulation points, bridge edge indices)`.
    PyObject* cut_structure(PyObject* graph)
    {
      return translated([&] {
                          const lg::graph&        g {undirected(graph, "bridges")};
                          const lg::cut_structure c {without_gil(releases_gil(size_of(g)), [&] { return lg::articulation_points_and_bridges(g); })};
                          return new_tuple(new_vertices(c.articulation_points), new_int_list(c.bridges)).release();
                        });
    }

    //! An Euler circuit (`circuit`) or path: `(vertices, edge indices)`, or None when there is none.
    PyObject* euler(PyObject* graph,
                    bool      circuit)
    {
      return translated([&] {
                          return visit_graph(graph, [&](const auto& g) {
                                               const auto walk {without_gil(releases_gil(size_of(g)), [&] {
                                                                              return circuit ? lg::eulerian_circuit(g) : lg::eulerian_path(g);
                                                                            })};
                                               if (!walk) {
                                                 return new_none().release();
                                               }
                                               return new_tuple(new_vertices(walk->vertices), new_int_list(walk->edges)).release();
                                             });
                        });
    }

    //! Per vertex, the vertices a non-empty path reaches, increasing.
    PyObject* transitive_closure(PyObject* graph)
    {
      return translated([&] {
                          const lg::digraph& g {directed(graph, "transitive_closure")};
                          const std::vector<logical::dynamic_bitset> reach {
                            without_gil(releases_gil_cubic(g.vertex_count()) || releases_gil(size_of(g)), [&] { return lg::transitive_closure(g); })};
                          return new_list(reach, [](const logical::dynamic_bitset& bits) {
                                            std::vector<std::size_t> members;
                                            for (std::size_t i {bits.find_first()}; i != logical::dynamic_bitset::npos; i = bits.find_next(i)) {
                                              members.push_back(i);
                                            }
                                            return new_int_list(members);
                                          })
                                 .release();
                        });
    }

    template <bool Directed>
    void register_methods(sb::class_<lg::basic_graph<Directed>, &sciforge_module_error>& type)
    {
      type.template def<&vertex_count<Directed>>("vertex_count", "vertex_count() -> int\nThe number of vertices.")
      .template def<&edge_count<Directed>>("edge_count", "edge_count() -> int\nThe number of edges.")
      .template def<&edges_of<Directed>>("edges", "edges() -> list[tuple[int, int, int]]\nThe edges (u, v, weight), "
                                         "in the order given.")
      .template def<&neighbors_of<Directed>>("neighbors", "neighbors(v) -> list[int]\nThe heads of the arcs leaving v.")
      .template def<&degree_of<Directed>>("degree", "degree(v) -> int\nThe number of arcs leaving v.")
      .template def<&degrees_of<Directed>>("degrees", "degrees() -> list[int]\nEvery vertex's degree.");
    }
  } // namespace

  void register_graph(module& m)
  {
    {
      auto type {m.type<lg::graph>("logical._logical.Graph")};
      type.def_init<&make_graph<false>>(sb::arg("n"), sb::arg("edges"), sb::arg("weights") = sb::none);
      register_methods(type);
    }
    {
      auto type {m.type<lg::digraph>("logical._logical.DiGraph")};
      type.def_init<&make_graph<true>>(sb::arg("n"), sb::arg("edges"), sb::arg("weights") = sb::none);
      register_methods(type);
      type.def<&transpose_of>("transpose", "transpose() -> DiGraph\nEvery arc reversed.")
      .def<&underlying_of>("underlying", "underlying() -> Graph\nThe same edges, undirected.");
    }
    m.def<&bfs>("graph_bfs", "graph_bfs(g, source) -> (order, parents)\nBreadth-first search.", sb::arg("g"),
                sb::arg("source"));
    m.def<&dfs>("graph_dfs", "graph_dfs(g, source) -> list[int]\nDepth-first preorder, from source or every vertex.",
                sb::arg("g"), sb::arg("source") = sb::none);
    m.def<&connected_components>("graph_connected_components",
                                 "graph_connected_components(g) -> (count, labels)\nThe (weakly) connected components.",
                                 sb::arg("g"));
    m.def<&strongly_connected_components>("graph_strongly_connected_components",
                                          "graph_strongly_connected_components(g) -> (count, labels)\nTarjan's, in "
                                          "reverse topological order.",
                                          sb::arg("g"));
    m.def<&topological_order>("graph_topological_order",
                              "graph_topological_order(g) -> list[int] | None\nKahn's order, None for a cycle.",
                              sb::arg("g"));
    m.def<&bipartition>("graph_bipartition",
                        "graph_bipartition(g) -> (True, sides) | (False, odd_cycle)\nA two-colouring or an odd cycle.",
                        sb::arg("g"));
    m.def<&shortest_paths>("graph_shortest_paths",
                           "graph_shortest_paths(g, source, method) -> (distances, parents, cycle)\nmethod 0 by arc "
                           "count, 1 Dijkstra, 2 Bellman-Ford.",
                           sb::arg("g"), sb::arg("source"), sb::arg("method"));
    m.def<&floyd_warshall>("graph_floyd_warshall",
                           "graph_floyd_warshall(g) -> (negative_cycle, rows)\nEvery pair's distance.", sb::arg("g"));
    m.def<&minimum_spanning_forest>("graph_minimum_spanning_forest",
                                    "graph_minimum_spanning_forest(g, prim) -> (edges, weight)\nKruskal's or Prim's.",
                                    sb::arg("g"), sb::arg("prim") = false);
    m.def<&max_flow>("graph_max_flow", "graph_max_flow(g, source, sink) -> (value, flows, source_side, cut)\nPush-relabel.",
                     sb::arg("g"), sb::arg("source"), sb::arg("sink"));
    m.def<&hopcroft_karp>("graph_hopcroft_karp",
                          "graph_hopcroft_karp(left_count, right_count, adjacency) -> list[int]\nPer left vertex, its "
                          "right mate or -1.",
                          sb::arg("left_count"), sb::arg("right_count"), sb::arg("adjacency"));
    m.def<&maximum_matching>("graph_maximum_matching",
                             "graph_maximum_matching(g) -> list[int]\nEdmonds' blossom: per vertex its mate or -1.",
                             sb::arg("g"));
    m.def<&coloring>("graph_coloring",
                     "graph_coloring(g, order, dsatur) -> (count, colors)\nGreedy in order (None: by index), or DSATUR.",
                     sb::arg("g"), sb::arg("order") = sb::none, sb::arg("dsatur") = false);
    m.def<&max_clique>("graph_max_clique",
                       "graph_max_clique(g, node_limit) -> (clique, optimal, nodes)\nBranch and bound.", sb::arg("g"),
                       sb::arg("node_limit") = sb::none);
    m.def<&cut_structure>("graph_cut_structure",
                          "graph_cut_structure(g) -> (articulation_points, bridges)\nTarjan's low links.", sb::arg("g"));
    m.def<&euler>("graph_euler", "graph_euler(g, circuit) -> (vertices, edges) | None\nHierholzer's.", sb::arg("g"),
                  sb::arg("circuit") = true);
    m.def<&transitive_closure>("graph_transitive_closure",
                               "graph_transitive_closure(g) -> list[list[int]]\nPer vertex, what it reaches.",
                               sb::arg("g"));
  }
} // namespace logical_binding

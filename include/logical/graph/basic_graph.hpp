/*!
 * \file basic_graph.hpp
 * \brief The graph representation every algorithm of `logical::graph` reads: a vertex count and an edge list, frozen
 *        into compressed sparse rows (CSR) — one offset per vertex, then the arcs leaving it, each with its target,
 *        its weight and the index of the edge it comes from.
 *
 *        Its one key idea: the structure is built once and never changes, so an algorithm walks a contiguous span of
 *        arcs per vertex, and the arc's edge index lets it name the edge it used (a bridge among parallel edges, an
 *        Euler walk, a flow) without any lookup. An undirected graph stores each edge as two arcs, one from each
 *        endpoint; a self-loop's two arcs both leave and enter its vertex. Arcs leave a vertex in the order of the
 *        edges they come from.
 */
#ifndef LOGICAL_GRAPH_BASIC_GRAPH_HPP
#define LOGICAL_GRAPH_BASIC_GRAPH_HPP

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../core/error.hpp"

namespace logical::graph {

  //! \brief The index that stands for "no vertex": an absent parent, an unmatched vertex.
  inline constexpr std::uint32_t no_vertex {std::numeric_limits<std::uint32_t>::max()};

  //! \brief The distance of a vertex no path reaches.
  inline constexpr std::int64_t unreachable {std::numeric_limits<std::int64_t>::max()};

  //! \brief One edge of an edge list: its endpoints and its integer weight (1 when the graph is unweighted).
  struct edge
  {
    std::uint32_t source {0}; //!< The tail (the first endpoint of an undirected edge).
    std::uint32_t target {0}; //!< The head (the second endpoint of an undirected edge).
    std::int64_t  weight {1}; //!< The weight, the length or the capacity, as the algorithm reads it.

    //! \brief The edge `0 → 0` of weight 1.
    constexpr edge() = default;

    /*!
     * \brief The edge `source → target`.
     * \param s The tail.
     * \param t The head.
     * \param w The weight.
     */
    constexpr edge(std::uint32_t s,
                   std::uint32_t t,
                   std::int64_t  w = 1) noexcept : source {s}, target {t}, weight {w}
    {}

    //! \brief Whether both edges have the same endpoints, in the same order, and the same weight.
    friend constexpr bool operator==(const edge&,
                                     const edge&) = default;
  };

  namespace detail {

    //! \brief `a + b`, throwing `std::out_of_range` naming \p what if the sum leaves `std::int64_t`.
    constexpr std::int64_t checked_add(std::int64_t a,
                                       std::int64_t b,
                                       const char * what)
    {
      if ((b > 0 && a > std::numeric_limits<std::int64_t>::max() - b)
          || (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b)) {
        throw index_error(what);
      }
      return a + b;
    }

    //! \brief Throws `std::length_error` naming \p what unless \p count items can be indexed by `std::uint32_t`
    //!        below `no_vertex`.
    constexpr void check_count(std::size_t count,
                               const char* what)
    {
      if (count >= no_vertex) {
        throw size_error(what);
      }
    }

    //! \brief \p i narrowed to a vertex index; the callers guarantee it fits.
    constexpr std::uint32_t index(std::size_t i) noexcept
    {
      return static_cast<std::uint32_t>(i);
    }
  } // namespace detail

  /*!
   * \brief An immutable graph over the vertices `0, …, n-1`, stored as compressed sparse rows.
   *
   *        Parallel edges and self-loops are kept as given. `Directed` selects the reading of an edge: one arc
   *        `source → target`, or two arcs, `source → target` and `target → source`.
   * \tparam Directed Whether an edge is an arc.
   */
  template <bool Directed>
  class basic_graph
  {
  public:

    //! \brief Whether an edge is a single arc.
    static constexpr bool directed {Directed};

    //! \brief The number of arcs an edge becomes: one if directed, two otherwise.
    static constexpr std::size_t arcs_per_edge {std::size_t {2} - std::size_t {Directed}};

    //! \brief The graph with no vertex.
    constexpr basic_graph() : offsets_(1, 0)
    {}

    /*!
     * \brief The graph over \p vertex_count vertices with the edges \p edges, edge `i` keeping index `i`.
     * \param vertex_count The number of vertices.
     * \param edges        The edges; every endpoint below \p vertex_count.
     * \throws std::length_error  if \p vertex_count or the number of arcs does not fit a `std::uint32_t` index.
     * \throws std::out_of_range  if an endpoint is not a vertex.
     */
    constexpr basic_graph(std::size_t       vertex_count,
                          std::vector<edge> edges) : edges_ {std::move(edges)}
    {
      detail::check_count(vertex_count, "logical::graph::basic_graph: too many vertices");
      detail::check_count(edges_.size() * arcs_per_edge, "logical::graph::basic_graph: too many arcs");
      offsets_.assign(vertex_count + 1, 0);
      for (const edge& e : edges_) {
        if (e.source >= vertex_count || e.target >= vertex_count) {
          throw index_error("logical::graph::basic_graph: an edge endpoint is not a vertex");
        }
        ++offsets_[e.source + 1];
        if constexpr (!Directed) {
          ++offsets_[e.target + 1];
        }
      }
      for (std::size_t v {0}; v < vertex_count; ++v) {
        offsets_[v + 1] += offsets_[v];
      }
      const std::size_t arcs {offsets_[vertex_count]};
      targets_.assign(arcs, 0);
      weights_.assign(arcs, 0);
      arc_edges_.assign(arcs, 0);
      std::vector<std::size_t> cursor(offsets_.begin(), offsets_.end() - 1);
      for (std::size_t i {0}; i < edges_.size(); ++i) {
        const edge& e {edges_[i]};
        place(cursor[e.source]++, e.target, e.weight, i);
        if constexpr (!Directed) {
          place(cursor[e.target]++, e.source, e.weight, i);
        }
      }
    }

    //! \brief The number of vertices.
    [[nodiscard]] constexpr std::size_t vertex_count() const noexcept
    {
      return offsets_.size() - 1;
    }

    //! \brief The number of edges, as given (a self-loop or a parallel edge counts once).
    [[nodiscard]] constexpr std::size_t edge_count() const noexcept
    {
      return edges_.size();
    }

    //! \brief The number of arcs: the edge count if directed, twice it otherwise.
    [[nodiscard]] constexpr std::size_t arc_count() const noexcept
    {
      return targets_.size();
    }

    //! \brief The edges, in the order given.
    [[nodiscard]] constexpr const std::vector<edge>& edges() const noexcept
    {
      return edges_;
    }

    /*!
     * \brief The heads of the arcs leaving \p v, in edge order (a vertex appears once per parallel arc).
     * \throws std::out_of_range if \p v is not a vertex.
     */
    [[nodiscard]] constexpr std::span<const std::uint32_t> neighbors(std::uint32_t v) const
    {
      check_vertex(v);
      return {targets_.data() + offsets_[v], targets_.data() + offsets_[v + 1]};
    }

    /*!
     * \brief The weights of the arcs leaving \p v, parallel to `neighbors(v)`.
     * \throws std::out_of_range if \p v is not a vertex.
     */
    [[nodiscard]] constexpr std::span<const std::int64_t> arc_weights(std::uint32_t v) const
    {
      check_vertex(v);
      return {weights_.data() + offsets_[v], weights_.data() + offsets_[v + 1]};
    }

    /*!
     * \brief The indices of the edges the arcs leaving \p v come from, parallel to `neighbors(v)`.
     * \throws std::out_of_range if \p v is not a vertex.
     */
    [[nodiscard]] constexpr std::span<const std::uint32_t> arc_edges(std::uint32_t v) const
    {
      check_vertex(v);
      return {arc_edges_.data() + offsets_[v], arc_edges_.data() + offsets_[v + 1]};
    }

    /*!
     * \brief The number of arcs leaving \p v: the out-degree if directed, the degree otherwise (a self-loop counts
     *        twice).
     * \throws std::out_of_range if \p v is not a vertex.
     */
    [[nodiscard]] constexpr std::size_t degree(std::uint32_t v) const
    {
      check_vertex(v);
      return offsets_[v + 1] - offsets_[v];
    }

    /*!
     * \brief Throws unless \p v is a vertex.
     * \throws std::out_of_range if \p v is not below `vertex_count()`.
     */
    constexpr void check_vertex(std::uint32_t v) const
    {
      if (v >= vertex_count()) {
        throw index_error("logical::graph: not a vertex of the graph");
      }
    }

  private:

    constexpr void place(std::size_t   arc,
                         std::uint32_t target,
                         std::int64_t  weight,
                         std::size_t   edge_index) noexcept
    {
      targets_[arc]   = target;
      weights_[arc]   = weight;
      arc_edges_[arc] = detail::index(edge_index);
    }

    std::vector<edge>          edges_;
    std::vector<std::size_t>   offsets_;
    std::vector<std::uint32_t> targets_;
    std::vector<std::int64_t>  weights_;
    std::vector<std::uint32_t> arc_edges_;
  };

  //! \brief A directed graph: edge `u → v` is one arc.
  using digraph = basic_graph<true>;

  //! \brief An undirected graph: edge `{u, v}` is two arcs.
  using graph = basic_graph<false>;

  /*!
   * \brief The digraph with every edge reversed, edge `i` keeping index `i` and its weight.
   * \param g The digraph.
   * \return `g` with `u → v` turned into `v → u`.
   */
  [[nodiscard]] constexpr digraph transpose(const digraph& g)
  {
    std::vector<edge> reversed;
    reversed.reserve(g.edge_count());
    for (const edge& e : g.edges()) {
      reversed.emplace_back(e.target, e.source, e.weight);
    }
    return {g.vertex_count(), std::move(reversed)};
  }

  /*!
   * \brief The undirected graph underlying \p g: the same vertices and edges, each edge read both ways.
   * \param g The digraph.
   * \return The undirected graph with `g`'s edge list.
   */
  [[nodiscard]] constexpr graph underlying(const digraph& g)
  {
    return {g.vertex_count(), g.edges()};
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_BASIC_GRAPH_HPP

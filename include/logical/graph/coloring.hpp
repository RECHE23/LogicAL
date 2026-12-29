/*!
 * \file coloring.hpp
 * \brief Vertex colourings of an undirected graph: greedy in a given order, and DSATUR (the vertex seeing the most
 *        distinct colours first); and the check that a colouring is proper.
 *
 *        Its one key idea: both heuristics give each vertex the smallest colour none of its coloured neighbours has,
 *        so the number of colours never exceeds the largest degree plus one. DSATUR orders the vertices through a
 *        heap with stale entries skipped, and keeps each vertex's neighbour colours in an open-addressing table of
 *        twice its degree or more (colours below the table's size never collide, the table is at most half full), so
 *        the whole runs in `O((V + E) log V)` on top of the probes past those, `O(1)` each on average.
 */
#ifndef LOGICAL_GRAPH_COLORING_HPP
#define LOGICAL_GRAPH_COLORING_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "../core/error.hpp"
#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A colouring of the vertices with the colours `0, …, color_count - 1`.
  struct coloring
  {
    std::size_t                color_count {0}; //!< The number of colours used.
    std::vector<std::uint32_t> color;           //!< Per vertex, its colour.
  };

  /*!
   * \brief Whether \p color gives every vertex a colour (not `no_vertex`) and the two ends of every edge different
   *        colours; a graph with a self-loop has no proper colouring.
   * \param g     The graph.
   * \param color Per vertex, its colour.
   * \return Whether the colouring is proper.
   * \throws std::invalid_argument if `color.size()` is not the number of vertices.
   */
  [[nodiscard]] constexpr bool is_proper_coloring(const graph&                      g,
                                                  const std::vector<std::uint32_t>& color)
  {
    if (color.size() != g.vertex_count()) {
      throw argument_error("logical::graph::is_proper_coloring: one colour per vertex is needed");
    }
    if (std::ranges::find(color, no_vertex) != color.end()) {
      return false;
    }
    return std::ranges::none_of(g.edges(),
                                [&color](const edge& e) { return color[e.source] == color[e.target]; });
  }

  namespace detail {

    //! \brief Throws if \p g has a self-loop, which no colouring can make proper.
    constexpr void check_loopless(const graph& g,
                                  const char * what)
    {
      for (const edge& e : g.edges()) {
        if (e.source == e.target) {
          throw argument_error(what);
        }
      }
    }
  } // namespace detail

  /*!
   * \brief The greedy colouring that takes the vertices in \p order, each receiving the smallest colour none of its
   *        already coloured neighbours has.
   * \param g     The graph, without self-loops.
   * \param order A permutation of the vertices.
   * \return A proper colouring with at most the largest degree plus one colours.
   * \throws std::invalid_argument if \p order is not a permutation of the vertices, or \p g has a self-loop.
   */
  [[nodiscard]] constexpr coloring greedy_coloring(const graph&                      g,
                                                   const std::vector<std::uint32_t>& order)
  {
    const std::size_t n {g.vertex_count()};
    detail::check_loopless(g, "logical::graph::greedy_coloring: a self-loop cannot be coloured");
    if (order.size() != n) {
      throw argument_error("logical::graph::greedy_coloring: the order is not a permutation of the vertices");
    }
    coloring result {.color_count = 0, .color = std::vector<std::uint32_t>(n, no_vertex)};
    for (const std::uint32_t v : order) {
      if (v >= n || result.color[v] != no_vertex) {
        throw argument_error("logical::graph::greedy_coloring: the order is not a permutation of the vertices");
      }
      result.color[v] = 0; // a placeholder: marks v as listed while its colour is found
      std::vector<bool> taken(g.degree(v) + 1, false);
      for (const std::uint32_t w : g.neighbors(v)) {
        if (result.color[w] != no_vertex && result.color[w] < taken.size()) {
          taken[result.color[w]] = true;
        }
      }
      const auto first_free {static_cast<std::size_t>(std::ranges::find(taken, false) - taken.begin())};
      result.color[v]    = detail::index(first_free);
      result.color_count = std::max(result.color_count, first_free + 1);
    }
    return result;
  }

  /*!
   * \brief The greedy colouring in the order `0, 1, …, n-1`.
   * \param g The graph, without self-loops.
   * \return A proper colouring.
   * \throws std::invalid_argument if \p g has a self-loop.
   */
  [[nodiscard]] constexpr coloring greedy_coloring(const graph& g)
  {
    std::vector<std::uint32_t> order(g.vertex_count(), 0);
    for (std::size_t v {0}; v < order.size(); ++v) {
      order[v] = detail::index(v);
    }
    return greedy_coloring(g, order);
  }

  /*!
   * \brief Brélaz's DSATUR colouring: repeatedly colour, with the smallest colour its neighbours lack, the uncoloured
   *        vertex whose neighbours have the most distinct colours; ties go to the larger degree, then to the smaller
   *        index.
   *
   *        It colours a bipartite graph with at most two colours.
   * \param g The graph, without self-loops.
   * \return A proper colouring.
   * \throws std::invalid_argument if \p g has a self-loop.
   */
  [[nodiscard]] constexpr coloring dsatur_coloring(const graph& g)
  {
    const std::size_t n {g.vertex_count()};
    detail::check_loopless(g, "logical::graph::dsatur_coloring: a self-loop cannot be coloured");
    coloring result     {.color_count = 0, .color = std::vector<std::uint32_t>(n, no_vertex)};
    // Per vertex, a table of the distinct colours among its neighbours: a power of two at least 2 (degree + 1) slots
    // from `first[v]`, `no_vertex` where empty, probed linearly from the colour times an odd constant (a bijection
    // on the slots, so colours below the size land apart).
    std::vector<std::size_t> first(n + 1, 0);
    for (std::size_t v {0}; v < n; ++v) {
      first[v + 1] = first[v] + std::bit_ceil(2 * (g.degree(detail::index(v)) + 1));
    }
    std::vector<std::uint32_t> table(first[n], no_vertex);
    // The slot of colour `c` in `v`'s table: where it is, or the empty slot where it would go.
    const auto slot = [&](std::uint32_t v, std::uint32_t c) {
                        const std::size_t mask {first[v + 1] - first[v] - 1};
                        std::size_t       k    {(std::size_t {c} *0x9E3779B1U) & mask};
                        while (table[first[v] + k] != no_vertex && table[first[v] + k] != c) {
                          k = (k + 1) & mask;
                        }
                        return first[v] + k;
                      };
    std::vector<std::uint32_t> saturation(n, 0);
    using entry = std::tuple<std::uint32_t, std::size_t, std::uint32_t>; // saturation, degree, no_vertex - index
    std::vector<entry> heap;
    heap.reserve(n);
    for (std::size_t v {0}; v < n; ++v) {
      heap.emplace_back(0, g.degree(detail::index(v)), no_vertex - detail::index(v));
    }
    std::ranges::make_heap(heap);
    while (!heap.empty()) {
      std::ranges::pop_heap(heap);
      const std::uint32_t v {no_vertex - std::get<2>(heap.back())};
      heap.pop_back();
      // A vertex's entries differ only in saturation, so its newest comes out first: any later one is stale.
      if (result.color[v] != no_vertex) {
        continue;
      }
      std::uint32_t c {0}; // at most the saturation, so at most the degree
      while (table[slot(v, c)] == c) {
        ++c;
      }
      result.color[v]    = c;
      result.color_count = std::max(result.color_count, std::size_t {c} + 1);
      for (const std::uint32_t w : g.neighbors(v)) {
        if (result.color[w] != no_vertex) {
          continue;
        }
        const std::size_t at {slot(w, c)};
        if (table[at] != c) {
          table[at] = c;
          ++saturation[w];
          heap.emplace_back(saturation[w], g.degree(w), no_vertex - w);
          std::ranges::push_heap(heap);
        }
      }
    }
    return result;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_COLORING_HPP

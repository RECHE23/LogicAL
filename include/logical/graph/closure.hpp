/*!
 * \file closure.hpp
 * \brief The transitive closure of a digraph — for each vertex, the set of vertices a non-empty path reaches — as one
 *        bitset per vertex.
 *
 *        Its one key idea: every vertex of a strongly connected component reaches the same set, so the closure is
 *        computed once per component, in the reverse topological order Tarjan's algorithm already yields, each
 *        component's set the union of its successors' sets, a word at a time.
 */
#ifndef LOGICAL_GRAPH_CLOSURE_HPP
#define LOGICAL_GRAPH_CLOSURE_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../core/bitset.hpp"
#include "basic_graph.hpp"
#include "traversal.hpp"

namespace logical::graph {

  /*!
   * \brief The transitive closure of a digraph: `reach[v]` holds `w` when some path of at least one arc leads from `v`
   *        to `w` (so `v` itself when `v` lies on a cycle or has a self-loop).
   * \param g The digraph.
   * \return Per vertex, the bitset of the vertices it reaches, each of size `n`.
   */
  [[nodiscard]] constexpr std::vector<dynamic_bitset> transitive_closure(const digraph& g)
  {
    const std::size_t                       n   {g.vertex_count()};
    const components                        scc {strongly_connected_components(g)};
    std::vector<dynamic_bitset>             of_component(scc.count, dynamic_bitset(n));
    std::vector<std::vector<std::uint32_t>> members(scc.count);
    for (std::size_t v {0}; v < n; ++v) {
      members[scc.label[v]].push_back(detail::index(v));
    }
    // Arcs between components go from a higher number to a lower one, so increasing numbers see successors done.
    for (std::size_t c {0}; c < scc.count; ++c) {
      dynamic_bitset& reach  {of_component[c]};
      bool            cyclic {members[c].size() > 1};
      for (const std::uint32_t v : members[c]) {
        for (const std::uint32_t w : g.neighbors(v)) {
          if (scc.label[w] == c) {
            cyclic = true;
          }
          else {
            reach.set(w);
            reach |= of_component[scc.label[w]];
          }
        }
      }
      if (cyclic) {
        for (const std::uint32_t v : members[c]) {
          reach.set(v);
        }
      }
    }
    std::vector<dynamic_bitset> reach(n);
    for (std::size_t v {0}; v < n; ++v) {
      reach[v] = of_component[scc.label[v]];
    }
    return reach;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_CLOSURE_HPP

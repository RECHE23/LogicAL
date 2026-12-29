/*!
 * \file matching.hpp
 * \brief Maximum-cardinality matchings: Hopcroft–Karp for a bipartite graph given as left-to-right adjacency lists
 *        (the shape a constraint solver's `all_different` builds from its variables and values), and Edmonds'
 *        blossom algorithm for any undirected graph.
 *
 *        Its one key idea: a matching is a mate per vertex (`no_vertex` for a free one), so the answer is two plain
 *        arrays that a caller can check, store, or turn into a residual graph without converting anything. Both
 *        searches keep their augmenting paths in vectors rather than on the call stack.
 */
#ifndef LOGICAL_GRAPH_MATCHING_HPP
#define LOGICAL_GRAPH_MATCHING_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "../core/error.hpp"
#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A matching between a left and a right vertex set.
  struct bipartite_matching
  {
    std::size_t                size {0};   //!< The number of matched pairs.
    std::vector<std::uint32_t> left_mate;  //!< Per left vertex, its right mate, or `no_vertex`.
    std::vector<std::uint32_t> right_mate; //!< Per right vertex, its left mate, or `no_vertex`.
  };

  /*!
   * \brief A maximum matching of a bipartite graph, by Hopcroft and Karp: `O(E √V)`.
   *
   *        Left vertex `u` may be matched to right vertex `v` when `v` appears in `adjacency[u]`; repetitions are
   *        allowed.
   *
   *        A warm start — typically the previous matching, after some pairs were forbidden — saves the search the
   *        work of finding its pairs again: each pair it holds that `adjacency` still allows, and whose right vertex
   *        no earlier left vertex of it took, starts matched; the others are dropped. The answer is maximum either way.
   * \param left_count  The number of left vertices.
   * \param right_count The number of right vertices.
   * \param adjacency   Per left vertex, the right vertices it may be matched to.
   * \param warm_start  Empty, or per left vertex a right mate to start from (or `no_vertex`).
   * \return The matching.
   * \throws std::length_error     if a side does not fit a `std::uint32_t` index.
   * \throws std::invalid_argument if `adjacency.size()` is not \p left_count, or \p warm_start is neither empty nor
   *                               of size \p left_count.
   * \throws std::out_of_range     if an entry of \p adjacency is not below \p right_count.
   */
  [[nodiscard]] constexpr bipartite_matching hopcroft_karp(std::size_t                                    left_count,
                                                           std::size_t                                    right_count,
                                                           const std::vector<std::vector<std::uint32_t>>& adjacency,
                                                           const std::vector<std::uint32_t>&              warm_start = {})
  {
    detail::check_count(left_count, "logical::graph::hopcroft_karp: too many left vertices");
    detail::check_count(right_count, "logical::graph::hopcroft_karp: too many right vertices");
    if (adjacency.size() != left_count) {
      throw argument_error("logical::graph::hopcroft_karp: one adjacency list per left vertex is needed");
    }
    if (!warm_start.empty() && warm_start.size() != left_count) {
      throw argument_error("logical::graph::hopcroft_karp: the warm start needs one mate per left vertex");
    }
    for (const auto& list : adjacency) {
      for (const std::uint32_t v : list) {
        if (v >= right_count) {
          throw index_error("logical::graph::hopcroft_karp: not a right vertex");
        }
      }
    }
    bipartite_matching m {.size       = 0,
                          .left_mate  = std::vector<std::uint32_t>(left_count, no_vertex),
                          .right_mate = std::vector<std::uint32_t>(right_count, no_vertex)};
    for (std::size_t u {0}; u < warm_start.size(); ++u) {
      const std::uint32_t v {warm_start[u]};
      if (v < right_count && m.right_mate[v] == no_vertex && std::ranges::find(adjacency[u], v) != adjacency[u].end()) {
        m.left_mate[u]  = v;
        m.right_mate[v] = detail::index(u);
        ++m.size;
      }
    }
    std::vector<std::uint32_t> layer(left_count, no_vertex);
    std::vector<std::uint32_t> queue;
    std::vector<std::size_t>   next(left_count, 0);
    std::vector<std::uint32_t> lefts;
    std::vector<std::uint32_t> rights;
    queue.reserve(left_count);
    while (true) {
      // Layers of alternating paths from every free left vertex; stop if none reaches a free right vertex.
      queue.clear();
      for (std::size_t u {0}; u < left_count; ++u) {
        layer[u] = m.left_mate[u] == no_vertex ? 0 : no_vertex;
        if (layer[u] == 0) {
          queue.push_back(detail::index(u));
        }
      }
      bool reachable {false};
      for (std::size_t front {0}; front < queue.size(); ++front) {
        const std::uint32_t u {queue[front]};
        for (const std::uint32_t v : adjacency[u]) {
          const std::uint32_t w {m.right_mate[v]};
          if (w == no_vertex) {
            reachable = true;
          }
          else if (layer[w] == no_vertex) {
            layer[w] = layer[u] + 1;
            queue.push_back(w);
          }
        }
      }
      if (!reachable) {
        return m;
      }
      // Vertex-disjoint augmenting paths along the layers, each search abandoning the vertices it exhausts.
      std::ranges::fill(next, 0);
      for (std::size_t root {0}; root < left_count; ++root) {
        if (m.left_mate[root] != no_vertex) {
          continue;
        }
        lefts.assign(1, detail::index(root));
        rights.clear();
        while (!lefts.empty()) {
          const std::uint32_t u {lefts.back()};
          if (next[u] == adjacency[u].size()) {
            layer[u] = no_vertex;
            lefts.pop_back();
            if (!rights.empty()) {
              rights.pop_back();
            }
            continue;
          }
          const std::uint32_t v {adjacency[u][next[u]++]};
          const std::uint32_t w {m.right_mate[v]};
          if (w == no_vertex) {
            rights.push_back(v);
            for (std::size_t k {0}; k < lefts.size(); ++k) {
              m.left_mate[lefts[k]]   = rights[k];
              m.right_mate[rights[k]] = lefts[k];
            }
            ++m.size;
            break;
          }
          if (layer[w] == layer[u] + 1) { // an exhausted or unlayered vertex holds no_vertex, never equal
            rights.push_back(v);
            lefts.push_back(w);
          }
        }
      }
    }
  }

  //! \brief A matching of an undirected graph.
  struct matching
  {
    std::size_t                size {0}; //!< The number of matched edges.
    std::vector<std::uint32_t> mate;     //!< Per vertex, its mate, or `no_vertex`.
  };

  /*!
   * \brief A maximum-cardinality matching of an undirected graph, by Edmonds' blossom algorithm.
   *
   *        Self-loops are ignored; weights are ignored.
   *
   *        The search grows one alternating tree per free vertex, in breadth-first order, and keeps the
   *        Gallai–Edmonds labels between the trees: the vertices of a tree that stopped growing without augmenting
   *        are never queued again, and only the tree that augmented is dissolved. Blossoms are contracted into a
   *        union-find whose classes carry their base vertex, so one tree costs `O(E · α(V))` rather than a
   *        relabelling of the whole graph per blossom.
   * \param g The graph.
   * \return The matching.
   */
  [[nodiscard]] constexpr matching maximum_matching(const graph& g)
  {
    // The Gallai–Edmonds label of a vertex: a free vertex whose tree was not grown yet, an even or odd vertex of the
    // live or of a dead tree, or a matched vertex outside every tree.
    enum class status : std::uint8_t { unmatched, even, odd, matched };

    const std::size_t n {g.vertex_count()};
    matching          m {.size = 0, .mate = std::vector<std::uint32_t>(n, no_vertex)};
    // A greedy matching first: most vertices are matched without a search.
    for (std::size_t v {0}; v < n; ++v) {
      if (m.mate[v] != no_vertex) {
        continue;
      }
      for (const std::uint32_t w : g.neighbors(detail::index(v))) {
        if (w != v && m.mate[w] == no_vertex) {
          m.mate[v] = w;
          m.mate[w] = detail::index(v);
          ++m.size;
          break;
        }
      }
    }
    // `link` holds the ears of the search: for an odd vertex the even vertex it was reached from, rewired along the
    // paths a contraction flips, so that from every even vertex the chain alternating `mate` and `link` reaches its
    // tree's root. It is read only for vertices of the live tree.
    std::vector<status>        state(n, status::matched);
    std::vector<std::uint32_t> link(n, no_vertex);
    // The blossom a vertex is contracted into: a union-find, each class carrying its base vertex in `base`.
    std::vector<std::uint32_t> uf(n, 0);
    std::vector<std::uint32_t> uf_size(n, 1);
    std::vector<std::uint32_t> base(n, 0);
    // `mark` stamps with the contraction's epoch the blossom bases on one path to the root, so the nearest common
    // base of the two ends of an odd cycle is found without clearing anything per contraction.
    std::vector<std::uint64_t> mark(n, 0);
    std::uint64_t              epoch {0};
    std::vector<std::uint32_t> queue;
    std::vector<std::uint32_t> touched;
    queue.reserve(n);
    touched.reserve(n);
    for (std::size_t v {0}; v < n; ++v) {
      uf[v]    = detail::index(v);
      base[v]  = detail::index(v);
      state[v] = m.mate[v] == no_vertex ? status::unmatched : status::matched;
    }
    const auto find = [&](std::uint32_t v) {
                        while (uf[v] != v) {
                          uf[v] = uf[uf[v]];
                          v     = uf[v];
                        }
                        return v;
                      };
    // Unites the classes of `a` and `b` under the larger one's root and pins `to` as the base of the united class.
    const auto unite = [&](std::uint32_t a, std::uint32_t b, std::uint32_t to) {
                         std::uint32_t ra {find(a)};
                         std::uint32_t rb {find(b)};
                         if (uf_size[ra] < uf_size[rb]) {
                           const std::uint32_t swap {ra};
                           ra = rb;
                           rb = swap;
                         }
                         uf[rb]       = ra;
                         uf_size[ra] += uf_size[rb];
                         base[ra]     = to;
                       };
    // Contracts `x`'s side of the blossom the edge {`x`, `y`} closes, up to the nearest common base `nca`: the ears
    // on the path to the base are flipped towards the cycle, and the odd vertices the path meets turn even and join
    // the queue.
    const auto side = [&](std::uint32_t x, std::uint32_t y, std::uint32_t nca) {
                        std::uint32_t node {x};
                        std::uint32_t down {y};
                        std::uint32_t b    {base[find(node)]};
                        while (b != nca) {
                          link[node] = down;
                          std::uint32_t z {node};
                          while (z != b) {
                            z                      = m.mate[z];
                            const std::uint32_t up {link[z]};
                            link[up]               = z;
                            z                      = up;
                          }
                          const std::uint32_t o {m.mate[b]};
                          unite(o, b, b);
                          state[o] = status::even;
                          queue.push_back(o);
                          touched.push_back(o);
                          down = o;
                          node = link[o];
                          b    = base[find(node)];
                          unite(o, b, b);
                        }
                        base[find(nca)] = nca;
                      };
    for (std::size_t r {0}; r < n; ++r) {
      if (state[r] != status::unmatched) {
        continue;
      }
      const std::uint32_t root {detail::index(r)};
      state[root] = status::even;
      queue.assign(1, root);
      touched.assign(1, root);
      bool augmented {false};
      for (std::size_t front {0}; front < queue.size() && !augmented; ++front) {
        const std::uint32_t u {queue[front]};
        for (const std::uint32_t w : g.neighbors(u)) {
          if (state[w] == status::even) {
            if (find(u) != find(w)) {
              // An odd cycle: contract it on the nearest common base of its two paths to the root.
              ++epoch;
              std::uint32_t a {base[find(u)]};
              while (true) {
                mark[a] = epoch;
                if (m.mate[a] == no_vertex) {
                  break;
                }
                a = base[find(link[m.mate[a]])];
              }
              std::uint32_t nca {base[find(w)]};
              while (mark[nca] != epoch) {
                nca = base[find(link[m.mate[nca]])];
              }
              side(u, w, nca);
              side(w, u, nca);
            }
          }
          else if (state[w] == status::matched) {
            // Extend the tree over the edge and the matched edge behind it.
            link[w]  = u;
            state[w] = status::odd;
            const std::uint32_t x {m.mate[w]};
            state[x] = status::even;
            queue.push_back(x);
            touched.push_back(w);
            touched.push_back(x);
          }
          else if (state[w] == status::unmatched) {
            // Augment along the path, then dissolve the tree: every vertex of it is matched now.
            state[w]  = status::matched;
            m.mate[w] = u;
            std::uint32_t o {m.mate[u]};
            m.mate[u] = w;
            while (o != no_vertex) {
              const std::uint32_t p     {link[o]};
              const std::uint32_t after {m.mate[p]};
              m.mate[o] = p;
              m.mate[p] = o;
              o         = after;
            }
            ++m.size;
            for (const std::uint32_t t : touched) {
              state[t]   = status::matched;
              uf[t]      = t;
              uf_size[t] = 1;
              base[t]    = t;
            }
            augmented = true;
            break;
          }
          // An edge to an odd vertex is ignored.
        }
      }
    }
    return m;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_MATCHING_HPP

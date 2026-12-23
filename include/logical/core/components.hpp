/*!
 * \file components.hpp
 * \brief The strongly connected components of a digraph given by its successors, by Tarjan's algorithm with an explicit
 *        stack: the one walk of the graph layer, of the SAT solver's binary implications and of Datalog's strata.
 */
#ifndef LOGICAL_CORE_COMPONENTS_HPP
#define LOGICAL_CORE_COMPONENTS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace logical {

  namespace detail {

    /*!
     * \brief Hands `close` each strongly connected component of a digraph, in reverse topological order: every arc between
     *        two components goes to one handed earlier.
     * \param n          The vertices, numbered from 0 (fewer than 2^32 - 1).
     * \param successors `successors(v)`: the vertices `v` has arcs to, a sized random-access range that lives through the
     *                   walk.
     * \param close      Called with a span of the component's vertices, the first reached first.
     */
    template <typename Successors, typename Close>
    constexpr void strong_components(std::size_t n,
                                     Successors  successors,
                                     Close       close)
    {
      constexpr std::uint32_t                            unseen {~std::uint32_t {0}};
      std::vector<std::uint32_t>                         index(n, unseen);
      std::vector<std::uint32_t>                         low(n, 0);
      std::vector<std::uint8_t>                          open(n, 0);
      std::vector<std::uint32_t>                         stack;
      std::vector<std::pair<std::uint32_t, std::size_t>> frames;
      std::uint32_t                                      counter {0};
      const auto                                         enter = [&](std::uint32_t v) {
                                                                   index[v] = counter;
                                                                   low[v]   = counter;
                                                                   ++counter;
                                                                   open[v] = 1;
                                                                   stack.push_back(v);
                                                                   frames.emplace_back(v, 0);
                                                                 };
      for (std::size_t root {0}; root < n; ++root) {
        if (index[root] != unseen) {
          continue;
        }
        enter(static_cast<std::uint32_t>(root));
        while (!frames.empty()) {
          const std::uint32_t v        {frames.back().first};
          const auto&         next     {successors(v)};
          const std::size_t   position {frames.back().second};
          if (position < next.size()) {
            ++frames.back().second;
            const std::uint32_t w {next[position]};
            if (index[w] == unseen) {
              enter(w);
            }
            else if (open[w] != 0) {
              low[v] = std::min(low[v], index[w]);
            }
            continue;
          }
          frames.pop_back();
          if (!frames.empty()) {
            const std::uint32_t parent {frames.back().first};
            low[parent] = std::min(low[parent], low[v]);
          }
          if (low[v] == index[v]) { // the component is the stack down to v, which opened it
            std::size_t from {stack.size() - 1};
            while (stack[from] != v) {
              --from;
            }
            const std::span<const std::uint32_t> members {std::span<const std::uint32_t> {stack}.subspan(from)};
            for (const std::uint32_t w : members) {
              open[w] = 0;
            }
            close(members);
            stack.resize(from);
          }
        }
      }
    }
  } // namespace detail
} // namespace logical

#endif // LOGICAL_CORE_COMPONENTS_HPP

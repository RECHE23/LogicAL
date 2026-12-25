/*!
 * \file components.hpp
 * \brief The strongly connected components of a graph given as adjacency lists, for the layers that build such a
 *        graph internally (the SAT solver's binary implications, Datalog's dependencies) without the graph layer.
 *
 *        Its one key idea: Tarjan's algorithm with an explicit stack, so a deep graph cannot overflow the call stack and
 *        the routine runs in constant evaluation.
 */
#ifndef LOGICAL_CORE_COMPONENTS_HPP
#define LOGICAL_CORE_COMPONENTS_HPP

#include <algorithm>
#include <cstdint>
#include <vector>

namespace logical::detail {

  //! \brief The component of each vertex of `graph`, numbered in the order Tarjan's algorithm closes them: a
  //!        component's successors come before it (reverse topological order).
  [[nodiscard]] constexpr std::vector<std::uint32_t>
  strongly_connected_components(const std::vector<std::vector<std::uint32_t>>& graph)
  {
    constexpr std::uint32_t unvisited {~std::uint32_t {0}};
    struct frame
    {
      std::uint32_t vertex {0};
      std::uint32_t edge   {0};
    };
    const auto                 n {static_cast<std::uint32_t>(graph.size())};
    std::vector<std::uint32_t> index(n, unvisited);
    std::vector<std::uint32_t> low(n, 0);
    std::vector<std::uint32_t> component(n, unvisited);
    std::vector<std::uint32_t> stack;
    std::vector<std::uint8_t>  on_stack(n, 0);
    std::vector<frame>         dfs;
    std::uint32_t              next_index     {0};
    std::uint32_t              next_component {0};
    stack.reserve(n);
    dfs.reserve(n);
    for (std::uint32_t root {0}; root < n; ++root) {
      if (index[root] != unvisited) {
        continue;
      }
      index[root]    = next_index;
      low[root]      = next_index;
      ++next_index;
      stack.push_back(root);
      on_stack[root]               = 1;
      dfs.push_back(frame {.vertex = root});
      while (!dfs.empty()) {
        frame&        current  {dfs.back()};
        const auto    vertex   {current.vertex};
        const auto&   edges    {graph[vertex]};
        if (current.edge < edges.size()) {
          const std::uint32_t next {edges[current.edge++]};
          if (index[next] == unvisited) {
            index[next]    = next_index;
            low[next]      = next_index;
            ++next_index;
            stack.push_back(next);
            on_stack[next]               = 1;
            dfs.push_back(frame {.vertex = next});
          }
          else if (on_stack[next] != 0) {
            low[vertex] = std::min(low[vertex], index[next]);
          }
          continue;
        }
        dfs.pop_back();
        if (low[vertex] == index[vertex]) {
          std::uint32_t member {stack.back()};
          while (member != vertex) {
            member            = stack.back();
            stack.pop_back();
            on_stack[member]  = 0;
            component[member] = next_component;
            member            = stack.back();
          }
          member = stack.back();
          stack.pop_back();
          on_stack[member]  = 0;
          component[member] = next_component;
          ++next_component;
        }
        if (!dfs.empty() && on_stack[vertex] != 0) {
          const std::uint32_t parent {dfs.back().vertex};
          low[parent] = std::min(low[parent], low[vertex]);
        }
      }
    }
    return component;
  }
} // namespace logical::detail

#endif // LOGICAL_CORE_COMPONENTS_HPP

/*!
 * \file flow.hpp
 * \brief Maximum flow and minimum cut between two vertices, by FIFO push-relabel with gap relabeling, work-driven
 *        global relabeling, and iterative DFS flow decomposition (stage two).
 *
 *        Its key ideas:
 *        - Forward arcs are read directly from `basic_graph`'s compressed sparse rows without copying; digraphs build
 *          only a compact incoming-arc CSR (`{from, edge}`), and undirected graphs build no extra adjacency at all.
 *          Edge flows live straight in `result.flow`.
 *        - Residual capacities on undirected edges are computed modulo `2^64` in `std::uint64_t`
 *          (`2 * INT64_MAX < UINT64_MAX`), so an undirected edge of capacity `INT64_MAX` carrying `-INT64_MAX` needs
 *          no capping or special case.
 *        - Vertex excesses store 64 low bits and lazily allocate the high 64 bits only on carry (total capacity in a
 *          valid graph is below `2^94`), so parallel `INT64_MAX` edges leaving the source never overflow an
 *          intermediate vertex's excess when the true maximum flow still fits `std::int64_t`.
 *        - Phase 1 discharges active vertices in FIFO order with current-arc pointers, O(1)-amortised gap relabeling
 *          (compact queue scans switching to per-height doubly-linked lists after repeated mid-height gaps), and
 *          work-amortised global relabeling by reverse BFS from the sink. Untouched vertices skip flow-array reads in
 *          both global relabeling and minimum-cut extraction.
 *        - Phase 2 turns the maximum preflow into a valid flow without push-relabel thrashing: an iterative 3-colour
 *          DFS over positive-flow return arcs cancels any flow cycles and produces a topological order along which all
 *          remaining excess drains back to the source in one linear pass.
 *        - A single forward BFS from the source in the final residual graph collects both the unique inclusion-minimal
 *          `source_side` and all candidate cut edges in one pass.
 */
#ifndef LOGICAL_GRAPH_FLOW_HPP
#define LOGICAL_GRAPH_FLOW_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../core/error.hpp"
#include "basic_graph.hpp"

namespace logical::graph {

  //! \brief A maximum flow and a minimum cut that proves it.
  struct flow_result
  {
    std::int64_t               value {0};   //!< The flow's value: what leaves the source, net.
    std::vector<std::int64_t>  flow;        //!< Per edge, the flow on it from `source` to `target` (negative on an
                                            //!< undirected edge that carries flow the other way).
    std::vector<std::uint32_t> source_side; //!< The vertices on the source side of a minimum cut, increasing.
    std::vector<std::uint32_t> cut;         //!< The indices of the edges that cross it from the source side, increasing;
                                            //!< their capacities sum to `value`.
  };

  namespace detail {

    //! \brief One incoming arc of a digraph, pointing back to its tail and original edge index.
    struct incoming_arc
    {
      std::uint32_t from {0};
      std::uint32_t edge {0};
    };

    //! \brief One positive-flow return arc examined during phase 2.
    struct return_arc
    {
      std::uint32_t to   {0};
      std::uint32_t edge {0};
      std::uint64_t cap  {0};
    };

    //! \brief Direction-independent push-relabel state and helpers (shared across directed and undirected graphs).
    struct preflow_state
    {
      std::uint32_t              n      {0};
      std::uint32_t              source {0};
      std::uint32_t              sink   {0};
      std::vector<std::int64_t>  flow;
      std::vector<std::uint32_t> height;
      std::vector<std::uint64_t> excess_lo;
      std::vector<std::uint64_t> excess_hi; //!< Allocated lazily only when an excess reaches `2^64`.
      std::vector<std::uint32_t> current;
      std::vector<std::uint32_t> gap_count;
      std::vector<std::uint8_t>  touched;
      std::vector<std::uint32_t> queue;
      std::vector<std::uint32_t> fifo;
      std::size_t                fifo_head {0};
      std::vector<std::uint32_t> ever_active;
      std::vector<std::uint32_t> gap_head;
      std::vector<std::uint32_t> gap_prev;
      std::vector<std::uint32_t> gap_next;
      bool                       use_gap_lists  {false};
      std::uint32_t              mid_gap_scans  {0};
      std::uint32_t              max_h          {0};
      std::uint64_t              work           {0};
      std::uint64_t              work_threshold {0};

      constexpr preflow_state(std::size_t   vertex_count,
                              std::size_t   edge_count,
                              std::uint32_t s,
                              std::uint32_t t)
        : n {index(vertex_count)}, source {s}, sink {t}, flow(edge_count, 0), height(vertex_count, n),
          excess_lo(vertex_count, 0), current(vertex_count, 0), gap_count(vertex_count, 0), touched(vertex_count, 0)
      {
        queue.reserve(vertex_count);
      }

      [[nodiscard]] constexpr bool excess_is_zero(std::uint32_t v) const noexcept
      {
        return excess_lo[v] == 0 && (excess_hi.empty() || excess_hi[v] == 0);
      }

      constexpr void excess_add(std::uint32_t v,
                                std::uint64_t delta)
      {
        excess_lo[v] += delta;
        if (excess_lo[v] < delta) {
          if (excess_hi.empty()) {
            excess_hi.assign(n, 0);
          }
          ++excess_hi[v];
        }
      }

      constexpr void excess_sub(std::uint32_t v,
                                std::uint64_t delta) noexcept
      {
        if (excess_lo[v] < delta) {
          --excess_hi[v];
        }
        excess_lo[v] -= delta;
      }

      [[nodiscard]] constexpr std::uint64_t excess_min(std::uint32_t v,
                                                       std::uint64_t cap) const noexcept
      {
        const bool high {!excess_hi.empty() && excess_hi[v] != 0};
        return high || excess_lo[v] > cap ? cap : excess_lo[v];
      }

      [[nodiscard]] constexpr std::int64_t check_sink_value() const
      {
        const char* const msg {"logical::graph::max_flow: the flow's value exceeds std::int64_t"};
        if (!excess_hi.empty() && excess_hi[sink] != 0) {
          throw index_error(msg);
        }
        const std::uint64_t third {excess_lo[sink] / std::uint64_t {3}};
        const auto          part  {static_cast<std::int64_t>(third)};
        const auto          rem   {static_cast<std::int64_t>(excess_lo[sink] - (std::uint64_t {2} *third))};
        return checked_add(part, checked_add(part, rem, msg), msg);
      }

      constexpr void enqueue_active(std::uint32_t w)
      {
        fifo.push_back(w);
        if (touched[w] == 0) {
          touched[w] = 1;
          ever_active.push_back(w);
        }
      }

      [[nodiscard]] constexpr std::uint32_t pop_fifo()
      {
        const std::uint32_t u {fifo[fifo_head++]};
        if (fifo_head == fifo.size()) {
          fifo.clear();
          fifo_head = 0;
        }
        else if (fifo_head >= n) {
          fifo.erase(fifo.begin(), fifo.begin() + static_cast<std::ptrdiff_t>(fifo_head));
          fifo_head = 0;
        }
        return u;
      }

      constexpr void transfer_to(std::uint32_t u,
                                 std::uint32_t w,
                                 std::uint64_t delta)
      {
        excess_sub(u, delta);
        const bool was_zero {excess_is_zero(w)};
        excess_add(w, delta);
        if (was_zero && w != sink) {
          enqueue_active(w);
        }
      }

      constexpr void transfer_back(std::uint32_t u,
                                   std::uint32_t w,
                                   std::uint64_t delta)
      {
        excess_sub(u, delta);
        const bool was_zero {excess_is_zero(w)};
        excess_add(w, delta);
        if (was_zero) {
          enqueue_active(w);
        }
      }

      constexpr void gap_insert(std::uint32_t v,
                                std::uint32_t h) noexcept
      {
        const std::uint32_t head {gap_head[h]};
        gap_prev[v] = no_vertex;
        gap_next[v] = head;
        if (head != no_vertex) {
          gap_prev[head] = v;
        }
        gap_head[h] = v;
      }

      constexpr void gap_remove(std::uint32_t v,
                                std::uint32_t h) noexcept
      {
        const std::uint32_t prev {gap_prev[v]};
        const std::uint32_t next {gap_next[v]};
        if (prev != no_vertex) {
          gap_next[prev] = next;
        }
        else {
          gap_head[h] = next;
        }
        if (next != no_vertex) {
          gap_prev[next] = prev;
        }
      }

      constexpr void reset_for_global_relabel() noexcept
      {
        for (const std::uint32_t v : queue) {
          height[v] = n;
        }
        const std::ptrdiff_t clear_end {static_cast<std::ptrdiff_t>(max_h) + 1};
        std::fill(gap_count.begin() + 1, gap_count.begin() + clear_end, std::uint32_t {0});
        if (use_gap_lists) {
          std::fill(gap_head.begin() + 1, gap_head.begin() + clear_end, no_vertex);
        }
        fifo.clear();
        fifo_head     = 0;
        use_gap_lists = false;
        mid_gap_scans = 0;
      }

      constexpr void visit_init(std::uint32_t u,
                                std::uint32_t next_h)
      {
        height[u] = next_h;
        ++gap_count[next_h];
        max_h = std::max(max_h, next_h);
        queue.push_back(u);
      }

      constexpr void visit_relabel(std::uint32_t u,
                                   std::uint32_t next_h)
      {
        visit_init(u, next_h);
        current[u] = 0;
        if (!excess_is_zero(u)) {
          fifo.push_back(u);
        }
      }

      constexpr void update_work_threshold(std::uint64_t scanned) noexcept
      {
        work = 0;
        const std::uint64_t base {(std::uint64_t {6} *static_cast<std::uint64_t>(queue.size())) + scanned};
        work_threshold = std::max(std::uint64_t {64}, base / std::uint64_t {4});
      }

      //! \brief Removes \p u from height \p hu and, if a gap opens, kills vertices above \p hu and returns `true`.
      constexpr bool consume_gap(std::uint32_t u,
                                 std::uint32_t hu)
      {
        --gap_count[hu];
        if (use_gap_lists) {
          gap_remove(u, hu);
        }
        if (gap_count[hu] != 0) {
          return false;
        }
        height[u] = n;
        if (hu < max_h) {
          if (use_gap_lists) {
            for (std::uint32_t h {hu + 1}; h <= max_h; ++h) {
              for (std::uint32_t w {gap_head[h]}; w != no_vertex; w = gap_next[w]) {
                height[w] = n;
              }
              gap_head[h]  = no_vertex;
              gap_count[h] = 0;
            }
          }
          else {
            ++mid_gap_scans;
            const bool build_lists {mid_gap_scans >= std::uint32_t {8}};
            if (build_lists) {
              gap_head.resize(n, no_vertex);
              gap_prev.resize(n, no_vertex);
              gap_next.resize(n, no_vertex);
              use_gap_lists = true;
            }
            std::size_t write {0};
            for (const std::uint32_t w : queue) {
              const std::uint32_t hw {height[w]};
              if (hw > hu && hw < n) {
                height[w] = n;
              }
              else if (hw < hu) {
                queue[write++] = w;
                if (build_lists && w != sink) {
                  gap_insert(w, hw);
                }
              }
            }
            queue.resize(write);
            std::fill(gap_count.begin() + static_cast<std::ptrdiff_t>(hu) + 1,
                      gap_count.begin() + static_cast<std::ptrdiff_t>(max_h) + 1, std::uint32_t {0});
          }
        }
        max_h = hu - 1;
        return true;
      }

      //! \brief Finishes relabeling \p u to `min_h + 1`; returns `true` when global relabeling should run now.
      constexpr bool finish_relabel(std::uint32_t u,
                                    std::uint32_t min_h,
                                    std::uint32_t best_cur,
                                    std::uint64_t degree)
      {
        work += std::uint64_t {12} + degree;
        const std::uint32_t new_h {min_h + 1};
        if (new_h >= n) {
          height[u] = n;
          return false;
        }
        height[u] = new_h;
        ++gap_count[new_h];
        if (use_gap_lists) {
          gap_insert(u, new_h);
        }
        current[u] = best_cur;
        max_h      = std::max(max_h, new_h);
        if (work >= work_threshold) {
          return true;
        }
        fifo.push_back(u);
        return false;
      }
    };

    //! \brief Directed/undirected specialisation wrapping `preflow_state` over `basic_graph<Directed>`.
    template <bool Directed>
    struct preflow_solver : preflow_state
    {
      const basic_graph<Directed>& g;
      std::vector<std::uint32_t>   in_off;
      std::vector<incoming_arc>    in_arcs;

      constexpr preflow_solver(const basic_graph<Directed>& graph,
                               std::uint32_t                s,
                               std::uint32_t                t)
        : preflow_state(graph.vertex_count(), graph.edge_count(), s, t), g {graph}
      {}

      //! \brief Residual capacity of undirected edge \p eid traversed from \p u.
      [[nodiscard]] constexpr std::uint64_t undir_cap(std::uint32_t eid,
                                                      std::uint32_t u,
                                                      std::int64_t  weight) const noexcept
      {
        const std::uint64_t uw {static_cast<std::uint64_t>(weight)};
        const std::uint64_t uf {static_cast<std::uint64_t>(flow[eid])};
        return g.edges()[eid].source == u ? uw - uf : uw + uf;
      }

      //! \brief Pushes \p delta from \p u across undirected edge \p eid.
      constexpr void undir_push(std::uint32_t eid,
                                std::uint32_t u,
                                std::uint64_t delta) noexcept
      {
        const std::uint64_t uf   {static_cast<std::uint64_t>(flow[eid])};
        const std::uint64_t next {g.edges()[eid].source == u ? uf + delta : uf - delta};
        flow[eid] = static_cast<std::int64_t>(next);
      }

      //! \brief Residual capacity of outgoing CSR arc `(u, eid, weight)` in `g`.
      [[nodiscard]] constexpr std::uint64_t forward_cap(std::uint32_t eid,
                                                        std::uint32_t u,
                                                        std::int64_t  weight) const noexcept
      {
        if constexpr (Directed) {
          return static_cast<std::uint64_t>(weight - flow[eid]);
        }
        else {
          return undir_cap(eid, u, weight);
        }
      }

      //! \brief Positive flow entering \p u along edge \p eid (available to return in phase 2).
      [[nodiscard]] constexpr std::uint64_t return_cap_of(std::uint32_t eid,
                                                          std::uint32_t u) const noexcept
      {
        const std::int64_t f {flow[eid]};
        if constexpr (Directed) {
          return static_cast<std::uint64_t>(f);
        }
        else {
          if (g.edges()[eid].source == u) {
            return f < 0 ? static_cast<std::uint64_t>(-f) : std::uint64_t {0};
          }
          return f > 0 ? static_cast<std::uint64_t>(f) : std::uint64_t {0};
        }
      }

      //! \brief Cancels \p delta of flow entering \p u along edge \p eid.
      constexpr void cancel_return(std::uint32_t eid,
                                   std::uint32_t u,
                                   std::uint64_t delta) noexcept
      {
        const auto d {static_cast<std::int64_t>(delta)};
        if constexpr (Directed) {
          flow[eid] -= d;
        }
        else {
          if (g.edges()[eid].source == u) {
            flow[eid] += d;
          }
          else {
            flow[eid] -= d;
          }
        }
      }

      [[nodiscard]] constexpr std::uint32_t ret_begin(std::uint32_t u) const noexcept
      {
        if constexpr (Directed) {
          return in_off[u];
        }
        else {
          return 0;
        }
      }

      [[nodiscard]] constexpr std::uint32_t ret_end(std::uint32_t u) const noexcept
      {
        if constexpr (Directed) {
          return in_off[u + 1];
        }
        else {
          return index(g.neighbors(u).size());
        }
      }

      [[nodiscard]] constexpr return_arc ret_at(std::uint32_t u,
                                                std::uint32_t k) const noexcept
      {
        if constexpr (Directed) {
          const incoming_arc& ia {in_arcs[k]};
          return {.to = ia.from, .edge = ia.edge, .cap = static_cast<std::uint64_t>(flow[ia.edge])};
        }
        else {
          const std::uint32_t eid {g.arc_edges(u)[k]};
          return {.to = g.neighbors(u)[k], .edge = eid, .cap = return_cap_of(eid, u)};
        }
      }

      //! \brief Initial reverse BFS from `sink` on the zero-flow graph; returns whether `source` can reach `sink`.
      constexpr bool init_relabel()
      {
        max_h = 0;
        queue.clear();
        height[sink] = 0;
        queue.push_back(sink);
        bool          source_reached {false};
        std::uint64_t scanned        {0};
        for (std::size_t front {0}; front < queue.size(); ++front) {
          const std::uint32_t v      {queue[front]};
          const std::uint32_t next_h {height[v] + 1};
          if constexpr (Directed) {
            const std::uint32_t ib {in_off[v]};
            const std::uint32_t ie {in_off[v + 1]};
            scanned += static_cast<std::uint64_t>(ie - ib);
            for (std::uint32_t k {ib}; k < ie; ++k) {
              const std::uint32_t u {in_arcs[k].from};
              if (u == source) {
                source_reached = true;
              }
              else if (height[u] == n) {
                visit_init(u, next_h);
              }
            }
          }
          else {
            const auto nbrs {g.neighbors(v)};
            const auto wts  {g.arc_weights(v)};
            scanned += static_cast<std::uint64_t>(nbrs.size());
            for (std::size_t k {0}; k < nbrs.size(); ++k) {
              if (wts[k] == 0) {
                continue;
              }
              const std::uint32_t u {nbrs[k]};
              if (u == source) {
                source_reached = true;
              }
              else if (height[u] == n) {
                visit_init(u, next_h);
              }
            }
          }
        }
        update_work_threshold(scanned);
        return source_reached;
      }

      //! \brief Periodic global relabeling by reverse BFS from `sink` over the current residual graph.
      constexpr void global_relabel()
      {
        reset_for_global_relabel();
        max_h = 0;
        queue.clear();
        height[sink] = 0;
        queue.push_back(sink);
        std::uint64_t scanned {0};
        const auto&   edges   {g.edges()};
        for (std::size_t front {0}; front < queue.size(); ++front) {
          const std::uint32_t v      {queue[front]};
          const std::uint32_t next_h {height[v] + 1};
          if constexpr (Directed) {
            const std::uint32_t ib {in_off[v]};
            const std::uint32_t ie {in_off[v + 1]};
            scanned += static_cast<std::uint64_t>(ie - ib);
            if (v != sink && touched[v] == 0) {
              // Every positive arc from `source` to a sink-reachable vertex already touched its head at init.
              for (std::uint32_t k {ib}; k < ie; ++k) {
                const std::uint32_t u {in_arcs[k].from};
                if (height[u] == n) {
                  visit_relabel(u, next_h);
                }
              }
            }
            else {
              for (std::uint32_t k {ib}; k < ie; ++k) {
                const incoming_arc& ia {in_arcs[k]};
                if (ia.from != source && height[ia.from] == n && flow[ia.edge] < edges[ia.edge].weight) {
                  visit_relabel(ia.from, next_h);
                }
              }
            }
            if (touched[v] != 0) {
              const auto nbrs {g.neighbors(v)};
              const auto eids {g.arc_edges(v)};
              scanned += static_cast<std::uint64_t>(nbrs.size());
              for (std::size_t k {0}; k < nbrs.size(); ++k) {
                const std::uint32_t u {nbrs[k]};
                if (u != source && height[u] == n && flow[eids[k]] > 0) {
                  visit_relabel(u, next_h);
                }
              }
            }
          }
          else {
            const auto nbrs       {g.neighbors(v)};
            const auto wts        {g.arc_weights(v)};
            const auto eids       {g.arc_edges(v)};
            scanned += static_cast<std::uint64_t>(nbrs.size());
            const bool check_flow {v == sink || touched[v] != 0};
            for (std::size_t k {0}; k < nbrs.size(); ++k) {
              const std::uint32_t u {nbrs[k]};
              if (u == source || height[u] != n) {
                continue;
              }
              const bool open {check_flow ? undir_cap(eids[k], u, wts[k]) > 0 : wts[k] > 0};
              if (open) {
                visit_relabel(u, next_h);
              }
            }
          }
        }
        update_work_threshold(scanned);
      }

      //! \brief Runs phase 1 (FIFO push-relabel) after initial source saturation.
      constexpr void run_phase1()
      {
        while (fifo_head < fifo.size()) {
          const std::uint32_t u {pop_fifo()};
          if (height[u] >= n) {
            continue;
          }
          const std::uint32_t hu    {height[u]};
          const auto          nbrs  {g.neighbors(u)};
          const auto          wts   {g.arc_weights(u)};
          const auto          eids  {g.arc_edges(u)};
          const std::uint32_t out_n {index(nbrs.size())};
          const std::uint32_t cur   {current[u]};

          for (std::uint32_t k {cur}; k < out_n; ++k) {
            const std::uint32_t w {nbrs[k]};
            if (height[w] + 1 != hu) {
              continue;
            }
            const std::uint32_t eid {eids[k]};
            const std::uint64_t cap {forward_cap(eid, u, wts[k])};
            if (cap == 0) {
              continue;
            }
            const std::uint64_t delta {excess_min(u, cap)};
            if constexpr (Directed) {
              flow[eid] += static_cast<std::int64_t>(delta);
            }
            else {
              undir_push(eid, u, delta);
            }
            transfer_to(u, w, delta);
            if (excess_is_zero(u)) {
              current[u] = delta == cap ? k + 1 : k;
              break;
            }
          }
          if (excess_is_zero(u)) {
            continue;
          }

          std::uint32_t in_b   {0};
          std::uint32_t in_len {0};
          if constexpr (Directed) {
            in_b   = in_off[u];
            in_len = in_off[u + 1] - in_b;
            const std::uint32_t in_start {cur > out_n ? cur - out_n : std::uint32_t {0}};
            for (std::uint32_t k {in_start}; k < in_len; ++k) {
              const incoming_arc& ia {in_arcs[in_b + k]};
              if (height[ia.from] + 1 != hu) {
                continue;
              }
              const std::uint64_t cap {static_cast<std::uint64_t>(flow[ia.edge])};
              if (cap == 0) {
                continue;
              }
              const std::uint64_t delta {excess_min(u, cap)};
              flow[ia.edge] -= static_cast<std::int64_t>(delta);
              transfer_back(u, ia.from, delta);
              if (excess_is_zero(u)) {
                current[u] = out_n + (delta == cap ? k + 1 : k);
                break;
              }
            }
            if (excess_is_zero(u)) {
              continue;
            }
          }

          if (consume_gap(u, hu)) {
            continue;
          }

          std::uint32_t min_h    {n};
          std::uint32_t best_cur {out_n + in_len};
          for (std::uint32_t k {0}; k < out_n; ++k) {
            const std::uint32_t w {nbrs[k]};
            if (w != u && height[w] < min_h && forward_cap(eids[k], u, wts[k]) > 0) {
              min_h    = height[w];
              best_cur = k;
            }
          }
          if constexpr (Directed) {
            for (std::uint32_t k {0}; k < in_len; ++k) {
              const incoming_arc& ia {in_arcs[in_b + k]};
              if (height[ia.from] < min_h && flow[ia.edge] > 0) {
                min_h    = height[ia.from];
                best_cur = out_n + k;
              }
            }
          }
          if (finish_relabel(u, min_h, best_cur,
                             static_cast<std::uint64_t>(out_n) + static_cast<std::uint64_t>(in_len))) {
            global_relabel();
          }
        }
      }

      //! \brief Phase 2: cancels positive-flow cycles by iterative DFS, then drains all excess to `source` in one pass.
      constexpr void run_phase2()
      {
        // Reuse `height` as DFS state on `ever_active`: `no_vertex` = white, `< n` = gray stack index, `n` = black.
        for (const std::uint32_t v : ever_active) {
          height[v] = no_vertex;
        }
        height[source] = n;
        std::vector<std::uint32_t> stack_v;
        std::vector<std::uint32_t> stack_edge;
        std::vector<std::uint32_t> topo;
        for (const std::uint32_t start : ever_active) {
          if (excess_is_zero(start) || height[start] != no_vertex) {
            continue;
          }
          height[start]  = 0;
          current[start] = ret_begin(start);
          stack_v.clear();
          stack_edge.clear();
          stack_v.push_back(start);
          while (!stack_v.empty()) {
            const std::uint32_t u        {stack_v.back()};
            const std::uint32_t end      {ret_end(u)};
            std::uint32_t       k        {current[u]};
            bool                advanced {false};
            while (k < end) {
              const return_arc ra {ret_at(u, k)};
              if (ra.cap == 0 || height[ra.to] == n) {
                ++k;
                continue;
              }
              if (height[ra.to] != no_vertex) {
                const std::size_t cycle_start {height[ra.to]};
                std::uint64_t     bottleneck  {ra.cap};
                std::size_t       first_zero  {stack_v.size() - 1};
                for (std::size_t p {cycle_start}; p < stack_edge.size(); ++p) {
                  const std::uint64_t c {return_cap_of(stack_edge[p], stack_v[p])};
                  if (c < bottleneck) {
                    bottleneck = c;
                    first_zero = p;
                  }
                }
                for (std::size_t p {cycle_start}; p < stack_edge.size(); ++p) {
                  cancel_return(stack_edge[p], stack_v[p], bottleneck);
                }
                cancel_return(ra.edge, u, bottleneck);
                current[u] = k;
                while (stack_v.size() - 1 > first_zero) {
                  height[stack_v.back()] = no_vertex;
                  stack_v.pop_back();
                  stack_edge.pop_back();
                }
                ++current[stack_v.back()];
                advanced = true;
                break;
              }
              current[u]     = k;
              height[ra.to]  = index(stack_v.size());
              current[ra.to] = ret_begin(ra.to);
              stack_edge.push_back(ra.edge);
              stack_v.push_back(ra.to);
              advanced = true;
              break;
            }
            if (!advanced) {
              current[u] = end;
              height[u]  = n;
              topo.push_back(u);
              stack_v.pop_back();
              if (!stack_edge.empty()) {
                stack_edge.pop_back();
                ++current[stack_v.back()];
              }
            }
          }
        }
        // In an acyclic return graph every non-source vertex has total return capacity >= excess, so draining finishes.
        for (std::size_t idx {topo.size()}; idx > 0; --idx) {
          const std::uint32_t u {topo[idx - 1]};
          for (std::uint32_t k {ret_begin(u)}; !excess_is_zero(u); ++k) {
            const return_arc ra {ret_at(u, k)};
            if (ra.cap == 0) {
              continue;
            }
            const std::uint64_t delta {excess_min(u, ra.cap)};
            cancel_return(ra.edge, u, delta);
            excess_sub(u, delta);
            if (ra.to != source) {
              excess_add(ra.to, delta);
            }
          }
        }
      }
    };
  } // namespace detail

  /*!
   * \brief A maximum flow from \p source to \p sink and a minimum cut, by FIFO push-relabel.
   *
   *        A digraph's edge carries flow from its source to its target only; an undirected edge carries it either
   *        way, up to its capacity. Parallel edges add their capacities; self-loops carry nothing.
   * \param g      The graph; its weights are the capacities.
   * \param source The source.
   * \param sink   The sink.
   * \return The flow and the cut.
   * \throws std::out_of_range     if \p source or \p sink is not a vertex, or the maximum flow's value exceeds
   *                               `INT64_MAX`.
   * \throws std::invalid_argument if \p source equals \p sink, or a capacity is negative.
   * \throws std::length_error     if the graph has `2^31` edges or more (twice that many residual arcs).
   */
  template <bool Directed>
  [[nodiscard]] constexpr flow_result max_flow(const basic_graph<Directed>& g,
                                               std::uint32_t                source,
                                               std::uint32_t                sink)
  {
    g.check_vertex(source);
    g.check_vertex(sink);
    if (source == sink) {
      throw argument_error("logical::graph::max_flow: the source is the sink");
    }
    const std::vector<edge>& edges {g.edges()};
    const std::size_t        n_sz  {g.vertex_count()};
    const std::size_t        total {2 * edges.size()};
    detail::check_count(total, "logical::graph::max_flow: too many edges for their residual arcs");

    detail::preflow_solver<Directed> solver(g, source, sink);
    if constexpr (Directed) {
      solver.in_off.assign(n_sz + 1, 0);
    }
    for (const edge& e : edges) {
      if (e.weight < 0) {
        throw argument_error("logical::graph::max_flow: a capacity is negative");
      }
      if constexpr (Directed) {
        if (e.source != e.target && e.weight > 0) {
          ++solver.in_off[e.target + 1];
        }
      }
    }
    if constexpr (Directed) {
      for (std::size_t v {0}; v < n_sz; ++v) {
        solver.in_off[v + 1] += solver.in_off[v];
      }
      solver.in_arcs.resize(solver.in_off[n_sz]);
      std::vector<std::uint32_t> cursor(solver.in_off.begin(), solver.in_off.end() - 1);
      for (std::size_t i {0}; i < edges.size(); ++i) {
        const edge& e {edges[i]};
        if (e.source != e.target && e.weight > 0) {
          solver.in_arcs[cursor[e.target]++] = {.from = e.source, .edge = detail::index(i)};
        }
      }
    }

    std::int64_t flow_value {0};
    if (solver.init_relabel()) {
      // Saturate every outgoing arc of `source` that leads to a vertex able to reach `sink`.
      const auto nbrs {g.neighbors(source)};
      const auto wts  {g.arc_weights(source)};
      const auto eids {g.arc_edges(source)};
      for (std::size_t k {0}; k < nbrs.size(); ++k) {
        const std::uint32_t w  {nbrs[k]};
        const std::int64_t  wc {wts[k]};
        if (wc == 0 || solver.height[w] == solver.n) {
          continue;
        }
        const std::uint32_t eid {eids[k]};
        if constexpr (Directed) {
          solver.flow[eid] = wc;
        }
        else {
          solver.flow[eid] = edges[eid].source == source ? wc : -wc;
        }
        const bool was_zero {solver.excess_is_zero(w)};
        solver.excess_add(w, static_cast<std::uint64_t>(wc));
        if (was_zero && w != sink) {
          solver.enqueue_active(w);
        }
      }
      solver.run_phase1();
      flow_value = solver.check_sink_value();
      solver.run_phase2();
    }

    // Single forward BFS from `source` in the final residual graph finds `source_side` and candidate cut edges.
    std::vector<std::uint8_t>  reachable(n_sz, 0);
    std::vector<std::uint32_t> cut_candidates;
    solver.queue.clear();
    reachable[source] = 1;
    solver.queue.push_back(source);
    for (std::size_t front {0}; front < solver.queue.size(); ++front) {
      const std::uint32_t u    {solver.queue[front]};
      const auto          nbrs {g.neighbors(u)};
      const auto          wts  {g.arc_weights(u)};
      const auto          eids {g.arc_edges(u)};
      if (u == source || solver.touched[u] != 0) {
        for (std::size_t k {0}; k < nbrs.size(); ++k) {
          const std::uint32_t w {nbrs[k]};
          if (reachable[w] != 0) {
            continue;
          }
          const std::uint32_t eid {eids[k]};
          if (solver.forward_cap(eid, u, wts[k]) > 0) {
            reachable[w] = 1;
            solver.queue.push_back(w);
          }
          else {
            cut_candidates.push_back(eid);
          }
        }
        if constexpr (Directed) {
          if (solver.touched[u] != 0) {
            for (std::uint32_t k {solver.in_off[u]}; k < solver.in_off[u + 1]; ++k) {
              const detail::incoming_arc& ia {solver.in_arcs[k]};
              if (reachable[ia.from] == 0 && solver.flow[ia.edge] > 0) {
                reachable[ia.from] = 1;
                solver.queue.push_back(ia.from);
              }
            }
          }
        }
      }
      else {
        for (std::size_t k {0}; k < nbrs.size(); ++k) {
          const std::uint32_t w {nbrs[k]};
          if (reachable[w] != 0) {
            continue;
          }
          if (wts[k] > 0) {
            reachable[w] = 1;
            solver.queue.push_back(w);
          }
          else {
            cut_candidates.push_back(eids[k]);
          }
        }
      }
    }

    flow_result result;
    result.value = flow_value;
    result.flow  = std::move(solver.flow);
    result.source_side.reserve(solver.queue.size());
    for (std::uint32_t v {0}; v < solver.n; ++v) {
      if (reachable[v] != 0) {
        result.source_side.push_back(v);
      }
    }
    for (const std::uint32_t eid : cut_candidates) {
      bool crosses {false};
      if constexpr (Directed) {
        crosses = reachable[edges[eid].target] == 0;
      }
      else {
        crosses = reachable[edges[eid].source] != reachable[edges[eid].target];
      }
      if (crosses) {
        result.cut.push_back(eid);
      }
    }
    std::ranges::sort(result.cut);
    return result;
  }
} // namespace logical::graph

#endif // LOGICAL_GRAPH_FLOW_HPP

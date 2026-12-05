// Shared SNAP edge-list loader for the head-to-head graph runners. Vertex ids are sorted and remapped to 0..n-1,
// self-loops and parallel arcs are dropped, and edge weights and the hub source/sink are the deterministic values
// graph_runner, the Python competitors, and the Boost and LEMON runners all have to share.
#ifndef LOGICAL_BENCHMARKS_COMPETE_SNAP_LOAD_HPP
#define LOGICAL_BENCHMARKS_COMPETE_SNAP_LOAD_HPP

#include "common.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical::compete {

  struct snap_edge
  {
    std::uint32_t source {0};
    std::uint32_t target {0};
    std::int64_t  weight {1};
  };
  struct snap_graph
  {
    std::size_t              vertex_count   {0};
    std::vector<snap_edge>   edges;
    std::uint32_t            default_source {0};
    std::uint32_t            default_sink   {0};
  };

  //! \brief Deterministic positive edge weight/capacity in [1, 100], identical in every graph competitor.
  inline std::int64_t snap_edge_weight(std::uint32_t u,
                                       std::uint32_t v) noexcept
  {
    const std::uint64_t h {(static_cast<std::uint64_t>(u) * 31ULL) + (static_cast<std::uint64_t>(v) * 17ULL)};
    return static_cast<std::int64_t>((h % 100ULL) + 1ULL);
  }

  inline bool snap_undirected_algo(std::string_view algo) noexcept
  {
    return algo == "cc" || algo == "mst" || algo == "bridges" || algo == "matching";
  }

  namespace snap_detail {

    inline bool is_space(char c) noexcept
    {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    inline std::vector<std::pair<std::uint64_t, std::uint64_t>> parse_snap_edges(std::string_view text)
    {
      std::vector<std::pair<std::uint64_t, std::uint64_t>> raw;
      std::size_t                                          pos {0};
      while (pos < text.size()) {
        std::size_t end {text.find('\n', pos)};
        if (end == std::string_view::npos) {
          end = text.size();
        }
        const std::string_view line {text.substr(pos, end - pos)};
        pos = end + 1;

        std::size_t i {0};
        while (i < line.size() && is_space(line[i])) {
          ++i;
        }
        if (i == line.size() || line[i] == '#') {
          continue;
        }
        const std::size_t u_start {i};
        while (i < line.size() && !is_space(line[i])) {
          ++i;
        }
        const std::uint64_t u {parse_u64(line.substr(u_start, i - u_start))};
        while (i < line.size() && is_space(line[i])) {
          ++i;
        }
        if (i == line.size()) {
          throw std::invalid_argument("malformed edge line: missing target vertex");
        }
        const std::size_t v_start {i};
        while (i < line.size() && !is_space(line[i])) {
          ++i;
        }
        const std::uint64_t v {parse_u64(line.substr(v_start, i - v_start))};
        raw.emplace_back(u, v);
      }
      return raw;
    }

    //! \brief Remaps raw SNAP vertex ids densely to 0..n-1 and picks the canonical hub source and sink.
    inline snap_graph build_snap_graph(const std::vector<std::pair<std::uint64_t, std::uint64_t>>& raw,
                                       bool                                                        undirected)
    {
      std::vector<std::uint64_t> nodes;
      nodes.reserve(raw.size() * 2);
      for (const auto& [u, v] : raw) {
        nodes.push_back(u);
        nodes.push_back(v);
      }
      std::sort(nodes.begin(), nodes.end());
      nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());

      const std::size_t n {nodes.size()};
      if (n == 0) {
        throw std::invalid_argument("empty graph");
      }

      auto remap = [&](std::uint64_t id) -> std::uint32_t {
                     const auto it {std::lower_bound(nodes.begin(), nodes.end(), id)};
                     return static_cast<std::uint32_t>(it - nodes.begin());
                   };

      std::vector<std::pair<std::uint32_t, std::uint32_t>> dir_pairs;
      dir_pairs.reserve(raw.size());
      for (const auto& [ru, rv] : raw) {
        const std::uint32_t u {remap(ru)};
        const std::uint32_t v {remap(rv)};
        if (u != v) {
          dir_pairs.emplace_back(u, v);
        }
      }
      std::sort(dir_pairs.begin(), dir_pairs.end());
      dir_pairs.erase(std::unique(dir_pairs.begin(), dir_pairs.end()), dir_pairs.end());

      // Canonical hub selection uses directed degrees before any undirected collapse, so every algorithm on the same
      // SNAP file agrees on source and sink.
      std::vector<std::uint64_t> out_deg(n, 0);
      std::vector<std::uint64_t> in_deg(n, 0);
      for (const auto& [u, v] : dir_pairs) {
        ++out_deg[u];
        ++in_deg[v];
      }

      auto better_hub = [&](std::uint32_t a, std::uint32_t b) {
                          const std::uint64_t pa {out_deg[a] * in_deg[a]};
                          const std::uint64_t pb {out_deg[b] * in_deg[b]};
                          if (pa != pb) {
                            return pa > pb;
                          }
                          if (out_deg[a] != out_deg[b]) {
                            return out_deg[a] > out_deg[b];
                          }
                          return a < b;
                        };

      std::uint32_t best1 {0};
      for (std::uint32_t v {1}; v < static_cast<std::uint32_t>(n); ++v) {
        if (better_hub(v, best1)) {
          best1 = v;
        }
      }
      std::uint32_t best2 {best1 == 0 && n > 1 ? 1U : 0U};
      if (n > 1) {
        bool has_product {false};
        for (std::uint32_t v {0}; v < static_cast<std::uint32_t>(n); ++v) {
          if (v != best1 && out_deg[v] * in_deg[v] > 0) {
            has_product = true;
            break;
          }
        }
        for (std::uint32_t v {0}; v < static_cast<std::uint32_t>(n); ++v) {
          if (v == best1) {
            continue;
          }
          if (has_product) {
            if (better_hub(v, best2)) {
              best2 = v;
            }
          }
          else if (in_deg[v] > in_deg[best2] || (in_deg[v] == in_deg[best2] && v < best2)) {
            best2 = v;
          }
        }
      }

      snap_graph out;
      out.vertex_count   = n;
      out.default_source = best1;
      out.default_sink   = best2;

      if (undirected) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> undir;
        undir.reserve(dir_pairs.size());
        for (const auto& [u, v] : dir_pairs) {
          undir.emplace_back(std::min(u, v), std::max(u, v));
        }
        std::sort(undir.begin(), undir.end());
        undir.erase(std::unique(undir.begin(), undir.end()), undir.end());
        out.edges.reserve(undir.size());
        for (const auto& [u, v] : undir) {
          out.edges.push_back(snap_edge {u, v, snap_edge_weight(u, v)});
        }
      }
      else {
        out.edges.reserve(dir_pairs.size());
        for (const auto& [u, v] : dir_pairs) {
          out.edges.push_back(snap_edge {u, v, snap_edge_weight(u, v)});
        }
      }
      return out;
    }
  } // namespace snap_detail

  //! \brief Reads a SNAP edge list and returns the canonical graph the runners time their algorithms on.
  inline snap_graph load_snap_file(const std::string& path,
                                   bool               undirected)
  {
    const std::string text {read_file_text(path)};
    return snap_detail::build_snap_graph(snap_detail::parse_snap_edges(text), undirected);
  }
} // namespace logical::compete

#endif // LOGICAL_BENCHMARKS_COMPETE_SNAP_LOAD_HPP

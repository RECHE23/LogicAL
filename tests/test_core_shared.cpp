// What the layers share from the core: one parse_error whatever the reader, one budget meaning no limit, one Luby sequence, one
// table of ids, one walk of the strongly connected components.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <logical/logical.hpp>
#include <sciforge/test/framework.hpp>

namespace {

  using logical::parse_error;

  static_assert(std::is_same_v<logical::asp::parse_error, parse_error>);
  static_assert(std::is_same_v<logical::csp::parse_error, parse_error>);
  static_assert(std::is_same_v<logical::logic::parse_error, parse_error>);
  static_assert(logical::sat::unlimited == ~std::uint64_t {0} && logical::csp::unlimited == ~std::uint64_t {0});
  static_assert(logical::detail::luby(0) == 1 && logical::detail::luby(6) == 4 && logical::detail::luby(62) == 32);

  TEST(core_parse_error_holds_its_place)
  {
    const parse_error error {"expected a term", 12, 3};
    EXPECT_EQ(error.line(), std::size_t {12});
    EXPECT_EQ(error.column(), std::size_t {3});
    EXPECT_EQ(std::string {error.what()}, std::string {"line 12, column 3: expected a term"});
  }

  // A hash all alike: the table compares what the ids name, past its growths.
  constexpr bool files_ids(std::uint64_t spread)
  {
    logical::detail::id_table  table;
    std::vector<std::uint32_t> held;
    const auto                 find = [&](std::uint32_t value) {
                                        return table.find(value * spread, [&](std::uint32_t id) { return held[id] == value; });
                                      };
    for (std::uint32_t value {0}; value < 100; ++value) {
      if (find(7 * value) != logical::detail::no_id) {
        return false;
      }
      table.insert((std::uint64_t {7} *value) * spread, value);
      held.push_back(7 * value);
    }
    for (std::uint32_t value {0}; value < 100; ++value) {
      if (find(7 * value) != value || find((7 * value) + 1) != logical::detail::no_id) {
        return false;
      }
    }
    return true;
  }

  static_assert(files_ids(0) && files_ids(1) && files_ids(0x9E3779B97F4A7C15ULL));

  TEST(core_ids_are_filed)
  {
    EXPECT(files_ids(0) && files_ids(16));
    EXPECT(logical::detail::hash_text("ab") != logical::detail::hash_text("ba"));
    EXPECT(logical::detail::hash_text("") != logical::detail::hash_text(std::string_view {"\0", 1}));
  }

  // Each component once, its first reached vertex first, after every component its arcs go to: against reachability.
  TEST(core_strong_components)
  {
    std::uint64_t state {1};
    for (std::size_t round {0}; round < 300; ++round) {
      const std::size_t                       n {round % 9};
      std::vector<std::vector<std::uint32_t>> next(n);
      std::vector<std::vector<bool>>          reach(n, std::vector<bool>(n, false));
      for (std::size_t v {0}; v < n; ++v) {
        reach[v][v] = true;
        for (std::uint32_t w {0}; w < n; ++w) {
          state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
          if ((state >> 60U) < 3U) {
            next[v].push_back(w);
            reach[v][w] = true;
          }
        }
      }
      for (std::size_t k {0}; k < n; ++k) {
        for (std::size_t a {0}; a < n; ++a) {
          for (std::size_t b {0}; b < n; ++b) {
            reach[a][b] = reach[a][b] || (reach[a][k] && reach[k][b]);
          }
        }
      }
      std::vector<std::size_t> part(n, n);
      std::size_t              count {0};
      logical::detail::strong_components(n, [&next](std::uint32_t v) -> const std::vector<std::uint32_t>& { return next[v]; },
                                         [&](std::span<const std::uint32_t> members) {
                                           for (const std::uint32_t v : members) {
                                             EXPECT(part[v] == n);
                                             EXPECT(reach[members.front()][v]);
                                             part[v] = count;
                                           }
                                           ++count;
                                         });
      for (std::size_t a {0}; a < n; ++a) {
        for (std::size_t b {0}; b < n; ++b) {
          EXPECT((part[a] == part[b]) == (reach[a][b] && reach[b][a]));
          EXPECT(!reach[a][b] || part[b] <= part[a]);
        }
      }
    }
  }
} // namespace

/*!
 * \file budget.hpp
 * \brief What the searches of every layer share about their limits and restarts: the "no limit" budget and the Luby
 *        sequence.
 *
 *        Its one key idea: a budget is a count of work units (conflicts, nodes, inferences); its largest value means
 *        none, so a caller never needs a second flag.
 */
#ifndef LOGICAL_CORE_BUDGET_HPP
#define LOGICAL_CORE_BUDGET_HPP

#include <bit>
#include <cstdint>

namespace logical {

  //! \brief The budget meaning "no limit".
  inline constexpr std::uint64_t unlimited {~std::uint64_t {0}};

  namespace detail {

    //! \brief The `index`-th term (from 0) of the Luby sequence 1 1 2 1 1 2 4 1 1 2 1 1 2 4 8 …
    [[nodiscard]] constexpr std::uint64_t luby(std::uint64_t index) noexcept
    {
      // With i = index + 1 and 2^(k-1) <= i < 2^k: the term is 2^(k-1) when i = 2^k - 1, else that of
      // i - 2^(k-1) + 1, an earlier copy of the sequence.
      if (index == ~std::uint64_t {0}) {
        return 1; // the 2^64-th term: i = 2^64 maps to the first term of a copy
      }
      std::uint64_t i {index + 1};
      while (true) {
        const std::uint64_t half {std::bit_floor(i)};
        if (i == (2 * half) - 1) {
          return half;
        }
        i -= half - 1;
      }
    }
  } // namespace detail
} // namespace logical

#endif // LOGICAL_CORE_BUDGET_HPP

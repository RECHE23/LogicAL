/*!
 * \file random.hpp
 * \brief A small deterministic pseudo-random generator usable in constant evaluation, for the heuristics that break
 *        ties at random (restarts, phase choice, value order) and for the test generators.
 *
 *        Its one key idea: the stream is a pure function of the seed (SplitMix64), so a search is reproducible to the
 *        bit, at compile time as at run time, on every platform.
 *
 *        AlgebraicAL holds a copy of this header: change both together (`make check-shared-core` compares their code).
 */
#ifndef LOGICAL_CORE_RANDOM_HPP
#define LOGICAL_CORE_RANDOM_HPP

#include <cstdint>

namespace logical {

  //! \brief SplitMix64: a 64-bit generator with one word of state. Not for cryptography.
  class splitmix64
  {
  public:

    constexpr explicit splitmix64(std::uint64_t seed = 0) noexcept : state_ {seed}
    {}

    //! \brief The next 64-bit word of the stream.
    constexpr std::uint64_t next() noexcept
    {
      state_ += 0x9E3779B97F4A7C15ULL;
      std::uint64_t z {state_};
      z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
      z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
      return z ^ (z >> 31U);
    }

    //! \brief A value in `[0, bound)`, `bound` nonzero: a multiply-shift of the high 32 bits for a bound that fits in
    //!        32 bits (no 128-bit arithmetic, which MSVC lacks), the remainder of the word otherwise; the bias is
    //!        below 2^-32 for every bound the library draws.
    constexpr std::uint64_t below(std::uint64_t bound) noexcept
    {
      if (bound <= 0xFFFFFFFFULL) {
        return ((next() >> 32U) * bound) >> 32U;
      }
      return next() % bound;
    }

  private:

    std::uint64_t state_;
  };
} // namespace logical

#endif // LOGICAL_CORE_RANDOM_HPP

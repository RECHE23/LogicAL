/*!
 * \file hash.hpp
 * \brief FNV-1a, the hash of the library's open-addressing tables (names, interned strings, products of literals).
 *
 *        Its one key idea: one multiply and one exclusive or per input word, a pure function of the input, so tables
 *        built at compile time and at run time probe alike on every platform.
 */
#ifndef LOGICAL_CORE_HASH_HPP
#define LOGICAL_CORE_HASH_HPP

#include <cstdint>
#include <string_view>

namespace logical {

  //! \brief The FNV-1a offset basis, the hash of nothing.
  inline constexpr std::uint64_t fnv1a_basis {14695981039346656037ULL};

  /*!
   * \brief One FNV-1a step: `hash` with `value` mixed in.
   * \param hash  The hash so far (`fnv1a_basis` first).
   * \param value The next word (a byte, a literal's code).
   * \return The new hash.
   */
  [[nodiscard]] constexpr std::uint64_t fnv1a_mix(std::uint64_t hash,
                                                  std::uint64_t value) noexcept
  {
    return (hash ^ value) * 1099511628211ULL;
  }

  //! \brief The FNV-1a hash of the bytes of `text`.
  [[nodiscard]] constexpr std::uint64_t fnv1a(std::string_view text) noexcept
  {
    std::uint64_t hash {fnv1a_basis};
    for (const char c : text) {
      hash = fnv1a_mix(hash, static_cast<unsigned char>(c));
    }
    return hash;
  }
} // namespace logical

#endif // LOGICAL_CORE_HASH_HPP

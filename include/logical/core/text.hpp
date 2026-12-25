/*!
 * \file text.hpp
 * \brief Text helpers the parsers share for their error messages.
 *
 *        Its one key idea: a message quotes one byte of the source, which may be the first byte of a multi-byte UTF-8
 *        character; written `\xNN` past ASCII, the message stays valid UTF-8 whatever the source held.
 */
#ifndef LOGICAL_CORE_TEXT_HPP
#define LOGICAL_CORE_TEXT_HPP

#include <string>
#include <string_view>

namespace logical {

  /*!
   * \brief One character of a source in quotes for a message: `'c'` for ASCII, `'\\xNN'` (lower-case hexadecimal) for a
   *        byte from 0x80 up.
   * \param c The character.
   * \return The quoted character.
   */
  [[nodiscard]] constexpr std::string quoted_character(char c)
  {
    const auto byte {static_cast<unsigned char>(c)};
    if (byte < 0x80U) {
      return std::string {"'"} + c + "'";
    }
    constexpr std::string_view digits {"0123456789abcdef"};
    return std::string {"'\\x"} + digits[byte >> 4U] + digits[byte & 15U] + "'";
  }
} // namespace logical

#endif // LOGICAL_CORE_TEXT_HPP

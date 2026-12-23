/*!
 * \file parse_error.hpp
 * \brief The error every reader of LogicAL throws on a text it cannot read, with its place there.
 */
#ifndef LOGICAL_CORE_PARSE_ERROR_HPP
#define LOGICAL_CORE_PARSE_ERROR_HPP

#include <cstddef>
#include <stdexcept>
#include <string>

namespace logical {

  /*!
   * \brief A syntax error, or a construct the reader does not know, with the position (from 1) of the offending character
   *        or token. The layers name it `asp::parse_error`, `csp::parse_error` and `logic::parse_error`: one type.
   */
  class parse_error : public std::invalid_argument
  {
  public:

    /*!
     * \brief An error at `line`, `column`.
     * \param message What is wrong.
     * \param line    The line, from 1.
     * \param column  The column, from 1, in bytes.
     */
    parse_error(const std::string& message,
                std::size_t        line,
                std::size_t        column)
      : std::invalid_argument("line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + message),
        line_ {line}, column_ {column}
    {}

    //! \brief The line of the error, from 1.
    [[nodiscard]] std::size_t line() const noexcept
    {
      return line_;
    }

    //! \brief The column of the error, from 1.
    [[nodiscard]] std::size_t column() const noexcept
    {
      return column_;
    }

  private:

    std::size_t line_;
    std::size_t column_;
  };
} // namespace logical

#endif // LOGICAL_CORE_PARSE_ERROR_HPP

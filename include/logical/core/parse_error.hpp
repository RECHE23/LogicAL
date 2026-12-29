/*!
 * \file parse_error.hpp
 * \brief The error every parser of the library throws on a syntax error, with its position.
 *
 *        Its one key idea: each layer's `parse_error` (ASP, FlatZinc, Prolog/Datalog) derives from this one, so a caller
 *        reading several languages catches them all at once and still tells them apart.
 */
#ifndef LOGICAL_CORE_PARSE_ERROR_HPP
#define LOGICAL_CORE_PARSE_ERROR_HPP

#include <cstddef>
#include <string>

#include "error.hpp"

namespace logical {

  //! \brief A syntax error at a line and a column, its message `line L, column C: what`.
  class parse_error : public argument_error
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
      : argument_error("line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + message),
        line_ {line}, column_ {column}
    {}

    //! \brief The line of the error, from 1.
    [[nodiscard]] std::size_t line() const noexcept
    {
      return line_;
    }

    //! \brief The column of the error, from 1, in bytes.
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

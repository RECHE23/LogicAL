/*!
 * \file dimacs.hpp
 * \brief Reading and writing formulas in the DIMACS CNF format, the lingua franca of SAT solvers and benchmark sets.
 *
 *        Its one key idea: the reader is strict, so a malformed file is an error that names its line rather than a
 *        formula silently different from the one meant. It accepts the format as found in practice: comment lines
 *        (`c …`) anywhere, clauses spanning or sharing lines, and SATLIB's trailing `%` line, which ends the input.
 */
#ifndef LOGICAL_SAT_DIMACS_HPP
#define LOGICAL_SAT_DIMACS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cnf.hpp"
#include "literal.hpp"

namespace logical::sat {

  namespace detail {

    //! \brief Appends the decimal digits of `value` to `out`.
    constexpr void append_integer(std::string& out,
                                  std::int64_t value)
    {
      if (value < 0) {
        out += '-';
      }
      // The magnitude as unsigned, so the most negative value has one too.
      std::uint64_t magnitude     {value < 0 ? std::uint64_t {0} - static_cast<std::uint64_t>(value)
                                         : static_cast<std::uint64_t>(value)};
      std::array<char, 20> digits {};
      std::size_t          count  {0};
      if (magnitude == 0) {
        out += '0';
      }
      while (magnitude != 0) {
        digits[count] = static_cast<char>('0' + static_cast<int>(magnitude % 10U));
        ++count;
        magnitude /= 10U;
      }
      while (count > 0) {
        --count;
        out += digits[count];
      }
    }

    //! \brief The message of a DIMACS error: what went wrong and on which line.
    [[nodiscard]] constexpr std::string dimacs_message(std::string_view what,
                                                       std::size_t      line)
    {
      std::string message {"logical::sat::parse_dimacs: "};
      message += what;
      message += " (line ";
      append_integer(message, static_cast<std::int64_t>(line));
      message += ')';
      return message;
    }

    //! \brief Whether `c` is DIMACS whitespace within a line (the reader splits lines at '\n' beforehand).
    [[nodiscard]] constexpr bool is_space(char c) noexcept
    {
      return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
    }

    //! \brief The whitespace-separated tokens of one line.
    [[nodiscard]] constexpr std::vector<std::string_view> tokens(std::string_view line)
    {
      std::vector<std::string_view> out;
      std::size_t                   i {0};
      while (i < line.size()) {
        while (i < line.size() && is_space(line[i])) {
          ++i;
        }
        const std::size_t start {i};
        while (i < line.size() && !is_space(line[i])) {
          ++i;
        }
        if (i > start) {
          out.push_back(line.substr(start, i - start));
        }
      }
      return out;
    }

    /*!
     * \brief The integer a token spells: an optional `-` (or `+`), then decimal digits.
     * \param token The token.
     * \param limit The largest magnitude accepted.
     * \param line  The line number, for the error message.
     * \throws std::invalid_argument If the token is not such an integer or its magnitude exceeds `limit`.
     */
    [[nodiscard]] constexpr std::int64_t parse_integer(std::string_view token,
                                                       std::int64_t     limit,
                                                       std::size_t      line)
    {
      std::size_t i        {0};
      bool        negative {false};
      if (token[0] == '-' || token[0] == '+') {
        negative = token[0] == '-';
        i        = 1;
      }
      if (i == token.size()) {
        throw std::invalid_argument(dimacs_message("expected an integer", line));
      }
      std::int64_t value {0};
      for (; i < token.size(); ++i) {
        const char c {token[i]};
        if (c < '0' || c > '9') {
          throw std::invalid_argument(dimacs_message("expected an integer", line));
        }
        value = (value * 10) + (c - '0');
        if (value > limit) {
          throw std::invalid_argument(dimacs_message("integer out of range", line));
        }
      }
      return negative ? -value : value;
    }
  } // namespace detail

  /*!
   * \brief Reads a formula in DIMACS CNF.
   *
   *        The input is a header `p cnf V C`, then `C` clauses over the variables `1 … V`, each a sequence of
   *        nonzero integers ended by `0`. Lines starting with `c` are comments, wherever they appear; a line starting
   *        with `%` ends the input (SATLIB's convention). Blank lines are ignored.
   *
   * \param text The DIMACS text.
   * \return The formula, with `V` variables and its clauses in file order (variable `k` of the file is variable
   *         `k - 1` of the formula).
   * \throws std::invalid_argument If the header is missing, repeated or malformed, a token is not an integer, a
   *                               literal names a variable above `V`, the last clause has no terminating `0`, or the
   *                               number of clauses differs from `C`. The message names the line.
   */
  [[nodiscard]] constexpr cnf parse_dimacs(std::string_view text)
  {
    constexpr std::int64_t clause_limit     {0x7FFFFFFFFFFFLL};
    cnf                    formula;
    bool                   header_seen      {false};
    std::int64_t           declared_vars    {0};
    std::int64_t           declared_clauses {0};
    std::vector<literal>   current;
    bool                   clause_open      {false};
    std::size_t            line_number      {0};
    std::size_t            pos              {0};
    while (pos < text.size()) {
      std::size_t end {text.find('\n', pos)};
      if (end == std::string_view::npos) {
        end = text.size();
      }
      const std::string_view line {text.substr(pos, end - pos)};
      pos = end + 1;
      ++line_number;
      const std::vector<std::string_view> words {detail::tokens(line)};
      if (words.empty() || words[0][0] == 'c') {
        continue;
      }
      if (words[0][0] == '%') {
        break;
      }
      if (words[0] == "p") {
        if (header_seen) {
          throw std::invalid_argument(detail::dimacs_message("second header", line_number));
        }
        if (words.size() != 4 || words[1] != "cnf") {
          throw std::invalid_argument(detail::dimacs_message("malformed header, expected 'p cnf <variables> <clauses>'", line_number));
        }
        declared_vars    = detail::parse_integer(words[2], max_variables, line_number);
        declared_clauses = detail::parse_integer(words[3], clause_limit, line_number);
        if (declared_vars < 0 || declared_clauses < 0) {
          throw std::invalid_argument(detail::dimacs_message("negative count in header", line_number));
        }
        formula     = cnf {static_cast<std::uint32_t>(declared_vars)};
        header_seen = true;
        continue;
      }
      if (!header_seen) {
        throw std::invalid_argument(detail::dimacs_message("clause before the 'p cnf' header", line_number));
      }
      for (const std::string_view word : words) {
        const std::int64_t value {detail::parse_integer(word, max_variables, line_number)};
        if (value == 0) {
          formula.add_clause(current);
          current.clear();
          clause_open = false;
          continue;
        }
        if (value > declared_vars || -value > declared_vars) {
          throw std::invalid_argument(detail::dimacs_message("literal names a variable above the header's count", line_number));
        }
        current.push_back(literal::from_dimacs(value));
        clause_open = true;
      }
    }
    if (!header_seen) {
      throw std::invalid_argument(detail::dimacs_message("no 'p cnf' header", line_number));
    }
    if (clause_open) {
      throw std::invalid_argument(detail::dimacs_message("last clause not terminated by 0", line_number));
    }
    if (std::cmp_not_equal(formula.num_clauses(), declared_clauses)) {
      throw std::invalid_argument(detail::dimacs_message("clause count differs from the header's", line_number));
    }
    return formula;
  }

  /*!
   * \brief Writes a formula in DIMACS CNF: the header `p cnf V C`, then one clause per line.
   * \param formula The formula.
   * \return The text; `parse_dimacs` reads it back to an equal formula.
   */
  [[nodiscard]] constexpr std::string to_dimacs(const cnf& formula)
  {
    std::string out {"p cnf "};
    detail::append_integer(out, static_cast<std::int64_t>(formula.num_vars()));
    out += ' ';
    detail::append_integer(out, static_cast<std::int64_t>(formula.num_clauses()));
    out += '\n';
    for (const clause& c : formula.clauses()) {
      for (const literal l : c) {
        detail::append_integer(out, l.to_dimacs());
        out += ' ';
      }
      out += "0\n";
    }
    return out;
  }
} // namespace logical::sat

#endif // LOGICAL_SAT_DIMACS_HPP

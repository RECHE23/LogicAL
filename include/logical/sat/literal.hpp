/*!
 * \file literal.hpp
 * \brief Propositional variables and literals: the alphabet every clause, formula and solver of `logical::sat` is
 *        written in.
 *
 *        Its one key idea: a literal is one 32-bit code, `2 * variable + sign`, so a literal and its negation are
 *        neighbours (`code ^ 1`) and a literal indexes per-literal tables directly (watch lists, values). Variables are
 *        numbered from 0; DIMACS numbers them from 1, and `from_dimacs` / `to_dimacs` translate.
 */
#ifndef LOGICAL_SAT_LITERAL_HPP
#define LOGICAL_SAT_LITERAL_HPP

#include <compare>
#include <cstdint>
#include <stdexcept>

#include "../core/error.hpp"

namespace logical::sat {

  //! \brief The number of variables a formula may hold: a literal's code `2 * variable + 1` must fit below
  //!        `2^32 - 1`, which the solver keeps free as a sentinel, and its DIMACS number must fit a signed 32-bit int.
  inline constexpr std::uint32_t max_variables {0x7FFFFFFEU};

  /*!
   * \brief A propositional literal: a variable or its negation, encoded as `2 * variable + sign` (sign 1 is the
   *        negation).
   *
   *        Literals compare by their code, so sorting a clause groups the two literals of one variable together.
   *        A default-constructed literal is the positive literal of variable 0.
   */
  struct literal
  {
    std::uint32_t code {0}; //!< `2 * var() + (sign() ? 1 : 0)`.

    /*!
     * \brief The positive literal of `variable`.
     * \param variable The variable, below `max_variables`.
     * \return The literal `variable`.
     * \throws std::length_error If `variable >= max_variables`.
     */
    [[nodiscard]] static constexpr literal positive(std::uint32_t variable)
    {
      check_variable(variable);
      return literal {variable * 2U};
    }

    /*!
     * \brief The negative literal of `variable`.
     * \param variable The variable, below `max_variables`.
     * \return The literal `¬variable`.
     * \throws std::length_error If `variable >= max_variables`.
     */
    [[nodiscard]] static constexpr literal negative(std::uint32_t variable)
    {
      check_variable(variable);
      return literal {(variable * 2U) + 1U};
    }

    /*!
     * \brief The literal of `variable` with the given polarity.
     * \param variable The variable, below `max_variables`.
     * \param negated  Whether the literal is the negation.
     * \return `negative(variable)` if `negated`, `positive(variable)` otherwise.
     * \throws std::length_error If `variable >= max_variables`.
     */
    [[nodiscard]] static constexpr literal make(std::uint32_t variable,
                                                bool          negated)
    {
      return negated ? negative(variable) : positive(variable);
    }

    /*!
     * \brief The literal a nonzero DIMACS integer names: `k > 0` is variable `k - 1`, `-k` its negation.
     * \param value The DIMACS literal.
     * \return The literal.
     * \throws std::invalid_argument If `value` is zero (DIMACS' clause terminator, not a literal).
     * \throws std::length_error     If `|value| > max_variables`.
     */
    [[nodiscard]] static constexpr literal from_dimacs(std::int64_t value)
    {
      if (value == 0) {
        throw argument_error("logical::sat::literal: 0 is not a DIMACS literal");
      }
      // The magnitude as unsigned, so the most negative value has one too.
      const std::uint64_t magnitude {value < 0 ? std::uint64_t {0} - static_cast<std::uint64_t>(value)
                                               : static_cast<std::uint64_t>(value)};
      if (magnitude > max_variables) {
        throw size_error("logical::sat::literal: DIMACS variable out of range");
      }
      return make(static_cast<std::uint32_t>(magnitude - 1), value < 0);
    }

    //! \brief The variable.
    [[nodiscard]] constexpr std::uint32_t var() const noexcept
    {
      return code >> 1U;
    }

    //! \brief Whether the literal is negative (the negation of its variable).
    [[nodiscard]] constexpr bool sign() const noexcept
    {
      return (code & 1U) != 0;
    }

    //! \brief The DIMACS integer of the literal: `var() + 1`, negated if `sign()`.
    [[nodiscard]] constexpr std::int64_t to_dimacs() const noexcept
    {
      const auto number {static_cast<std::int64_t>(var()) + 1};
      return sign() ? -number : number;
    }

    //! \brief The negation.
    [[nodiscard]] constexpr literal operator~() const noexcept
    {
      return literal {code ^ 1U};
    }

    [[nodiscard]] friend constexpr bool                 operator==(literal,
                                                                   literal) noexcept = default;
    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(literal a,
                                                                    literal b) noexcept
    {
      return a.code <=> b.code;
    }

  private:

    static constexpr void check_variable(std::uint32_t variable)
    {
      if (variable >= max_variables) {
        throw size_error("logical::sat::literal: variable out of range");
      }
    }
  };
} // namespace logical::sat

#endif // LOGICAL_SAT_LITERAL_HPP

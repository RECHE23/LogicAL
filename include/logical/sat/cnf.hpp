/*!
 * \file cnf.hpp
 * \brief A formula in conjunctive normal form: a number of variables and a list of clauses, each a disjunction of
 *        literals.
 *
 *        Its one key idea: `cnf` is a plain value — it stores clauses as given, without simplifying them — so a
 *        formula built here, read from DIMACS or produced by an encoding is exactly what is handed to the solver or
 *        written back out. It offers the same `new_var` / `add_clause` interface as the solver, so the encodings of
 *        `encodings.hpp` write into either.
 */
#ifndef LOGICAL_SAT_CNF_HPP
#define LOGICAL_SAT_CNF_HPP

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <vector>

#include "../core/error.hpp"
#include "literal.hpp"

namespace logical::sat {

  //! \brief A clause: a disjunction of literals (the empty clause is false).
  using clause = std::vector<literal>;

  /*!
   * \brief A CNF formula over the variables `0 … num_vars() - 1`.
   *
   *        Adding a clause that mentions a variable at or past `num_vars()` raises `num_vars()` to cover it.
   */
  class cnf
  {
  public:

    constexpr cnf() = default;

    /*!
     * \brief A formula over `variables` variables and no clause.
     * \param variables The number of variables.
     * \throws std::length_error If `variables > max_variables`.
     */
    constexpr explicit cnf(std::uint32_t variables) : num_vars_ {variables}
    {
      if (variables > max_variables) {
        throw size_error("logical::sat::cnf: too many variables");
      }
    }

    //! \brief The number of variables.
    [[nodiscard]] constexpr std::uint32_t num_vars() const noexcept
    {
      return num_vars_;
    }

    //! \brief The number of clauses.
    [[nodiscard]] constexpr std::size_t num_clauses() const noexcept
    {
      return clauses_.size();
    }

    //! \brief The clauses, in the order they were added.
    [[nodiscard]] constexpr const std::vector<clause>& clauses() const noexcept
    {
      return clauses_;
    }

    /*!
     * \brief Adds a fresh variable.
     * \return Its index (the previous `num_vars()`).
     * \throws std::length_error If the formula already holds `max_variables` variables.
     */
    constexpr std::uint32_t new_var()
    {
      if (num_vars_ >= max_variables) {
        throw size_error("logical::sat::cnf: too many variables");
      }
      return num_vars_++;
    }

    /*!
     * \brief Appends a clause as given (duplicates and complementary literals are kept).
     * \param literals The clause's literals.
     * \throws std::length_error If a literal's variable is not below `max_variables` (a literal built from a raw
     *                           code); the formula is then unchanged.
     */
    constexpr void add_clause(std::span<const literal> literals)
    {
      for (const literal l : literals) {
        if (l.var() >= max_variables) {
          throw size_error("logical::sat::cnf: variable out of range");
        }
      }
      for (const literal l : literals) {
        if (l.var() >= num_vars_) {
          num_vars_ = l.var() + 1;
        }
      }
      clauses_.emplace_back(literals.begin(), literals.end());
    }

    /*!
     * \brief Appends a clause as given.
     * \param literals The clause's literals.
     * \throws std::length_error As the `std::span` overload.
     */
    constexpr void add_clause(std::initializer_list<literal> literals)
    {
      add_clause(std::span<const literal> {literals.begin(), literals.size()});
    }

    [[nodiscard]] friend constexpr bool operator==(const cnf&,
                                                   const cnf&) = default;

  private:

    std::uint32_t       num_vars_ {0};
    std::vector<clause> clauses_;
  };

  /*!
   * \brief Whether `assignment` satisfies every clause of `formula`.
   * \param formula    The formula.
   * \param assignment One truth value per variable (`assignment[v]` is the value of variable `v`).
   * \return `true` if every clause holds a literal the assignment makes true.
   * \throws std::invalid_argument If `assignment` has fewer than `formula.num_vars()` values.
   */
  [[nodiscard]] constexpr bool satisfies(const cnf&               formula,
                                         const std::vector<bool>& assignment)
  {
    if (assignment.size() < formula.num_vars()) {
      throw argument_error("logical::sat::satisfies: assignment shorter than the formula");
    }
    for (const clause& c : formula.clauses()) {
      bool satisfied {false};
      for (const literal l : c) {
        if (assignment[l.var()] != l.sign()) {
          satisfied = true;
          break;
        }
      }
      if (!satisfied) {
        return false;
      }
    }
    return true;
  }
} // namespace logical::sat

#endif // LOGICAL_SAT_CNF_HPP

/*!
 * \file proof.hpp
 * \brief Clausal proofs of unsatisfiability: the DRAT steps the solver records, their text form for external
 *        checkers such as drat-trim, and a small checker of its own.
 *
 *        Its one key idea: every clause the solver learns follows from the clauses it holds by unit propagation alone
 *        (it is *RUP*, reverse unit propagation), so the sequence of learnt and deleted clauses, ending with the empty
 *        clause, certifies an UNSAT answer independently of the solver. `check_rup_proof` replays such a sequence;
 *        it checks RUP only (not the more general RAT property, which this solver never needs), with plain repeated
 *        propagation: meant for tests and moderate formulas, not for industrial proofs.
 */
#ifndef LOGICAL_SAT_PROOF_HPP
#define LOGICAL_SAT_PROOF_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "cnf.hpp"
#include "dimacs.hpp"
#include "literal.hpp"

namespace logical::sat {

  //! \brief One step of a DRAT proof: a clause added (derived) or deleted.
  struct proof_step
  {
    bool   deletion {false}; //!< Whether the step deletes `literals` rather than adding it.
    clause literals;         //!< The clause; empty in the final step of a refutation.

    [[nodiscard]] friend constexpr bool operator==(const proof_step&,
                                                   const proof_step&) = default;
  };

  /*!
   * \brief The DRAT text of a proof: one step per line, an addition as its DIMACS literals and `0`, a deletion
   *        prefixed by `d`.
   * \param steps The proof.
   * \return The text, as drat-trim reads it alongside the formula's DIMACS.
   */
  [[nodiscard]] constexpr std::string to_drat(std::span<const proof_step> steps)
  {
    std::string out;
    for (const proof_step& step : steps) {
      if (step.deletion) {
        out += "d ";
      }
      for (const literal l : step.literals) {
        detail::append_integer(out, l.to_dimacs());
        out += ' ';
      }
      out += "0\n";
    }
    return out;
  }

  namespace detail {

    //! \brief The clause, sorted with duplicates removed: the key under which a deletion finds its clause.
    [[nodiscard]] constexpr clause normalized(clause c)
    {
      std::ranges::sort(c);
      const auto duplicates {std::ranges::unique(c)};
      c.erase(duplicates.begin(), duplicates.end());
      return c;
    }

    /*!
     * \brief Whether unit propagation over `clauses`, starting from `values` (per literal code: 1 true, -1 false,
     *        0 unassigned), reaches a conflict. `values` holds the propagated assignment afterwards.
     */
    [[nodiscard]] constexpr bool propagates_to_conflict(const std::vector<clause>& clauses,
                                                        const std::vector<bool>&   live,
                                                        std::vector<std::int8_t>&  values)
    {
      bool changed {true};
      while (changed) {
        changed = false;
        for (std::size_t k {0}; k < clauses.size(); ++k) {
          if (!live[k]) {
            continue;
          }
          std::size_t unassigned {0};
          literal     last       {};
          bool        satisfied  {false};
          for (const literal l : clauses[k]) {
            if (values[l.code] > 0) {
              satisfied = true;
              break;
            }
            if (values[l.code] == 0) {
              ++unassigned;
              last = l;
            }
          }
          if (satisfied) {
            continue;
          }
          if (unassigned == 0) {
            return true;
          }
          if (unassigned == 1) {
            values[last.code]        = 1;
            values[(~last).code]     = -1;
            changed                  = true;
          }
        }
      }
      return false;
    }
  } // namespace detail

  /*!
   * \brief Whether `steps` is a valid RUP refutation of `formula`: each added clause follows by unit propagation
   *        from the formula and the clauses added before it (minus those deleted), and some step adds the empty
   *        clause.
   *
   *        A deletion of a clause not currently held makes the proof invalid. Steps after the empty clause are
   *        ignored.
   * \param formula The formula refuted.
   * \param steps   The proof.
   * \return `true` if the proof checks.
   */
  [[nodiscard]] constexpr bool check_rup_proof(const cnf&                  formula,
                                               std::span<const proof_step> steps)
  {
    std::uint32_t variables {formula.num_vars()};
    for (const proof_step& step : steps) {
      for (const literal l : step.literals) {
        variables = std::max(variables, l.var() + 1);
      }
    }
    std::vector<clause> clauses;
    std::vector<bool>   live;
    for (const clause& c : formula.clauses()) {
      clauses.push_back(detail::normalized(c));
      live.push_back(true);
    }
    for (const proof_step& step : steps) {
      const clause c {detail::normalized(step.literals)};
      if (step.deletion) {
        bool found {false};
        for (std::size_t k {clauses.size()}; k > 0; --k) {
          if (live[k - 1] && clauses[k - 1] == c) {
            live[k - 1] = false;
            found       = true;
            break;
          }
        }
        if (!found) {
          return false;
        }
        continue;
      }
      std::vector<std::int8_t> values(std::size_t {2} *variables, 0);
      bool                     tautology          {false};
      for (const literal l : c) {
        if (values[l.code] > 0) {
          tautology = true;
        }
        values[l.code]        = -1;
        values[(~l).code]     = 1;
      }
      if (!tautology && !detail::propagates_to_conflict(clauses, live, values)) {
        return false;
      }
      if (c.empty()) {
        return true;
      }
      clauses.push_back(c);
      live.push_back(true);
    }
    return false;
  }
} // namespace logical::sat

#endif // LOGICAL_SAT_PROOF_HPP

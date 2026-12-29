/*!
 * \file generators.hpp
 * \brief Families of formulas for tests and benchmarks: the pigeonhole principle and uniform random k-SAT.
 *
 *        Its one key idea: each generator is a pure function of its parameters (and seed, through
 *        `logical::splitmix64`), so the same instance is produced at compile time, at run time and on every platform.
 */
#ifndef LOGICAL_SAT_GENERATORS_HPP
#define LOGICAL_SAT_GENERATORS_HPP

#include <cstdint>
#include <stdexcept>
#include <vector>

#include "../core/error.hpp"
#include "../core/random.hpp"
#include "cnf.hpp"
#include "encodings.hpp"
#include "literal.hpp"

namespace logical::sat {

  /*!
   * \brief The pigeonhole formula PHP(pigeons, holes): every pigeon sits in a hole, no hole holds two pigeons.
   *
   *        Variable `p * holes + h` means "pigeon p sits in hole h". The formula is unsatisfiable exactly when
   *        `pigeons > holes`, and hard for resolution (hence for CDCL) as it grows.
   * \param pigeons The number of pigeons.
   * \param holes   The number of holes.
   * \return The formula: `pigeons` clauses of length `holes`, then the pairwise exclusions of each hole.
   * \throws std::length_error If `pigeons * holes` exceeds `max_variables`.
   */
  [[nodiscard]] constexpr cnf pigeonhole(std::uint32_t pigeons,
                                         std::uint32_t holes)
  {
    if (holes != 0 && pigeons > max_variables / holes) {
      throw size_error("logical::sat::pigeonhole: too many variables");
    }
    cnf                  formula {pigeons * holes};
    std::vector<literal> lits;
    for (std::uint32_t p {0}; p < pigeons; ++p) {
      lits.clear();
      for (std::uint32_t h {0}; h < holes; ++h) {
        lits.push_back(literal::positive((p * holes) + h));
      }
      formula.add_clause(lits);
    }
    for (std::uint32_t h {0}; h < holes; ++h) {
      lits.clear();
      for (std::uint32_t p {0}; p < pigeons; ++p) {
        lits.push_back(literal::positive((p * holes) + h));
      }
      at_most_one(formula, lits, amo_encoding::pairwise);
    }
    return formula;
  }

  /*!
   * \brief A uniform random k-CNF: `clauses` clauses, each of `k` distinct variables drawn uniformly from
   *        `variables`, each negated with probability one half. At `clauses ≈ 4.26 · variables` a random 3-CNF is at
   *        the satisfiability threshold, where it is hardest.
   * \param variables The number of variables.
   * \param clauses   The number of clauses.
   * \param k         The clause length, at most `variables`.
   * \param seed      The seed of the generator.
   * \return The formula.
   * \throws std::invalid_argument If `k > variables` or `k` is zero.
   * \throws std::length_error     If `variables > max_variables`.
   */
  [[nodiscard]] constexpr cnf random_k_cnf(std::uint32_t variables,
                                           std::uint32_t clauses,
                                           std::uint32_t k,
                                           std::uint64_t seed)
  {
    if (k == 0 || k > variables) {
      throw argument_error("logical::sat::random_k_cnf: k must lie in [1, variables]");
    }
    cnf                  formula {variables};
    splitmix64           random  {seed};
    std::vector<literal> lits;
    for (std::uint32_t c {0}; c < clauses; ++c) {
      lits.clear();
      while (lits.size() < k) {
        const auto v     {static_cast<std::uint32_t>(random.below(variables))};
        bool       fresh {true};
        for (const literal l : lits) {
          fresh = fresh && l.var() != v;
        }
        if (fresh) {
          lits.push_back(literal::make(v, (random.next() & 1U) != 0));
        }
      }
      formula.add_clause(lits);
    }
    return formula;
  }
} // namespace logical::sat

#endif // LOGICAL_SAT_GENERATORS_HPP

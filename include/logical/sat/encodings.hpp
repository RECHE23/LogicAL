/*!
 * \file encodings.hpp
 * \brief Clausal encodings of cardinality constraints — at most one, exactly one, at most / at least / exactly `k` of
 *        a set of literals — written into a formula or straight into a solver.
 *
 *        Its one key idea: an encoding only needs to create variables and add clauses, so it is written once against
 *        that interface (`clause_sink`) and serves `cnf` and `solver` alike. Literals count with multiplicity: a
 *        literal given twice counts twice. The encodings with auxiliary variables (sequential counters) preserve
 *        satisfiability exactly: every assignment of the given literals that meets the bound extends to the auxiliary
 *        variables, and none that breaks it does; unit propagation detects a violated bound.
 */
#ifndef LOGICAL_SAT_ENCODINGS_HPP
#define LOGICAL_SAT_ENCODINGS_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

#include "literal.hpp"

namespace logical::sat {

  //! \brief What an encoding writes into: something that counts and creates variables and takes clauses (`cnf`,
  //!        `solver`). Every encoding first creates the variables of the literals it is given, so its auxiliaries
  //!        (from `new_var`) never coincide with them; a caller creates its other variables before encoding, or
  //!        they may coincide with the auxiliaries.
  template <typename Sink>
  concept clause_sink = requires(Sink & sink, std::span<const literal> c) {
    { sink.num_vars() } -> std::convertible_to<std::uint32_t>;
    { sink.new_var() } -> std::convertible_to<std::uint32_t>;
    sink.add_clause(c);
  };

  //! \brief How `at_most_one` and `exactly_one` encode "at most one".
  enum class amo_encoding : std::uint8_t
  {
    automatic,  //!< Pairwise up to 6 literals, sequential above.
    pairwise,   //!< One binary clause per pair: no auxiliary variable, `n (n - 1) / 2` clauses.
    sequential, //!< Sinz's sequential counter: `n - 1` auxiliary variables, `3n - 4` clauses.
  };

  namespace detail {

    template <clause_sink Sink>
    constexpr void emit(Sink&                          sink,
                        std::initializer_list<literal> c)
    {
      sink.add_clause(std::span<const literal> {c.begin(), c.size()});
    }

    //! \brief Creates in `sink` every variable `lits` mention, so the auxiliaries created next are fresh.
    template <clause_sink Sink>
    constexpr void cover(Sink&                    sink,
                         std::span<const literal> lits)
    {
      for (const literal l : lits) {
        while (sink.num_vars() <= l.var()) {
          (void)sink.new_var();
        }
      }
    }
  } // namespace detail

  /*!
   * \brief Adds "at least one of `lits`": one clause (the empty clause when `lits` is empty).
   * \param sink The formula or solver.
   * \param lits The literals.
   */
  template <clause_sink Sink>
  constexpr void at_least_one(Sink&                    sink,
                              std::span<const literal> lits)
  {
    sink.add_clause(lits);
  }

  /*!
   * \brief Adds "at most one of `lits`".
   * \param sink     The formula or solver.
   * \param lits     The literals.
   * \param encoding The encoding.
   */
  template <clause_sink Sink>
  constexpr void at_most_one(Sink&                    sink,
                             std::span<const literal> lits,
                             amo_encoding             encoding = amo_encoding::automatic)
  {
    detail::cover(sink, lits);
    const std::size_t n {lits.size()};
    if (n < 2) {
      return;
    }
    if (encoding == amo_encoding::pairwise || (encoding == amo_encoding::automatic && n <= 6)) {
      for (std::size_t i {0}; i < n; ++i) {
        for (std::size_t j {i + 1}; j < n; ++j) {
          detail::emit(sink, {~lits[i], ~lits[j]});
        }
      }
      return;
    }
    // s_i: "one of lits[0..i] is true".
    literal previous {literal::positive(sink.new_var())};
    detail::emit(sink, {~lits[0], previous});
    for (std::size_t i {1}; i + 1 < n; ++i) {
      const literal current {literal::positive(sink.new_var())};
      detail::emit(sink, {~lits[i], current});
      detail::emit(sink, {~previous, current});
      detail::emit(sink, {~lits[i], ~previous});
      previous = current;
    }
    detail::emit(sink, {~lits[n - 1], ~previous});
  }

  /*!
   * \brief Adds "exactly one of `lits`": at least one, and at most one under `encoding`.
   * \param sink     The formula or solver.
   * \param lits     The literals.
   * \param encoding The encoding of the "at most one" half.
   */
  template <clause_sink Sink>
  constexpr void exactly_one(Sink&                    sink,
                             std::span<const literal> lits,
                             amo_encoding             encoding = amo_encoding::automatic)
  {
    at_least_one(sink, lits);
    at_most_one(sink, lits, encoding);
  }

  /*!
   * \brief Adds "at most `k` of `lits`", with Sinz's sequential counter: `(n - 1) k` auxiliary variables and about
   *        `2nk` clauses. `k = 0` adds the negation of every literal; `k ≥ n` adds nothing.
   * \param sink The formula or solver.
   * \param lits The literals.
   * \param k    The bound.
   */
  template <clause_sink Sink>
  constexpr void at_most_k(Sink&                    sink,
                           std::span<const literal> lits,
                           std::size_t              k)
  {
    detail::cover(sink, lits);
    const std::size_t n {lits.size()};
    if (k >= n) {
      return;
    }
    if (k == 0) {
      for (const literal l : lits) {
        detail::emit(sink, {~l});
      }
      return;
    }
    // counter[j] (for the prefix lits[0..i]): "at least j + 1 of the prefix are true".
    std::vector<literal> counter;
    for (std::size_t j {0}; j < k; ++j) {
      counter.push_back(literal::positive(sink.new_var()));
    }
    detail::emit(sink, {~lits[0], counter[0]});
    for (std::size_t j {1}; j < k; ++j) {
      detail::emit(sink, {~counter[j]});
    }
    for (std::size_t i {1}; i + 1 < n; ++i) {
      std::vector<literal> next;
      for (std::size_t j {0}; j < k; ++j) {
        next.push_back(literal::positive(sink.new_var()));
      }
      detail::emit(sink, {~lits[i], next[0]});
      detail::emit(sink, {~counter[0], next[0]});
      for (std::size_t j {1}; j < k; ++j) {
        detail::emit(sink, {~lits[i], ~counter[j - 1], next[j]});
        detail::emit(sink, {~counter[j], next[j]});
      }
      detail::emit(sink, {~lits[i], ~counter[k - 1]});
      counter = std::move(next);
    }
    detail::emit(sink, {~lits[n - 1], ~counter[k - 1]});
  }

  /*!
   * \brief Adds "at least `k` of `lits`": at most `n - k` of their negations. `k = 0` adds nothing; `k > n` adds the
   *        empty clause.
   * \param sink The formula or solver.
   * \param lits The literals.
   * \param k    The bound.
   */
  template <clause_sink Sink>
  constexpr void at_least_k(Sink&                    sink,
                            std::span<const literal> lits,
                            std::size_t              k)
  {
    if (k > lits.size()) {
      detail::cover(sink, lits);
      sink.add_clause(std::span<const literal> {});
      return;
    }
    std::vector<literal> negated;
    for (const literal l : lits) {
      negated.push_back(~l);
    }
    at_most_k(sink, negated, lits.size() - k);
  }

  /*!
   * \brief Adds "exactly `k` of `lits`": at most `k` and at least `k`.
   * \param sink The formula or solver.
   * \param lits The literals.
   * \param k    The count.
   */
  template <clause_sink Sink>
  constexpr void exactly_k(Sink&                    sink,
                           std::span<const literal> lits,
                           std::size_t              k)
  {
    at_most_k(sink, lits, k);
    at_least_k(sink, lits, k);
  }
} // namespace logical::sat

#endif // LOGICAL_SAT_ENCODINGS_HPP

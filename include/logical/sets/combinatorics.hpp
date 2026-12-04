/*!
 * \file combinatorics.hpp
 * \brief Counting and enumerating the classic combinatorial families over a universe `{0, …, n-1}`: binomial
 *        coefficients, factorials, Stirling numbers of the second kind and Bell numbers; the power set (in binary or
 *        Gray-code order), the k-subsets, the permutations, the set partitions and the Cartesian products.
 *
 *        Its one key idea: an enumerator is a value holding the current object and advancing to the next with
 *        `next()`, so a loop drives it without callbacks, at compile time as at run time:
 *        \code
 *        for (logical::sets::combination_enumerator e {5, 2}; !e.done(); e.next()) { use(e.current()); }
 *        \endcode
 *        The counts are exact `std::uint64_t` values; a count past its range throws `std::overflow_error` instead of
 *        wrapping.
 */
#ifndef LOGICAL_SETS_COMBINATORICS_HPP
#define LOGICAL_SETS_COMBINATORICS_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

#include "finite_set.hpp"

namespace logical::sets {

  namespace detail {

    //! \brief `a + b`, or `std::overflow_error` naming `what` when it exceeds `std::uint64_t`.
    [[nodiscard]] constexpr std::uint64_t checked_add(std::uint64_t a,
                                                      std::uint64_t b,
                                                      const char  * what)
    {
      if (a > std::numeric_limits<std::uint64_t>::max() - b) {
        throw std::overflow_error(what);
      }
      return a + b;
    }

    //! \brief `a * b`, or `std::overflow_error` naming `what` when it exceeds `std::uint64_t`.
    [[nodiscard]] constexpr std::uint64_t checked_mul(std::uint64_t a,
                                                      std::uint64_t b,
                                                      const char  * what)
    {
      if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) {
        throw std::overflow_error(what);
      }
      return a * b;
    }

    //! \brief Throws `std::out_of_range` naming `what` when an enumerator past its end is read.
    constexpr void check_not_done(bool        done,
                                  const char* what)
    {
      if (done) {
        throw std::out_of_range(what);
      }
    }

    //! \brief Throws `std::length_error` naming `what` when `n` exceeds `max_universe`.
    constexpr void check_universe(std::size_t n,
                                  const char* what)
    {
      if (n > max_universe) {
        throw std::length_error(what);
      }
    }
  } // namespace detail

  // ---------------------------------------------------------------------------------------------------------------
  // Counting
  // ---------------------------------------------------------------------------------------------------------------

  /*!
   * \brief The binomial coefficient C(n, k): the number of k-element subsets of an n-element set; 0 when `k > n`.
   * \param n The size of the set.
   * \param k The size of the subsets.
   * \return C(n, k).
   * \throws std::overflow_error If C(n, k) exceeds `std::uint64_t`.
   */
  [[nodiscard]] constexpr std::uint64_t binomial(std::uint64_t n,
                                                 std::uint64_t k)
  {
    if (k > n) {
      return 0;
    }
    k = std::min(k, n - k);
    std::uint64_t result {1};
    for (std::uint64_t i {1}; i <= k; ++i) {
      // result * (n - k + i) is divisible by i; dividing the gcd out first keeps every step exact.
      const std::uint64_t g      {std::gcd(result, i)};
      result /= g;
      const std::uint64_t factor {(n - k + i) / (i / g)};
      result = detail::checked_mul(result, factor, "logical::sets::binomial: result exceeds 64 bits");
    }
    return result;
  }

  /*!
   * \brief n!: the number of permutations of an n-element set.
   * \param n The size of the set.
   * \return n!.
   * \throws std::overflow_error If n! exceeds `std::uint64_t` (n > 20).
   */
  [[nodiscard]] constexpr std::uint64_t factorial(std::uint64_t n)
  {
    std::uint64_t result {1};
    for (std::uint64_t i {2}; i <= n; ++i) {
      result = detail::checked_mul(result, i, "logical::sets::factorial: result exceeds 64 bits");
    }
    return result;
  }

  /*!
   * \brief The Stirling number of the second kind S(n, k): the number of partitions of an n-element set into exactly
   *        k nonempty blocks. S(0, 0) = 1; S(n, k) = 0 when `k > n` or when `k = 0 < n`.
   *
   *        Computed by the recurrence S(m, j) = j S(m-1, j) + S(m-1, j-1) over the strip of the triangle that reaches
   *        (n, k), in O(n min(k, n-k)) steps and O(min(k, n-k)) memory. Every number of that strip is at most S(n, k),
   *        so an overflow on the way is an overflow of the result.
   * \param n The size of the set.
   * \param k The number of blocks.
   * \return S(n, k).
   * \throws std::overflow_error If S(n, k) exceeds `std::uint64_t`.
   */
  [[nodiscard]] constexpr std::uint64_t stirling2(std::uint64_t n,
                                                  std::uint64_t k)
  {
    constexpr const char* overflow {"logical::sets::stirling2: result exceeds 64 bits"};
    if (k > n) {
      return 0;
    }
    if (k == n) {
      return 1;
    }
    if (k == 0) {
      return 0;
    }
    if (k == 1) {
      return 1;
    }
    // From here 2 <= k < n. S(n, k) >= k^(n-k) >= 2^(n-k), and S(n, k) >= C(n, 2) for k < n: past either bound the
    // result cannot fit, which is said before the tables below are sized or the rows walked.
    if (n - k >= 64 || n > (std::uint64_t {1} << 33U)) {
      throw std::overflow_error(overflow);
    }
    if (k <= n - k) {
      // s[j] holds S(m, j) for j in [max(1, k + m - n), min(m, k)]; s[0] holds S(m, 0) while it is still read.
      std::vector<std::uint64_t> s(static_cast<std::size_t>(k) + 1, 0);
      s[0] = 1;
      for (std::uint64_t m {1}; m <= n; ++m) {
        const std::uint64_t low {k + m > n ? k + m - n : 0};
        for (std::uint64_t j {std::min(m, k)}; j >= std::max(low, std::uint64_t {1}); --j) {
          const auto at {static_cast<std::size_t>(j)};
          s[at] = detail::checked_add(detail::checked_mul(j, s[at], overflow), s[at - 1], overflow);
        }
        s[0] = 0;
      }
      return s[static_cast<std::size_t>(k)];
    }
    // t[d] holds S(m, m - d) for d in [max(1, m - k), min(m, n - k)]: S(m, j) = (m - d) S(m-1, j) + S(m-1, j-1),
    // that is t[d] = (m - d) t[d-1] + t[d] with the old row on the right.
    const std::uint64_t        excess {n - k};
    std::vector<std::uint64_t> t(static_cast<std::size_t>(excess) + 1, 0);
    t[0] = 1;
    for (std::uint64_t m {1}; m <= n; ++m) {
      const std::uint64_t low {m > k ? m - k : 0};
      for (std::uint64_t d {std::min(m, excess)}; d >= std::max(low, std::uint64_t {1}); --d) {
        const auto at {static_cast<std::size_t>(d)};
        t[at] = detail::checked_add(detail::checked_mul(m - d, t[at - 1], overflow), t[at], overflow);
      }
    }
    return t[static_cast<std::size_t>(excess)];
  }

  /*!
   * \brief The Bell number B(n): the number of partitions of an n-element set. B(0) = 1.
   *
   *        Computed by the Bell triangle, whose entries up to B(n) never exceed it.
   * \param n The size of the set.
   * \return B(n).
   * \throws std::overflow_error If B(n) exceeds `std::uint64_t` (n > 25).
   */
  [[nodiscard]] constexpr std::uint64_t bell(std::uint64_t n)
  {
    if (n == 0) {
      return 1;
    }
    std::vector<std::uint64_t> row {1};
    for (std::uint64_t m {1}; m < n; ++m) {
      std::vector<std::uint64_t> next;
      next.reserve(row.size() + 1);
      next.push_back(row.back());
      for (const std::uint64_t above : row) {
        next.push_back(detail::checked_add(next.back(), above, "logical::sets::bell: result exceeds 64 bits"));
      }
      row = std::move(next);
    }
    return row.back();
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Enumerators
  // ---------------------------------------------------------------------------------------------------------------

  //! \brief The order in which `power_set_enumerator` lists the subsets.
  enum class subset_order : std::uint8_t {
    binary, //!< The k-th subset has element i when bit i of k is set: {}, {0}, {1}, {0,1}, {2}, …
    gray,   //!< The reflected binary Gray code: consecutive subsets differ by exactly one element.
  };

  /*!
   * \brief Enumerates the 2^n subsets of `{0, …, n-1}` as `finite_set`s, starting from the empty set.
   */
  class power_set_enumerator
  {
  public:

    /*!
     * \brief Positions the enumerator on the empty set.
     * \param n     The size of the universe.
     * \param order The order of the subsets.
     * \throws std::length_error If `n > 63` (2^n would not fit a 64-bit rank).
     */
    constexpr explicit power_set_enumerator(std::size_t  n,
                                            subset_order order = subset_order::binary)
      : current_ {checked_size(n)}, order_ {order}
    {}

    //! \brief Whether every subset has been visited.
    [[nodiscard]] constexpr bool done() const noexcept
    {
      return done_;
    }

    /*!
     * \brief The current subset.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr const finite_set& current() const
    {
      detail::check_not_done(done_, "logical::sets::power_set_enumerator: past the end");
      return current_;
    }

    //! \brief The position of the current subset in the enumeration, from 0.
    [[nodiscard]] constexpr std::uint64_t rank() const noexcept
    {
      return rank_;
    }

    //! \brief Moves to the next subset. \return Whether there is one (`!done()`).
    constexpr bool next()
    {
      if (done_) {
        return false;
      }
      ++rank_;
      if (rank_ == (std::uint64_t {1} << current_.universe_size())) {
        done_ = true;
        return false;
      }
      if (order_ == subset_order::gray) {
        // Gray(r) differs from Gray(r-1) in the bit of r's lowest set bit.
        const auto flip {static_cast<element>(std::countr_zero(rank_))};
        if (!current_.erase(flip)) {
          current_.insert(flip);
        }
      }
      else {
        // Binary increment: clear the trailing members, add the first non-member.
        element i {0};
        while (current_.erase(i)) {
          ++i;
        }
        current_.insert(i);
      }
      return true;
    }

  private:

    [[nodiscard]] static constexpr std::size_t checked_size(std::size_t n)
    {
      if (n > 63) {
        throw std::length_error("logical::sets::power_set_enumerator: universe larger than 63");
      }
      return n;
    }

    finite_set    current_;
    std::uint64_t rank_ {0};
    subset_order  order_;
    bool          done_ {false};
  };

  /*!
   * \brief Enumerates the k-element subsets of `{0, …, n-1}` in lexicographic order, each as its ascending elements:
   *        for n = 4, k = 2: {0,1}, {0,2}, {0,3}, {1,2}, {1,3}, {2,3}. There are C(n, k) of them; none when `k > n`,
   *        and one, empty, when `k = 0`.
   */
  class combination_enumerator
  {
  public:

    /*!
     * \brief Positions the enumerator on the first combination, {0, …, k-1}.
     * \param n The size of the universe.
     * \param k The size of the subsets.
     * \throws std::length_error If `n` exceeds `max_universe`.
     */
    constexpr combination_enumerator(std::size_t n,
                                     std::size_t k) : n_ {n}, done_ {k > n}
    {
      detail::check_universe(n, "logical::sets::combination_enumerator: universe too large");
      if (!done_) {
        current_.resize(k);
        std::iota(current_.begin(), current_.end(), element {0});
      }
    }

    //! \brief Whether every combination has been visited.
    [[nodiscard]] constexpr bool done() const noexcept
    {
      return done_;
    }

    /*!
     * \brief The current combination, ascending.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr const std::vector<element>& current() const
    {
      detail::check_not_done(done_, "logical::sets::combination_enumerator: past the end");
      return current_;
    }

    //! \brief Moves to the next combination. \return Whether there is one (`!done()`).
    constexpr bool next()
    {
      if (done_) {
        return false;
      }
      const std::size_t k {current_.size()};
      // The rightmost position that can still grow: current_[i] < n - k + i.
      std::size_t i       {k};
      while (i > 0 && current_[i - 1] == n_ - k + i - 1) {
        --i;
      }
      if (i == 0) {
        done_ = true;
        return false;
      }
      ++current_[i - 1];
      for (std::size_t j {i}; j < k; ++j) {
        current_[j] = current_[j - 1] + 1;
      }
      return true;
    }

  private:

    std::vector<element> current_;
    std::size_t          n_;
    bool                 done_;
  };

  /*!
   * \brief Enumerates the n! permutations of `{0, …, n-1}` in lexicographic order, from the identity, each as the
   *        sequence of its images; one, empty, when `n = 0`.
   */
  class permutation_enumerator
  {
  public:

    /*!
     * \brief Positions the enumerator on the identity.
     * \param n The size of the universe.
     * \throws std::length_error If `n` exceeds `max_universe`.
     */
    constexpr explicit permutation_enumerator(std::size_t n)
    {
      detail::check_universe(n, "logical::sets::permutation_enumerator: universe too large");
      current_.resize(n);
      std::iota(current_.begin(), current_.end(), element {0});
    }

    //! \brief Whether every permutation has been visited.
    [[nodiscard]] constexpr bool done() const noexcept
    {
      return done_;
    }

    /*!
     * \brief The current permutation: `current()[i]` is the image of `i`.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr const std::vector<element>& current() const
    {
      detail::check_not_done(done_, "logical::sets::permutation_enumerator: past the end");
      return current_;
    }

    //! \brief Moves to the next permutation. \return Whether there is one (`!done()`).
    constexpr bool next()
    {
      if (done_) {
        return false;
      }
      done_ = !std::ranges::next_permutation(current_).found;
      return !done_;
    }

  private:

    std::vector<element> current_;
    bool                 done_ {false};
  };

  /*!
   * \brief Enumerates the B(n) partitions of `{0, …, n-1}` as restricted growth strings, in lexicographic order.
   *
   *        A restricted growth string gives each element the index of its block, blocks numbered in the order of
   *        their smallest elements: `a[0] = 0` and `a[i] <= 1 + max(a[0..i-1])`. For n = 3: 000, 001, 010, 011, 012,
   *        that is {012}, {01}{2}, {02}{1}, {0}{12}, {0}{1}{2}. One partition, with no block, when `n = 0`.
   */
  class partition_enumerator
  {
  public:

    /*!
     * \brief Positions the enumerator on the partition with a single block.
     * \param n The size of the universe.
     * \throws std::length_error If `n` exceeds `max_universe`.
     */
    constexpr explicit partition_enumerator(std::size_t n)
    {
      detail::check_universe(n, "logical::sets::partition_enumerator: universe too large");
      labels_.assign(n, 0);
      prefix_max_.assign(n, 0);
    }

    //! \brief Whether every partition has been visited.
    [[nodiscard]] constexpr bool done() const noexcept
    {
      return done_;
    }

    /*!
     * \brief The current partition as its restricted growth string: `current()[i]` is the block of element `i`.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr const std::vector<element>& current() const
    {
      detail::check_not_done(done_, "logical::sets::partition_enumerator: past the end");
      return labels_;
    }

    /*!
     * \brief The number of blocks of the current partition.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr std::size_t block_count() const
    {
      detail::check_not_done(done_, "logical::sets::partition_enumerator: past the end");
      return labels_.empty() ? 0 : std::size_t {prefix_max_.back()} + 1;
    }

    /*!
     * \brief The blocks of the current partition, each ascending, ordered by their smallest elements.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr std::vector<std::vector<element>> blocks() const
    {
      std::vector<std::vector<element>> out(block_count());
      for (std::size_t i {0}; i < labels_.size(); ++i) {
        out[labels_[i]].push_back(static_cast<element>(i));
      }
      return out;
    }

    //! \brief Moves to the next partition. \return Whether there is one (`!done()`).
    constexpr bool next()
    {
      if (done_) {
        return false;
      }
      // The rightmost label that can grow without breaking the restriction: a[i] <= max(a[0..i-1]).
      std::size_t i {labels_.size()};
      while (i > 1 && labels_[i - 1] > prefix_max_[i - 2]) {
        --i;
      }
      if (i <= 1) {
        done_ = true;
        return false;
      }
      const std::size_t at {i - 1};
      ++labels_[at];
      prefix_max_[at] = std::max(prefix_max_[at - 1], labels_[at]);
      for (std::size_t j {at + 1}; j < labels_.size(); ++j) {
        labels_[j]     = 0;
        prefix_max_[j] = prefix_max_[at];
      }
      return true;
    }

  private:

    std::vector<element> labels_;
    std::vector<element> prefix_max_;
    bool                 done_ {false};
  };

  /*!
   * \brief Enumerates the Cartesian product `{0..e0-1} × {0..e1-1} × …` in lexicographic order (the last coordinate
   *        varies fastest, as Python's `itertools.product`). No tuple when an extent is 0; one, empty, when there
   *        are no extents.
   */
  class product_enumerator
  {
  public:

    /*!
     * \brief Positions the enumerator on the tuple of zeros.
     * \param extents The size of each factor.
     * \throws std::length_error If an extent exceeds `max_universe`.
     */
    constexpr explicit product_enumerator(std::vector<std::size_t> extents) : extents_ {std::move(extents)}
    {
      for (const std::size_t e : extents_) {
        detail::check_universe(e, "logical::sets::product_enumerator: factor too large");
        done_ = done_ || e == 0;
      }
      current_.assign(extents_.size(), 0);
    }

    //! \brief Whether every tuple has been visited.
    [[nodiscard]] constexpr bool done() const noexcept
    {
      return done_;
    }

    /*!
     * \brief The current tuple.
     * \throws std::out_of_range If the enumerator is done.
     */
    [[nodiscard]] constexpr const std::vector<element>& current() const
    {
      detail::check_not_done(done_, "logical::sets::product_enumerator: past the end");
      return current_;
    }

    //! \brief Moves to the next tuple. \return Whether there is one (`!done()`).
    constexpr bool next()
    {
      if (done_) {
        return false;
      }
      std::size_t i {current_.size()};
      while (i > 0) {
        --i;
        if (++current_[i] < extents_[i]) {
          return true;
        }
        current_[i] = 0;
      }
      done_ = true;
      return false;
    }

  private:

    std::vector<std::size_t> extents_;
    std::vector<element>     current_;
    bool                     done_ {false};
  };
} // namespace logical::sets

#endif // LOGICAL_SETS_COMBINATORICS_HPP

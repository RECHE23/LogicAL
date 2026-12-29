/*!
 * \file finite_set.hpp
 * \brief A finite set of elements drawn from a universe `{0, …, n-1}`: membership, the Boolean algebra of subsets,
 *        comparison, and ascending iteration.
 *
 *        Its one key idea: a set is its characteristic vector, a `logical::dynamic_bitset` as long as the universe, so
 *        union, intersection, difference and complement are word-wide operations and the universe travels with the set:
 *        two sets combine only when they share it.
 */
#ifndef LOGICAL_SETS_FINITE_SET_HPP
#define LOGICAL_SETS_FINITE_SET_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../core/bitset.hpp"
#include "../core/error.hpp"

namespace logical::sets {

  //! \brief An element of a universe `{0, …, n-1}`.
  using element = std::uint32_t;

  //! \brief The largest universe a set, a relation or a function accepts: every element must fit in `element`.
  inline constexpr std::size_t max_universe {std::numeric_limits<element>::max()};

  /*!
   * \brief A subset of the universe `{0, …, universe_size()-1}`.
   *
   *        Binary operations and comparisons of inclusion require both operands to share the universe; they throw
   *        `std::invalid_argument` otherwise. Equality holds when the universes and the elements are equal; the order
   *        (`<=>`) compares the ascending sequences of elements lexicographically, then the universe sizes, so that it
   *        is a strong order consistent with equality.
   */
  class finite_set
  {
  public:

    /*!
     * \brief A forward iterator over the elements of a set in ascending order. It reads the set it was taken from,
     *        which must outlive it and stay unmodified while it is in use.
     */
    class const_iterator
    {
    public:

      using iterator_category = std::forward_iterator_tag; //!< A forward iterator.
      using iterator_concept  = std::forward_iterator_tag; //!< A forward iterator.
      using value_type        = element;                   //!< The elements.
      using difference_type   = std::ptrdiff_t;            //!< A distance between two positions.
      using pointer           = void;                      //!< None: the elements are computed, not stored.
      using reference         = element;                   //!< An element, by value.

      //! \brief A singular iterator, equal only to another singular or past-the-end iterator.
      constexpr const_iterator() = default;

      //! \brief The element designated; the iterator must not be past the end.
      [[nodiscard]] constexpr element operator*() const noexcept
      {
        return static_cast<element>(position_);
      }

      //! \brief Moves to the next larger element, or past the end.
      constexpr const_iterator& operator++() noexcept
      {
        position_ = bits_->find_next(position_);
        return *this;
      }

      //! \brief Moves to the next larger element and returns the iterator as it was.
      constexpr const_iterator operator++(int) noexcept
      {
        const_iterator before {*this};
        ++*this;
        return before;
      }

      //! \brief Whether both designate the same position (past-the-end iterators are all equal).
      [[nodiscard]] friend constexpr bool operator==(const const_iterator& a,
                                                     const const_iterator& b) noexcept
      {
        return a.position_ == b.position_;
      }

    private:

      friend class finite_set;

      constexpr const_iterator(const dynamic_bitset* bits,
                               std::size_t           position) noexcept
        : bits_ {bits}, position_ {position}
      {}

      const dynamic_bitset* bits_     {nullptr};
      std::size_t           position_ {dynamic_bitset::npos};
    };

    using value_type = element;        //!< The elements.
    using iterator   = const_iterator; //!< Iteration never modifies a set.

    //! \brief The empty set over the empty universe.
    constexpr finite_set() = default;

    /*!
     * \brief The empty set over `{0, …, universe-1}`.
     * \param universe The size of the universe.
     * \throws std::length_error If `universe` exceeds `max_universe`.
     */
    constexpr explicit finite_set(std::size_t universe) : bits_ {checked_universe(universe)}
    {}

    /*!
     * \brief The set of `elements` over `{0, …, universe-1}`; repetitions are ignored.
     * \param universe The size of the universe.
     * \param elements The members, in any order.
     * \throws std::length_error If `universe` exceeds `max_universe`.
     * \throws std::out_of_range If an element is not below `universe`.
     */
    constexpr finite_set(std::size_t                 universe,
                         const std::vector<element>& elements) : finite_set(universe)
    {
      for (const element x : elements) {
        insert(x);
      }
    }

    /*!
     * \brief The set whose characteristic vector is `bits`, over a universe of `bits.size()` elements.
     * \param bits Bit `i` set when `i` is a member.
     * \throws std::length_error If `bits.size()` exceeds `max_universe`.
     */
    constexpr explicit finite_set(dynamic_bitset bits) : bits_ {std::move(bits)}
    {
      (void)checked_universe_size(bits_.size());
    }

    /*!
     * \brief The whole universe `{0, …, universe-1}`.
     * \param universe The size of the universe.
     * \return The set of every element of the universe.
     * \throws std::length_error If `universe` exceeds `max_universe`.
     */
    [[nodiscard]] static constexpr finite_set full(std::size_t universe)
    {
      finite_set s {universe};
      s.bits_.set_all();
      return s;
    }

    //! \brief The size of the universe.
    [[nodiscard]] constexpr std::size_t universe_size() const noexcept
    {
      return bits_.size();
    }

    //! \brief The cardinality: the number of members.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      return bits_.count();
    }

    //! \brief Whether the set has no member.
    [[nodiscard]] constexpr bool empty() const noexcept
    {
      return bits_.none();
    }

    //! \brief Whether `x` is a member; an element outside the universe is not.
    [[nodiscard]] constexpr bool contains(element x) const noexcept
    {
      // Read the word directly: dynamic_bitset::test checks its index and may throw, which noexcept forbids.
      return x < bits_.size()
             && ((bits_.words()[x / dynamic_bitset::word_bits] >> (x % dynamic_bitset::word_bits)) & 1U) != 0;
    }

    /*!
     * \brief Adds `x`.
     * \param x The element to add.
     * \return Whether `x` was absent before.
     * \throws std::out_of_range If `x` is outside the universe.
     */
    constexpr bool insert(element x)
    {
      check_element(x);
      const bool was_absent {!bits_.test(x)};
      bits_.set(x);
      return was_absent;
    }

    /*!
     * \brief Removes `x`.
     * \param x The element to remove.
     * \return Whether `x` was present before.
     * \throws std::out_of_range If `x` is outside the universe.
     */
    constexpr bool erase(element x)
    {
      check_element(x);
      const bool was_present {bits_.test(x)};
      bits_.reset(x);
      return was_present;
    }

    //! \brief Removes every member; the universe stays.
    constexpr void clear() noexcept
    {
      bits_.reset_all();
    }

    //! \brief The characteristic vector: bit `i` is set when `i` is a member.
    [[nodiscard]] constexpr const dynamic_bitset& bits() const noexcept
    {
      return bits_;
    }

    //! \brief The members in ascending order.
    [[nodiscard]] constexpr std::vector<element> elements() const
    {
      std::vector<element> out;
      out.reserve(size());
      for (const element x : *this) {
        out.push_back(x);
      }
      return out;
    }

    //! \brief An iterator to the smallest member.
    [[nodiscard]] constexpr const_iterator begin() const noexcept
    {
      return {&bits_, bits_.find_first()};
    }

    //! \brief The past-the-end iterator.
    [[nodiscard]] constexpr const_iterator end() const noexcept
    {
      return {&bits_, dynamic_bitset::npos};
    }

    /*!
     * \brief Whether every member of this set is a member of `other`.
     * \throws std::invalid_argument If the universes differ.
     */
    [[nodiscard]] constexpr bool is_subset_of(const finite_set& other) const
    {
      check_same_universe(other);
      return bits_.is_subset_of(other.bits_);
    }

    /*!
     * \brief Whether this set is a subset of `other` and differs from it.
     * \throws std::invalid_argument If the universes differ.
     */
    [[nodiscard]] constexpr bool is_proper_subset_of(const finite_set& other) const
    {
      return is_subset_of(other) && bits_ != other.bits_;
    }

    /*!
     * \brief Whether the two sets share no member.
     * \throws std::invalid_argument If the universes differ.
     */
    [[nodiscard]] constexpr bool is_disjoint_from(const finite_set& other) const
    {
      check_same_universe(other);
      return !bits_.intersects(other.bits_);
    }

    //! \brief The complement within the universe.
    [[nodiscard]] constexpr finite_set complement() const
    {
      return finite_set {~bits_};
    }

    /*!
     * \brief Union in place.
     * \throws std::invalid_argument If the universes differ.
     */
    constexpr finite_set& operator|=(const finite_set& other)
    {
      check_same_universe(other);
      bits_ |= other.bits_;
      return *this;
    }

    /*!
     * \brief Intersection in place.
     * \throws std::invalid_argument If the universes differ.
     */
    constexpr finite_set& operator&=(const finite_set& other)
    {
      check_same_universe(other);
      bits_ &= other.bits_;
      return *this;
    }

    /*!
     * \brief Difference in place: removes every member of `other`.
     * \throws std::invalid_argument If the universes differ.
     */
    constexpr finite_set& operator-=(const finite_set& other)
    {
      check_same_universe(other);
      bits_.subtract(other.bits_);
      return *this;
    }

    /*!
     * \brief Symmetric difference in place.
     * \throws std::invalid_argument If the universes differ.
     */
    constexpr finite_set& operator^=(const finite_set& other)
    {
      check_same_universe(other);
      bits_ ^= other.bits_;
      return *this;
    }

    //! \brief The union. \throws std::invalid_argument If the universes differ.
    [[nodiscard]] friend constexpr finite_set operator|(finite_set        a,
                                                        const finite_set& b)
    {
      return a |= b;
    }

    //! \brief The intersection. \throws std::invalid_argument If the universes differ.
    [[nodiscard]] friend constexpr finite_set operator&(finite_set        a,
                                                        const finite_set& b)
    {
      return a &= b;
    }

    //! \brief The difference `a \ b`. \throws std::invalid_argument If the universes differ.
    [[nodiscard]] friend constexpr finite_set operator-(finite_set        a,
                                                        const finite_set& b)
    {
      return a -= b;
    }

    //! \brief The symmetric difference. \throws std::invalid_argument If the universes differ.
    [[nodiscard]] friend constexpr finite_set operator^(finite_set        a,
                                                        const finite_set& b)
    {
      return a ^= b;
    }

    //! \brief The complement within the universe.
    [[nodiscard]] friend constexpr finite_set operator~(const finite_set& a)
    {
      return a.complement();
    }

    //! \brief Whether the universes and the members are equal.
    [[nodiscard]] friend constexpr bool operator==(const finite_set& a,
                                                   const finite_set& b) noexcept
    {
      return a.bits_ == b.bits_;
    }

    //! \brief The lexicographic order of the ascending member sequences, then of the universe sizes.
    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(const finite_set& a,
                                                                    const finite_set& b) noexcept
    {
      std::size_t x {a.bits_.find_first()};
      std::size_t y {b.bits_.find_first()};
      while (x != dynamic_bitset::npos && y != dynamic_bitset::npos) {
        if (x != y) {
          return x <=> y;
        }
        x = a.bits_.find_next(x);
        y = b.bits_.find_next(y);
      }
      if (x != y) {
        return x == dynamic_bitset::npos ? std::strong_ordering::less : std::strong_ordering::greater;
      }
      return a.universe_size() <=> b.universe_size();
    }

  private:

    [[nodiscard]] static constexpr std::size_t checked_universe_size(std::size_t universe)
    {
      if (universe > max_universe) {
        throw size_error("logical::sets::finite_set: universe too large");
      }
      return universe;
    }

    [[nodiscard]] static constexpr dynamic_bitset checked_universe(std::size_t universe)
    {
      return dynamic_bitset(checked_universe_size(universe));
    }

    constexpr void check_element(element x) const
    {
      if (x >= bits_.size()) {
        throw index_error("logical::sets::finite_set: element outside the universe");
      }
    }

    constexpr void check_same_universe(const finite_set& other) const
    {
      if (other.universe_size() != universe_size()) {
        throw argument_error("logical::sets::finite_set: operands over different universes");
      }
    }

    dynamic_bitset bits_;
  };
} // namespace logical::sets

#endif // LOGICAL_SETS_FINITE_SET_HPP

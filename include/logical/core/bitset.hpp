/*!
 * \file bitset.hpp
 * \brief A bitset whose size is chosen at run time, usable in constant evaluation: the representation of a finite
 *        set over a universe `{0, …, n-1}` shared by the set, relation, graph and constraint layers.
 *
 *        Its one key idea: the words live in a `std::vector`, which C++20 allows in a constant expression as long as
 *        the allocation does not outlive it, so one implementation serves the compiler and the program. The bits past
 *        `size()` in the last word are always zero, so equality, counting and iteration never look at them.
 */
#ifndef LOGICAL_CORE_BITSET_HPP
#define LOGICAL_CORE_BITSET_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "error.hpp"

namespace logical {

  /*!
   * \brief A fixed-size sequence of bits, its size given at construction. Every operation is `constexpr`.
   *
   *        Binary operations require both operands to have the same size; they throw `std::invalid_argument`
   *        otherwise (a compile error when evaluated by the compiler).
   */
  class dynamic_bitset
  {
  public:

    using word                                      = std::uint64_t;
    static constexpr std::size_t        word_bits   = 64;
    //! \brief What `find_first` and `find_next` return when there is no further set bit.
    static constexpr std::size_t        npos        = static_cast<std::size_t>(-1);

    //! \brief An empty bitset, of size zero.
    constexpr dynamic_bitset() = default;

    //! \brief `size` bits, all set to `value`.
    //! \throws std::length_error If `size` is within 64 of `npos`.
    constexpr explicit dynamic_bitset(std::size_t size,
                                      bool        value = false)
      : words_(word_count(size), value ? ~word {0} : word {0}), size_ {size}
    {
      clear_tail();
    }

    //! \brief The number of bits.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      return size_;
    }

    //! \brief Whether bit `i` is set; `i` must be below `size()`.
    [[nodiscard]] constexpr bool test(std::size_t i) const
    {
      check_index(i);
      return ((words_[i / word_bits] >> (i % word_bits)) & word {1}) != 0;
    }

    //! \brief Sets bit `i` to `value`.
    constexpr dynamic_bitset& set(std::size_t i,
                                  bool        value = true)
    {
      check_index(i);
      const word mask {word {1} << (i % word_bits)};
      if (value) {
        words_[i / word_bits] |= mask;
      }
      else {
        words_[i / word_bits] &= ~mask;
      }
      return *this;
    }

    //! \brief Clears bit `i`.
    constexpr dynamic_bitset& reset(std::size_t i)
    {
      return set(i, false);
    }

    //! \brief Sets every bit.
    constexpr dynamic_bitset& set_all() noexcept
    {
      for (word& w : words_) {
        w = ~word {0};
      }
      clear_tail();
      return *this;
    }

    //! \brief Clears every bit.
    constexpr dynamic_bitset& reset_all() noexcept
    {
      for (word& w : words_) {
        w = 0;
      }
      return *this;
    }

    //! \brief Flips every bit (the complement within the universe).
    constexpr dynamic_bitset& flip_all() noexcept
    {
      for (word& w : words_) {
        w = ~w;
      }
      clear_tail();
      return *this;
    }

    //! \brief The number of set bits.
    [[nodiscard]] constexpr std::size_t count() const noexcept
    {
      std::size_t total {0};
      for (const word w : words_) {
        total += static_cast<std::size_t>(std::popcount(w));
      }
      return total;
    }

    //! \brief Whether no bit is set.
    [[nodiscard]] constexpr bool none() const noexcept
    {
      return std::ranges::all_of(words_, [](word w) { return w == 0; });
    }

    //! \brief Whether some bit is set.
    [[nodiscard]] constexpr bool any() const noexcept
    {
      return !none();
    }

    //! \brief The lowest set bit, or `npos`.
    [[nodiscard]] constexpr std::size_t find_first() const noexcept
    {
      return scan_from(0);
    }

    //! \brief The lowest set bit above `i`, or `npos`.
    [[nodiscard]] constexpr std::size_t find_next(std::size_t i) const noexcept
    {
      return (i == npos || i + 1 >= size_) ? npos : scan_from(i + 1);
    }

    //! \brief Whether every bit set here is set in `other`.
    [[nodiscard]] constexpr bool is_subset_of(const dynamic_bitset& other) const
    {
      check_same_size(other);
      for (std::size_t k {0}; k < words_.size(); ++k) {
        if ((words_[k] & ~other.words_[k]) != 0) {
          return false;
        }
      }
      return true;
    }

    //! \brief Whether some bit is set in both.
    [[nodiscard]] constexpr bool intersects(const dynamic_bitset& other) const
    {
      check_same_size(other);
      for (std::size_t k {0}; k < words_.size(); ++k) {
        if ((words_[k] & other.words_[k]) != 0) {
          return true;
        }
      }
      return false;
    }

    //! \brief Keeps here only the bits also set in `other` (the intersection). \throws std::invalid_argument on a size mismatch.
    constexpr dynamic_bitset& operator&=(const dynamic_bitset& other)
    {
      check_same_size(other);
      for (std::size_t k {0}; k < words_.size(); ++k) {
        words_[k] &= other.words_[k];
      }
      return *this;
    }

    //! \brief Sets here every bit set in `other` (the union). \throws std::invalid_argument on a size mismatch.
    constexpr dynamic_bitset& operator|=(const dynamic_bitset& other)
    {
      check_same_size(other);
      for (std::size_t k {0}; k < words_.size(); ++k) {
        words_[k] |= other.words_[k];
      }
      return *this;
    }

    //! \brief Flips here every bit set in `other` (the symmetric difference). \throws std::invalid_argument on a size mismatch.
    constexpr dynamic_bitset& operator^=(const dynamic_bitset& other)
    {
      check_same_size(other);
      for (std::size_t k {0}; k < words_.size(); ++k) {
        words_[k] ^= other.words_[k];
      }
      return *this;
    }

    //! \brief Clears here every bit set in `other` (the set difference).
    constexpr dynamic_bitset& subtract(const dynamic_bitset& other)
    {
      check_same_size(other);
      for (std::size_t k {0}; k < words_.size(); ++k) {
        words_[k] &= ~other.words_[k];
      }
      return *this;
    }

    //! \brief The intersection, the union, the symmetric difference and the complement, as new bitsets.
    [[nodiscard]] friend constexpr dynamic_bitset operator&(dynamic_bitset        a,
                                                            const dynamic_bitset& b)
    {
      return a &= b;
    }

    [[nodiscard]] friend constexpr dynamic_bitset operator|(dynamic_bitset        a,
                                                            const dynamic_bitset& b)
    {
      return a |= b;
    }

    [[nodiscard]] friend constexpr dynamic_bitset operator^(dynamic_bitset        a,
                                                            const dynamic_bitset& b)
    {
      return a ^= b;
    }

    [[nodiscard]] friend constexpr dynamic_bitset operator~(dynamic_bitset a) noexcept
    {
      return a.flip_all();
    }

    //! \brief Whether both have the same size and the same bits.
    [[nodiscard]] friend constexpr bool operator==(const dynamic_bitset& a,
                                                   const dynamic_bitset& b) noexcept
    {
      return a.size_ == b.size_ && a.words_ == b.words_;
    }

    //! \brief The words, lowest bits first; the bits past `size()` are zero.
    [[nodiscard]] constexpr const std::vector<word>& words() const noexcept
    {
      return words_;
    }

  private:

    // The words `size` bits take. A size within a word of `npos`, the sentinel for no bit, is refused: no index of
    // such a bitset could be told from it, and the rounding up would wrap.
    [[nodiscard]] static constexpr std::size_t word_count(std::size_t size)
    {
      if (size > npos - word_bits) {
        throw size_error("logical::dynamic_bitset: size too large");
      }
      return (size + word_bits - 1) / word_bits;
    }

    constexpr void clear_tail() noexcept
    {
      const std::size_t used {size_ % word_bits};
      if (used != 0) { // a nonzero remainder means at least one word
        words_.back() &= (word {1} << used) - 1;
      }
    }

    [[nodiscard]] constexpr std::size_t scan_from(std::size_t i) const noexcept
    {
      if (i >= size_) {
        return npos;
      }
      std::size_t k {i / word_bits};
      word        w {words_[k] & (~word {0} << (i % word_bits))};
      while (true) {
        if (w != 0) {
          return (k * word_bits) + static_cast<std::size_t>(std::countr_zero(w));
        }
        if (++k == words_.size()) {
          return npos;
        }
        w = words_[k];
      }
    }

    constexpr void check_index(std::size_t i) const
    {
      if (i >= size_) {
        throw index_error("logical::dynamic_bitset: index out of range");
      }
    }

    constexpr void check_same_size(const dynamic_bitset& other) const
    {
      if (other.size_ != size_) {
        throw argument_error("logical::dynamic_bitset: operands of different sizes");
      }
    }

    std::vector<word> words_;
    std::size_t       size_ {0};
  };
} // namespace logical

#endif // LOGICAL_CORE_BITSET_HPP

/*!
 * \file domain.hpp
 * \brief The finite domains of a constraint solver and the trail that restores them on backtracking.
 *
 *        Its one key idea: every domain is a run of bits over the interval `[offset, offset + width)` of its initial
 *        values, stored in one array of words shared by all variables, with its minimum, maximum and size cached
 *        beside it. A change overwrites whole words, and the trail keeps each overwritten word with the caches it
 *        replaced, so undoing a branch is a walk back down the trail that writes the old words in place. Propagators
 *        keep their own backtrackable state (the live tuples of a table, for instance) in a second array of words
 *        restored by the same trail.
 */
#ifndef LOGICAL_CSP_DOMAIN_HPP
#define LOGICAL_CSP_DOMAIN_HPP

#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace logical::csp {

  //! \brief The largest magnitude of a value in a domain: every value lies in `[-value_limit, value_limit]`, so that
  //!        the product of two values and the bounds of every linear sum fit in 64 bits.
  inline constexpr std::int64_t value_limit {std::int64_t {1'073'741'824}};   // 2^30

  //! \brief The largest number of values between the bounds of one initial domain (`hi - lo + 1`).
  inline constexpr std::int64_t max_domain_width {std::int64_t {16'777'216}}; // 2^24

  namespace detail {

    //! \brief What a domain operation did.
    enum class change : std::uint8_t
    {
      none,   //!< The domain is unchanged.
      domain, //!< Values were removed; the bounds are unchanged.
      bounds, //!< A bound moved; the domain still holds two values or more.
      fixed,  //!< One value is left.
      failed, //!< No value would be left: the domain is unchanged and the current branch fails.
    };

    //! \brief What a trail entry restores.
    enum class trail_tag : std::uint8_t
    {
      domain_word, //!< One word of a domain, with the variable's cached bounds and size.
      state_word,  //!< One word of a propagator's backtrackable state.
    };

    //! \brief One undo record: a plain value, whatever its tag, so that the trail is one `std::vector`.
    struct trail_entry
    {
      trail_tag     tag   {trail_tag::domain_word}; //!< What to restore.
      std::uint32_t var   {0};                      //!< The variable (a domain word).
      std::uint32_t size  {0};                      //!< Its size before the change (a domain word).
      std::size_t   index {0};                      //!< The word's position in its array.
      std::uint64_t word  {0};                      //!< The word before the change.
      std::int64_t  min   {0};                      //!< The variable's minimum before the change (a domain word).
      std::int64_t  max   {0};                      //!< The variable's maximum before the change (a domain word).
    };

    //! \brief `a / b` rounded toward negative infinity; `b` nonzero.
    [[nodiscard]] constexpr std::int64_t floor_div(std::int64_t a,
                                                   std::int64_t b) noexcept
    {
      const std::int64_t q {a / b};
      return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
    }

    //! \brief `a / b` rounded toward positive infinity; `b` nonzero.
    [[nodiscard]] constexpr std::int64_t ceil_div(std::int64_t a,
                                                  std::int64_t b) noexcept
    {
      const std::int64_t q {a / b};
      return (a % b != 0 && ((a < 0) == (b < 0))) ? q + 1 : q;
    }

    /*!
     * \brief The domains of a set of variables and the trail that restores them.
     *
     *        Values are `std::int64_t`; a domain never grows except by `undo`. An operation that would empty a
     *        domain leaves it unchanged and answers `change::failed`.
     */
    class domain_store
    {
    public:

      static constexpr std::size_t word_bits {64}; //!< Bits per word of a domain.

      /*!
       * \brief Adds a variable whose domain is `[lo, hi]`.
       * \return Its index.
       * \throws std::invalid_argument if `lo > hi`.
       * \throws std::out_of_range     if a bound lies outside `[-value_limit, value_limit]`.
       * \throws std::length_error     if the domain has more than `max_domain_width` values.
       */
      constexpr std::uint32_t add_interval(std::int64_t lo,
                                           std::int64_t hi)
      {
        check_bounds(lo, hi);
        const std::uint32_t x     {allocate(lo, hi)};
        var_dom&            d     {doms_[x]};
        const auto          width {static_cast<std::size_t>(hi - lo) + 1};
        for (std::size_t k {0}; k < width / word_bits; ++k) {
          words_[d.begin + k] = ~std::uint64_t {0};
        }
        if (width % word_bits != 0) {
          words_[d.begin + (width / word_bits)] = (std::uint64_t {1} << (width % word_bits)) - 1;
        }
        d.size = static_cast<std::uint32_t>(width);
        return x;
      }

      /*!
       * \brief Adds a variable whose domain holds exactly \p values (in any order, repetitions allowed).
       * \return Its index.
       * \throws std::invalid_argument if \p values is empty.
       * \throws std::out_of_range     if a value lies outside `[-value_limit, value_limit]`.
       * \throws std::length_error     if the values span more than `max_domain_width` integers.
       */
      constexpr std::uint32_t add_values(const std::vector<std::int64_t>& values)
      {
        if (values.empty()) {
          throw std::invalid_argument("logical::csp: a domain needs at least one value");
        }
        std::int64_t lo {values.front()};
        std::int64_t hi {values.front()};
        for (const std::int64_t v : values) {
          lo = v < lo ? v : lo;
          hi = v > hi ? v : hi;
        }
        check_bounds(lo, hi);
        const std::uint32_t x     {allocate(lo, hi)};
        var_dom&            d     {doms_[x]};
        std::uint32_t       count {0};
        for (const std::int64_t v : values) {
          const auto          bit  {static_cast<std::size_t>(v - lo)};
          std::uint64_t&      w    {words_[d.begin + (bit / word_bits)]};
          const std::uint64_t mask {std::uint64_t {1} << (bit % word_bits)};
          count += (w & mask) == 0 ? 1U : 0U;
          w     |= mask;
        }
        d.size = count;
        return x;
      }

      //! \brief The number of variables.
      [[nodiscard]] constexpr std::size_t var_count() const noexcept
      {
        return doms_.size();
      }

      //! \brief The smallest value of `x`'s domain.
      [[nodiscard]] constexpr std::int64_t min(std::uint32_t x) const noexcept
      {
        return doms_[x].min;
      }

      //! \brief The largest value of `x`'s domain.
      [[nodiscard]] constexpr std::int64_t max(std::uint32_t x) const noexcept
      {
        return doms_[x].max;
      }

      //! \brief The number of values in `x`'s domain.
      [[nodiscard]] constexpr std::uint32_t size(std::uint32_t x) const noexcept
      {
        return doms_[x].size;
      }

      //! \brief Whether `x`'s domain holds one value.
      [[nodiscard]] constexpr bool fixed(std::uint32_t x) const noexcept
      {
        return doms_[x].size == 1;
      }

      //! \brief Whether `v` is in `x`'s domain.
      [[nodiscard]] constexpr bool contains(std::uint32_t x,
                                            std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (v < d.min || v > d.max) {
          return false;
        }
        const auto bit {static_cast<std::size_t>(v - d.offset)};
        return ((words_[d.begin + (bit / word_bits)] >> (bit % word_bits)) & 1U) != 0;
      }

      //! \brief The smallest value of `x`'s domain above `v`, or `max(x) + 1` if there is none.
      [[nodiscard]] constexpr std::int64_t next(std::uint32_t x,
                                                std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (v >= d.max) {
          return d.max + 1;
        }
        if (v < d.min) {
          return d.min;
        }
        return d.offset + static_cast<std::int64_t>(scan_up(d, static_cast<std::size_t>(v - d.offset) + 1));
      }

      //! \brief The largest value of `x`'s domain below `v`, or `min(x) - 1` if there is none.
      [[nodiscard]] constexpr std::int64_t prev(std::uint32_t x,
                                                std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (v <= d.min) {
          return d.min - 1;
        }
        if (v > d.max) {
          return d.max;
        }
        return d.offset + static_cast<std::int64_t>(scan_down(d, static_cast<std::size_t>(v - d.offset) - 1));
      }

      //! \brief The `k`-th smallest value of `x`'s domain, `k` below `size(x)`.
      [[nodiscard]] constexpr std::int64_t nth(std::uint32_t x,
                                               std::uint32_t k) const noexcept
      {
        const var_dom& d {doms_[x]};
        std::size_t    w {d.begin};
        while (true) {
          const auto ones {static_cast<std::uint32_t>(std::popcount(words_[w]))};
          if (k < ones) {
            break;
          }
          k -= ones;
          ++w;
        }
        std::uint64_t word {words_[w]};
        for (; k > 0; --k) {
          word &= word - 1;
        }
        return d.offset + static_cast<std::int64_t>(((w - d.begin) * word_bits) + static_cast<std::size_t>(std::countr_zero(word)));
      }

      //! \brief The values of `x`'s domain, in increasing order.
      [[nodiscard]] constexpr std::vector<std::int64_t> values(std::uint32_t x) const
      {
        std::vector<std::int64_t> out;
        append_values(x, 0, out);
        return out;
      }

      //! \brief Appends to \p out the values of `x`'s domain plus \p shift, in increasing order, a word at a time.
      constexpr void append_values(std::uint32_t              x,
                                   std::int64_t               shift,
                                   std::vector<std::int64_t>& out) const
      {
        const var_dom& d     {doms_[x]};
        const auto     first {static_cast<std::size_t>(d.min - d.offset) / word_bits};
        const auto     last  {static_cast<std::size_t>(d.max - d.offset) / word_bits};
        for (std::size_t w {first}; w <= last; ++w) {
          std::uint64_t      word {words_[d.begin + w]};
          const std::int64_t base {d.offset + shift + static_cast<std::int64_t>(w * word_bits)};
          while (word != 0) {
            out.push_back(base + static_cast<std::int64_t>(std::countr_zero(word)));
            word &= word - 1;
          }
        }
      }

      //! \brief Whether `x`'s and `y`'s domains share no value.
      [[nodiscard]] constexpr bool disjoint(std::uint32_t x,
                                            std::uint32_t y) const noexcept
      {
        const var_dom&     dx {doms_[x]};
        const var_dom&     dy {doms_[y]};
        const std::int64_t lo {dx.min > dy.min ? dx.min : dy.min};
        const std::int64_t hi {dx.max < dy.max ? dx.max : dy.max};
        if (lo > hi) {
          return true;
        }
        const std::uint32_t a {dx.size <= dy.size ? x : y};
        const std::uint32_t b {a == x ? y : x};
        for (std::int64_t v {contains(a, lo) ? lo : next(a, lo)}; v <= hi; v = next(a, v)) {
          if (contains(b, v)) {
            return false;
          }
        }
        return true;
      }

      //! \brief Removes `v` from `x`'s domain.
      constexpr change remove(std::uint32_t x,
                              std::int64_t  v)
      {
        var_dom& d {doms_[x]};
        if (v < d.min || v > d.max) {
          return change::none;
        }
        const auto          bit  {static_cast<std::size_t>(v - d.offset)};
        const std::size_t   w    {d.begin + (bit / word_bits)};
        const std::uint64_t mask {std::uint64_t {1} << (bit % word_bits)};
        std::uint64_t&      word {words_[w]};
        if ((word & mask) == 0U) {
          return change::none;
        }
        if (d.size == 1) {
          return change::failed;
        }
        save_word(x, d, w, word);
        word &= ~mask;
        --d.size;
        if (v == d.min) {
          d.min = d.offset + static_cast<std::int64_t>(scan_up(d, bit + 1));
        }
        else if (v == d.max) {
          d.max = d.offset + static_cast<std::int64_t>(scan_down(d, bit - 1));
        }
        else {
          return change::domain;
        }
        return d.size == 1 ? change::fixed : change::bounds;
      }

      //! \brief Removes from `x`'s domain every value below `lo`.
      constexpr change restrict_min(std::uint32_t x,
                                    std::int64_t  lo)
      {
        var_dom& d {doms_[x]};
        if (lo <= d.min) {
          return change::none;
        }
        if (lo > d.max) {
          return change::failed;
        }
        const auto bit {static_cast<std::size_t>(lo - d.offset)};
        clear_range(x, d, static_cast<std::size_t>(d.min - d.offset), bit);
        d.min = d.offset + static_cast<std::int64_t>(scan_up(d, bit));
        return d.size == 1 ? change::fixed : change::bounds;
      }

      //! \brief Removes from `x`'s domain every value above `hi`.
      constexpr change restrict_max(std::uint32_t x,
                                    std::int64_t  hi)
      {
        var_dom& d {doms_[x]};
        if (hi >= d.max) {
          return change::none;
        }
        if (hi < d.min) {
          return change::failed;
        }
        const auto bit {static_cast<std::size_t>(hi - d.offset)};
        clear_range(x, d, bit + 1, static_cast<std::size_t>(d.max - d.offset) + 1);
        d.max = d.offset + static_cast<std::int64_t>(scan_down(d, bit));
        return d.size == 1 ? change::fixed : change::bounds;
      }

      //! \brief Reduces `x`'s domain to `{v}`.
      constexpr change assign(std::uint32_t x,
                              std::int64_t  v)
      {
        var_dom& d {doms_[x]};
        if (v < d.min || v > d.max) {
          return change::failed;
        }
        const auto          bit  {static_cast<std::size_t>(v - d.offset)};
        const std::size_t   keep {d.begin + (bit / word_bits)};
        const std::uint64_t mask {std::uint64_t {1} << (bit % word_bits)};
        if ((words_[keep] & mask) == 0U) {
          return change::failed;
        }
        if (d.size == 1) {
          return change::none;
        }
        const std::size_t first {d.begin + (static_cast<std::size_t>(d.min - d.offset) / word_bits)};
        const std::size_t last  {d.begin + (static_cast<std::size_t>(d.max - d.offset) / word_bits)};
        for (std::size_t w {first}; w <= last; ++w) {
          const std::uint64_t next_word {w == keep ? mask : std::uint64_t {0}};
          std::uint64_t&      word      {words_[w]};
          if (word != next_word) {
            save_word(x, d, w, word);
            word = next_word;
          }
        }
        d.size = 1;
        d.min  = v;
        d.max  = v;
        return change::fixed;
      }

      //! \brief Allocates `count` words of backtrackable state, all zero; returns the index of the first.
      constexpr std::size_t add_state(std::size_t count)
      {
        const std::size_t first {state_.size()};
        state_.resize(first + count, 0);
        return first;
      }

      //! \brief Word `i` of the backtrackable state.
      [[nodiscard]] constexpr std::uint64_t state(std::size_t i) const noexcept
      {
        return state_[i];
      }

      //! \brief Sets word `i` of the backtrackable state, recording its old value on the trail if it changes.
      constexpr void set_state(std::size_t   i,
                               std::uint64_t word)
      {
        if (state_[i] != word) {
          trail_.push_back({trail_tag::state_word, 0, 0, i, state_[i], 0, 0});
          state_[i] = word;
        }
      }

      //! \brief The current position of the trail, to `undo` back to.
      [[nodiscard]] constexpr std::size_t mark() const noexcept
      {
        return trail_.size();
      }

      //! \brief The initial lower bound (bit 0 value) of `x`.
      [[nodiscard]] constexpr std::int64_t offset(std::uint32_t x) const noexcept
      {
        return doms_[x].offset;
      }

      //! \brief The first word index in `words_` for `x`.
      [[nodiscard]] constexpr std::size_t word_begin(std::uint32_t x) const noexcept
      {
        return doms_[x].begin;
      }

      //! \brief Trail entry `i` (`i < mark()`).
      [[nodiscard]] constexpr const trail_entry& trail_at(std::size_t i) const noexcept
      {
        return trail_[i];
      }

      //! \brief Whether any domain trail entry in `[from, to)` saved `x`'s word with value `v`'s bit set (meaning the
      //!        operation recorded in `[from, to)` cleared `v` from `x`).
      [[nodiscard]] constexpr bool trail_had_value(std::size_t   from,
                                                   std::size_t   to,
                                                   std::uint32_t x,
                                                   std::int64_t  v) const noexcept
      {
        const var_dom&      d        {doms_[x]};
        const auto          bit      {static_cast<std::size_t>(v - d.offset)};
        const std::size_t   word_idx {d.begin + (bit / word_bits)};
        const std::uint64_t mask     {std::uint64_t {1} << (bit % word_bits)};
        for (std::size_t i {from}; i < to; ++i) {
          const trail_entry& e {trail_[i]};
          if (e.tag == trail_tag::domain_word && e.index == word_idx && (e.word & mask) != 0U) {
            return true;
          }
        }
        return false;
      }

      //! \brief Restores every domain and state word to what it was when the trail stood at `position`.
      constexpr void undo(std::size_t position) noexcept
      {
        for (std::size_t i {trail_.size()}; i > position; --i) {
          const trail_entry& e {trail_[i - 1U]};
          if (e.tag == trail_tag::state_word) {
            state_[e.index] = e.word;
          }
          else {
            words_[e.index] = e.word;
            var_dom& d {doms_[e.var]};
            d.min  = e.min;
            d.max  = e.max;
            d.size = e.size;
          }
        }
        trail_.resize(position);
      }

    private:

      struct var_dom
      {
        std::int64_t  offset {0};
        std::int64_t  min    {0};
        std::int64_t  max    {0};
        std::uint32_t size   {0};
        std::size_t   begin  {0};
      };

      static constexpr void check_bounds(std::int64_t lo,
                                         std::int64_t hi)
      {
        if (lo > hi) {
          throw std::invalid_argument("logical::csp: a domain's lower bound exceeds its upper bound");
        }
        if (lo < -value_limit || hi > value_limit) {
          throw std::out_of_range("logical::csp: a domain value lies outside [-value_limit, value_limit]");
        }
        if (hi - lo >= max_domain_width) {
          throw std::length_error("logical::csp: a domain spans more than max_domain_width values");
        }
      }

      // A variable index is a std::uint32_t; four billion domains exhaust memory first.
      constexpr std::uint32_t allocate(std::int64_t lo,
                                       std::int64_t hi)
      {
        const auto x {static_cast<std::uint32_t>(doms_.size())};
        doms_.push_back(var_dom {.offset = lo, .min = lo, .max = hi, .size = 0, .begin = words_.size()});
        words_.resize(words_.size() + ((static_cast<std::size_t>(hi - lo) / word_bits) + 1), 0);
        return x;
      }

      // The lowest set bit of x's domain at or above `bit`; one exists, below the bit of max(x).
      [[nodiscard]] constexpr std::size_t scan_up(const var_dom& d,
                                                  std::size_t    bit) const noexcept
      {
        std::size_t   w    {d.begin + (bit / word_bits)};
        std::uint64_t word {words_[w] & (~std::uint64_t {0} << (bit % word_bits))};
        while (word == 0) {
          word = words_[++w];
        }
        return ((w - d.begin) * word_bits) + static_cast<std::size_t>(std::countr_zero(word));
      }

      // The highest set bit of x's domain at or below `bit`; one exists, above the bit of min(x).
      [[nodiscard]] constexpr std::size_t scan_down(const var_dom& d,
                                                    std::size_t    bit) const noexcept
      {
        std::size_t   w    {d.begin + (bit / word_bits)};
        std::uint64_t word {words_[w] & (~std::uint64_t {0} >> (word_bits - 1 - (bit % word_bits)))};
        while (word == 0) {
          word = words_[--w];
        }
        return ((w - d.begin) * word_bits) + word_bits - 1 - static_cast<std::size_t>(std::countl_zero(word));
      }

      constexpr void save_word(std::uint32_t  x,
                               const var_dom& d,
                               std::size_t    w,
                               std::uint64_t  word)
      {
        trail_.push_back({trail_tag::domain_word, x, d.size, w, word, d.min, d.max});
      }

      // Clears the bits [from, to) of x's domain, word by word, and updates its size (not its bounds).
      constexpr void clear_range(std::uint32_t x,
                                 var_dom&      d,
                                 std::size_t   from,
                                 std::size_t   to)
      {
        while (from < to) {
          const std::size_t   w    {d.begin + (from / word_bits)};
          const std::size_t   low  {from % word_bits};
          const std::size_t   span {(to - from) < (word_bits - low) ? (to - from) : (word_bits - low)};
          const std::uint64_t mask {(span == word_bits ? ~std::uint64_t {0} : ((std::uint64_t {1} << span) - 1)) << low};
          std::uint64_t&      word {words_[w]};
          const std::uint64_t hit  {word & mask};
          if (hit != 0) {
            save_word(x, d, w, word);
            word   &= ~mask;
            d.size -= static_cast<std::uint32_t>(std::popcount(hit));
          }
          from += span;
        }
      }

      std::vector<var_dom>       doms_;
      std::vector<std::uint64_t> words_;
      std::vector<std::uint64_t> state_;
      std::vector<trail_entry>   trail_;
    };
  } // namespace detail
} // namespace logical::csp

#endif // LOGICAL_CSP_DOMAIN_HPP

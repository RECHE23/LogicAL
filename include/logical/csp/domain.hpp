/*!
 * \file domain.hpp
 * \brief The finite domains of a constraint solver and the trail that restores them on backtracking.
 *
 *        Its one key idea: narrow domains keep the original bitset representation, while wide domains stay as
 *        intervals with optional holes (or explicit sorted values when holes would be too many), all under one API
 *        and one backtracking trail.
 */
#ifndef LOGICAL_CSP_DOMAIN_HPP
#define LOGICAL_CSP_DOMAIN_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#if defined(_MSC_VER)
#define LOGICAL_CSP_NOINLINE __declspec(noinline)
#define LOGICAL_CSP_HOT_INLINE __forceinline
#elif defined(__clang__) || defined(__GNUC__)
#define LOGICAL_CSP_NOINLINE [[gnu::noinline]]
#define LOGICAL_CSP_HOT_INLINE inline __attribute__((always_inline))
#else
#define LOGICAL_CSP_NOINLINE
#define LOGICAL_CSP_HOT_INLINE inline
#endif

namespace logical::csp {

  //! \brief The largest magnitude of a value in a domain: every value lies in `[-value_limit, value_limit]`.
  inline constexpr std::int64_t value_limit {std::int64_t {4'503'599'627'370'496}}; // 2^52

  //! \brief Domains wider than this use the wide representation instead of a bitset.
  inline constexpr std::int64_t max_domain_width {std::int64_t {16'777'216}};       // 2^24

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

    //! \brief Internal representation of one variable domain.
    enum class domain_kind : std::uint8_t
    {
      bitset,         //!< Dense narrow domain as a bitset.
      interval_holes, //!< Wide interval with removed values.
      explicit_values //!< Wide sparse set as sorted explicit values.
    };

    //! \brief What a trail entry restores.
    enum class trail_tag : std::uint8_t
    {
      domain_word, //!< One word of a bitset domain, with cached bounds and size.
      wide_domain, //!< One whole wide domain snapshot, with before/after for explanation checks.
      state_word,  //!< One word of a propagator's backtrackable state.
    };

    //! \brief One undo record: a plain value, whatever its tag, so that the trail is one `std::vector`.
    struct trail_entry
    {
      trail_tag     tag   {trail_tag::domain_word}; //!< What to restore.
      std::uint32_t var   {0};                      //!< The variable (a domain word).
      std::uint32_t size  {0};                      //!< Its size before the change (a domain word).
      std::size_t   index {0};                      //!< Word/state index, or side-trail snapshot index.
      std::uint64_t word  {0};                      //!< The word before the change.
      std::int64_t  min   {0};                      //!< The variable's minimum before the change.
      std::int64_t  max   {0};                      //!< The variable's maximum before the change.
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

      static constexpr std::size_t word_bits {64}; //!< Bits per word of a bitset domain.

      /*!
       * \brief Adds a variable whose domain is `[lo, hi]`.
       * \return Its index.
       * \throws std::invalid_argument if `lo > hi`.
       * \throws std::out_of_range     if a bound lies outside `[-value_limit, value_limit]`.
       */
      constexpr std::uint32_t add_interval(std::int64_t lo,
                                           std::int64_t hi)
      {
        check_bounds(lo, hi);
        const std::int64_t span {hi - lo}; // below 2^53, and past a 32-bit std::size_t
        if (span < max_domain_width) {
          const std::size_t   width {static_cast<std::size_t>(span) + 1U};
          const std::uint32_t x     {allocate(lo, hi, domain_kind::bitset)};
          var_dom&            d     {doms_[x]};
          for (std::size_t k {0}; k < width / word_bits; ++k) {
            words_[static_cast<std::size_t>(d.begin) + k] = ~std::uint64_t {0};
          }
          if (width % word_bits != 0U) {
            words_[static_cast<std::size_t>(d.begin) + (width / word_bits)] = (std::uint64_t {1} << (width % word_bits)) - 1U;
          }
          d.size = static_cast<std::uint32_t>(width);
          return x;
        }
        const std::uint32_t x {allocate(lo, hi, domain_kind::interval_holes)};
        wide_data(doms_[x]).size = static_cast<std::uint64_t>(span) + 1U;
        sync_wide_size(doms_[x]);
        return x;
      }

      /*!
       * \brief Adds a variable whose domain holds exactly \p values (in any order, repetitions allowed).
       * \return Its index.
       * \throws std::invalid_argument if \p values is empty.
       * \throws std::out_of_range     if a value lies outside `[-value_limit, value_limit]`.
       */
      constexpr std::uint32_t add_values(const std::vector<std::int64_t>& values)
      {
        if (values.empty()) {
          throw std::invalid_argument("logical::csp: a domain needs at least one value");
        }
        std::vector<std::int64_t> sorted {values};
        std::ranges::sort(sorted);
        std::size_t write                {0};
        for (const std::int64_t v : sorted) {
          if (write == 0U || sorted[write - 1U] != v) {
            sorted[write++] = v;
          }
        }
        sorted.resize(write);
        const std::int64_t lo {sorted.front()};
        const std::int64_t hi {sorted.back()};
        check_bounds(lo, hi);
        if (hi - lo < max_domain_width) { // below 2^53, and past a 32-bit std::size_t
          const std::uint32_t x {allocate(lo, hi, domain_kind::bitset)};
          var_dom&            d {doms_[x]};
          for (const std::int64_t v : sorted) {
            const auto          bit  {static_cast<std::size_t>(v - lo)};
            std::uint64_t&      w    {words_[static_cast<std::size_t>(d.begin) + (bit / word_bits)]};
            const std::uint64_t mask {std::uint64_t {1} << (bit % word_bits)};
            w |= mask;
          }
          d.size = static_cast<std::uint32_t>(sorted.size());
          return x;
        }
        const std::uint32_t x {allocate(lo, hi, domain_kind::explicit_values)};
        var_dom&            d {doms_[x]};
        wide_data(d).values = sorted;
        wide_data(d).size   = static_cast<std::uint64_t>(sorted.size());
        d.size              = static_cast<std::uint32_t>(sorted.size());
        d.min               = wide_data(d).values.front();
        d.max               = wide_data(d).values.back();
        return x;
      }

      //! \brief The number of variables.
      [[nodiscard]] constexpr std::size_t var_count() const noexcept
      {
        return doms_.size();
      }

      //! \brief The smallest value of `x`'s domain.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::int64_t min(std::uint32_t x) const noexcept
      {
        return doms_[x].min;
      }

      //! \brief The largest value of `x`'s domain.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::int64_t max(std::uint32_t x) const noexcept
      {
        return doms_[x].max;
      }

      //! \brief The number of values in `x`'s domain.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::uint64_t size(std::uint32_t x) const noexcept
      {
        const var_dom& d {doms_[x]};
        return d.kind == domain_kind::bitset ? static_cast<std::uint64_t>(d.size) : size_wide(d);
      }

      //! \brief A cheap cardinality for search heuristics, saturated for domains wider than 32 bits.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::uint64_t heuristic_size(std::uint32_t x) const noexcept
      {
        return static_cast<std::uint64_t>(doms_[x].size);
      }

      //! \brief Whether `x`'s domain holds one value.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr bool fixed(std::uint32_t x) const noexcept
      {
        return doms_[x].size == 1U;
      }

      //! \brief Whether `v` is in `x`'s domain.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr bool contains(std::uint32_t x,
                                                                   std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (v < d.min || v > d.max) {
          return false;
        }
        if (d.kind != domain_kind::bitset) {
          return contains_wide(d, v);
        }
        const auto bit {static_cast<std::size_t>(v - d.offset)};
        return ((words_[static_cast<std::size_t>(d.begin) + (bit / word_bits)] >> (bit % word_bits)) & 1U) != 0U;
      }

      //! \brief The smallest value of `x`'s domain above `v`, or `max(x) + 1` if there is none.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::int64_t next(std::uint32_t x,
                                                                       std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (v >= d.max) {
          return d.max + 1;
        }
        if (v < d.min) {
          return d.min;
        }
        if (d.kind == domain_kind::bitset) {
          return d.offset + static_cast<std::int64_t>(scan_up(d, static_cast<std::size_t>(v - d.offset) + 1U));
        }
        return next_wide(d, v);
      }

      //! \brief The largest value of `x`'s domain below `v`, or `min(x) - 1` if there is none.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::int64_t prev(std::uint32_t x,
                                                                       std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (v <= d.min) {
          return d.min - 1;
        }
        if (v > d.max) {
          return d.max;
        }
        if (d.kind == domain_kind::bitset) {
          return d.offset + static_cast<std::int64_t>(scan_down(d, static_cast<std::size_t>(v - d.offset) - 1U));
        }
        return prev_wide(d, v);
      }

      //! \brief The `k`-th smallest value of `x`'s domain, `k` below `size(x)`.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr std::int64_t nth(std::uint32_t x,
                                                                      std::uint64_t k) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (d.kind == domain_kind::bitset) {
          std::size_t w {static_cast<std::size_t>(d.begin)};
          while (true) {
            const auto ones {static_cast<std::uint64_t>(std::popcount(words_[w]))};
            if (k < ones) {
              break;
            }
            k -= ones;
            ++w;
          }
          std::uint64_t word {words_[w]};
          for (; k > 0U; --k) {
            word &= word - 1U;
          }
          return d.offset + static_cast<std::int64_t>(((w - static_cast<std::size_t>(d.begin)) * word_bits)
                                                      + static_cast<std::size_t>(std::countr_zero(word)));
        }
        return nth_wide(d, k);
      }

      //! \brief The values of `x`'s domain, in increasing order.
      [[nodiscard]] constexpr std::vector<std::int64_t> values(std::uint32_t x) const
      {
        std::vector<std::int64_t> out;
        append_values(x, 0, out);
        return out;
      }

      //! \brief Appends to \p out the values of `x`'s domain plus \p shift, in increasing order.
      constexpr void append_values(std::uint32_t              x,
                                   std::int64_t               shift,
                                   std::vector<std::int64_t>& out) const
      {
        const var_dom& d {doms_[x]};
        if (d.kind == domain_kind::bitset) {
          const auto first {static_cast<std::size_t>(d.min - d.offset) / word_bits};
          const auto last  {static_cast<std::size_t>(d.max - d.offset) / word_bits};
          for (std::size_t w {first}; w <= last; ++w) {
            std::uint64_t      word {words_[static_cast<std::size_t>(d.begin) + w]};
            const std::int64_t base {d.offset + shift + static_cast<std::int64_t>(w * word_bits)};
            while (word != 0U) {
              out.push_back(base + static_cast<std::int64_t>(std::countr_zero(word)));
              word &= word - 1U;
            }
          }
          return;
        }
        append_values_wide(d, shift, out);
      }

      //! \brief Whether `x`'s and `y`'s domains share no value.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr bool disjoint(std::uint32_t x,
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
      LOGICAL_CSP_HOT_INLINE constexpr change remove(std::uint32_t x,
                                                     std::int64_t  v)
      {
        var_dom& d {doms_[x]};
        if (v < d.min || v > d.max) {
          return change::none;
        }
        if (d.kind == domain_kind::bitset) {
          return remove_bitset(x, v);
        }
        return remove_wide(x, d, v);
      }

      //! \brief Removes from `x`'s domain every value below `lo`.
      LOGICAL_CSP_HOT_INLINE constexpr change restrict_min(std::uint32_t x,
                                                           std::int64_t  lo)
      {
        var_dom& d {doms_[x]};
        if (lo <= d.min) {
          return change::none;
        }
        if (lo > d.max) {
          return change::failed;
        }
        if (d.kind == domain_kind::bitset) {
          const auto bit {static_cast<std::size_t>(lo - d.offset)};
          clear_range(x, d, static_cast<std::size_t>(d.min - d.offset), bit);
          d.min = d.offset + static_cast<std::int64_t>(scan_up(d, bit));
          return d.size == 1U ? change::fixed : change::bounds;
        }
        return restrict_min_wide(x, d, lo);
      }

      //! \brief Removes from `x`'s domain every value above `hi`.
      LOGICAL_CSP_HOT_INLINE constexpr change restrict_max(std::uint32_t x,
                                                           std::int64_t  hi)
      {
        var_dom& d {doms_[x]};
        if (hi >= d.max) {
          return change::none;
        }
        if (hi < d.min) {
          return change::failed;
        }
        if (d.kind == domain_kind::bitset) {
          const auto bit {static_cast<std::size_t>(hi - d.offset)};
          clear_range(x, d, bit + 1U, static_cast<std::size_t>(d.max - d.offset) + 1U);
          d.max = d.offset + static_cast<std::int64_t>(scan_down(d, bit));
          return d.size == 1U ? change::fixed : change::bounds;
        }
        return restrict_max_wide(x, d, hi);
      }

      //! \brief Reduces `x`'s domain to `{v}`.
      LOGICAL_CSP_HOT_INLINE constexpr change assign(std::uint32_t x,
                                                     std::int64_t  v)
      {
        var_dom& d {doms_[x]};
        if (v < d.min || v > d.max) {
          return change::failed;
        }
        if (d.size == 1U) {
          return change::none;
        }
        if (d.kind == domain_kind::bitset) {
          const auto          bit    {static_cast<std::size_t>(v - d.offset)};
          const std::size_t   word_i {static_cast<std::size_t>(d.begin) + (bit / word_bits)};
          const std::uint64_t bitset {std::uint64_t {1} << (bit % word_bits)};
          if ((words_[word_i] & bitset) == 0U) {
            return change::failed;
          }
          const std::size_t   keep  {static_cast<std::size_t>(d.begin) + (bit / word_bits)};
          const std::uint64_t mask  {std::uint64_t {1} << (bit % word_bits)};
          const std::size_t   first {static_cast<std::size_t>(d.begin) + (static_cast<std::size_t>(d.min - d.offset) / word_bits)};
          const std::size_t   last  {static_cast<std::size_t>(d.begin) + (static_cast<std::size_t>(d.max - d.offset) / word_bits)};
          for (std::size_t w {first}; w <= last; ++w) {
            const std::uint64_t next_word {w == keep ? mask : std::uint64_t {0}};
            std::uint64_t&      word      {words_[w]};
            if (word != next_word) {
              save_word(x, d, w, word);
              word = next_word;
            }
          }
          d.size = 1U;
          d.min  = v;
          d.max  = v;
          return change::fixed;
        }
        return assign_wide(x, d, v);
      }

      //! \brief Whether `x`'s domain uses a wide representation (wider than `max_domain_width`).
      [[nodiscard]] constexpr bool wide(std::uint32_t x) const noexcept
      {
        return doms_[x].kind != domain_kind::bitset;
      }

      /*!
       * \brief Reduces the wide domain of `x` to the values of \p keep (sorted, without repetition) that it holds,
       *        in one change and one trail entry, whatever the number of values removed.
       * \pre   `wide(x)`.
       */
      LOGICAL_CSP_NOINLINE constexpr change restrict_to_values(std::uint32_t                    x,
                                                               const std::vector<std::int64_t>& keep)
      {
        var_dom&                  d {doms_[x]};
        std::vector<std::int64_t> kept;
        for (const std::int64_t v : keep) {
          if (v >= d.min && v <= d.max && contains_wide(d, v)) {
            kept.push_back(v);
          }
        }
        if (kept.empty()) {
          return change::failed;
        }
        if (static_cast<std::uint64_t>(kept.size()) == wide_data(d).size) {
          return change::none;
        }
        const std::size_t  t       {save_wide_before(x, d)};
        const std::int64_t old_min {d.min};
        const std::int64_t old_max {d.max};
        d.kind              = domain_kind::explicit_values;
        wide_data(d).holes.clear();
        wide_data(d).values = std::move(kept);
        wide_data(d).size   = static_cast<std::uint64_t>(wide_data(d).values.size());
        sync_wide_size(d);
        d.min = wide_data(d).values.front();
        d.max = wide_data(d).values.back();
        finish_wide_after(t, d);
        if (wide_data(d).size == 1U) {
          return change::fixed;
        }
        return d.min != old_min || d.max != old_max ? change::bounds : change::domain;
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
          trail_entry e {};
          e.tag   = trail_tag::state_word;
          e.index = i;
          e.word  = state_[i];
          trail_.push_back(e);
          state_[i] = word;
        }
      }

      //! \brief The current position of the trail, to `undo` back to.
      [[nodiscard]] constexpr std::size_t mark() const noexcept
      {
        return trail_.size();
      }

      //! \brief Trail entry `i` (`i < mark()`).
      [[nodiscard]] constexpr const trail_entry& trail_at(std::size_t i) const noexcept
      {
        return trail_[i];
      }

      //! \brief Whether any domain trail entry in `[from, to)` removed `v` from `x`.
      [[nodiscard]] LOGICAL_CSP_HOT_INLINE constexpr bool trail_had_value(std::size_t   from,
                                                                          std::size_t   to,
                                                                          std::uint32_t x,
                                                                          std::int64_t  v) const noexcept
      {
        const var_dom& d {doms_[x]};
        if (d.kind != domain_kind::bitset) {
          return trail_had_value_wide(from, to, x, v);
        }
        if (v < d.offset) {
          return false;
        }
        const auto          bit      {static_cast<std::size_t>(v - d.offset)};
        const std::size_t   word_idx {static_cast<std::size_t>(d.begin) + (bit / word_bits)};
        const std::uint64_t mask     {std::uint64_t {1} << (bit % word_bits)};
        for (std::size_t i {from}; i < to; ++i) {
          const trail_entry& e {trail_[i]};
          if (e.tag == trail_tag::domain_word && e.index == word_idx) {
            return (e.word & mask) != 0U;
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
          else if (e.tag == trail_tag::domain_word) {
            words_[e.index] = e.word;
            var_dom& d {doms_[e.var]};
            d.min  = e.min;
            d.max  = e.max;
            d.size = e.size;
          }
          else {
            undo_wide_entry(e);
          }
        }
        trail_.resize(position);
      }

    private:

      struct var_dom
      {
        std::int64_t               offset {0};
        std::int64_t               min    {0};
        std::int64_t               max    {0};
        std::uint32_t              size   {0};
        std::uint32_t              begin  {0};
        domain_kind                kind   {domain_kind::bitset};
      };
      static_assert(sizeof(var_dom) <= 40U, "domain_store::var_dom must stay compact on the narrow path");
      struct wide_domain
      {
        std::uint64_t              size {0};
        std::vector<std::int64_t>  holes;
        std::vector<std::int64_t>  values;
      };
      enum class snapshot_kind : std::uint8_t
      {
        full,      //!< Holes or values copied before and after.
        one_value, //!< One value removed (`removed`): holes and values change by that value alone.
        bounds,    //!< Bounds of an interval with holes moved: its holes unchanged.
      };
      struct wide_snapshot
      {
        domain_kind               kind      {domain_kind::interval_holes};
        std::uint64_t             size      {0};
        std::vector<std::int64_t> holes_before;
        std::vector<std::int64_t> values_before;
        std::int64_t              next_min  {0};
        std::int64_t              next_max  {0};
        domain_kind               next_kind {domain_kind::interval_holes};
        std::vector<std::int64_t> holes_after;
        std::vector<std::int64_t> values_after;
        //! What the snapshot copied: `full` copies the holes or values before and after; the light kinds copy
        //! nothing, so that a search that removes many values one by one does not copy them all at each step.
        snapshot_kind             light     {snapshot_kind::full};
        std::int64_t              removed   {0}; //!< The value a `one_value` snapshot removed.
      };

      [[nodiscard]] static constexpr std::size_t lower_bound_index(const std::vector<std::int64_t>& v,
                                                                   std::int64_t                     key) noexcept
      {
        std::size_t lo {0};
        std::size_t hi {v.size()};
        while (lo < hi) {
          const std::size_t mid {lo + ((hi - lo) / 2U)};
          if (v[mid] < key) {
            lo = mid + 1U;
          }
          else {
            hi = mid;
          }
        }
        return lo;
      }

      [[nodiscard]] constexpr wide_domain& wide_data(const var_dom& d) noexcept
      {
        return wide_doms_[d.begin];
      }

      [[nodiscard]] constexpr const wide_domain& wide_data(const var_dom& d) const noexcept
      {
        return wide_doms_[d.begin];
      }

      [[nodiscard]] static constexpr bool contains_sorted(const std::vector<std::int64_t>& v,
                                                          std::int64_t                     key) noexcept
      {
        const std::size_t i {lower_bound_index(v, key)};
        return i < v.size() && v[i] == key;
      }

      static constexpr void insert_sorted_unique(std::vector<std::int64_t>& v,
                                                 std::int64_t               key)
      {
        const std::size_t i {lower_bound_index(v, key)};
        v.insert(v.begin() + static_cast<std::ptrdiff_t>(i), key);
      }

      [[nodiscard]] static constexpr bool contains_snapshot(std::int64_t                     lo,
                                                            std::int64_t                     hi,
                                                            domain_kind                      kind,
                                                            const std::vector<std::int64_t>& holes,
                                                            const std::vector<std::int64_t>& values,
                                                            std::int64_t                     v) noexcept
      {
        if (v < lo || v > hi) {
          return false;
        }
        return kind == domain_kind::interval_holes ? !contains_sorted(holes, v) : contains_sorted(values, v);
      }

      static constexpr void check_bounds(std::int64_t lo,
                                         std::int64_t hi)
      {
        if (lo > hi) {
          throw std::invalid_argument("logical::csp: a domain's lower bound exceeds its upper bound");
        }
        if (lo < -value_limit || hi > value_limit) {
          throw std::out_of_range("logical::csp: a domain value lies outside [-value_limit, value_limit]");
        }
      }

      // A variable index is a std::uint32_t; four billion domains exhaust memory first.
      constexpr std::uint32_t allocate(std::int64_t lo,
                                       std::int64_t hi,
                                       domain_kind  kind)
      {
        const auto x {static_cast<std::uint32_t>(doms_.size())};
        var_dom    d {};
        d.kind   = kind;
        d.offset = lo;
        d.min    = lo;
        d.max    = hi;
        d.size   = 0;
        d.begin  = kind == domain_kind::bitset ? static_cast<std::uint32_t>(words_.size())
                                               : static_cast<std::uint32_t>(wide_doms_.size());
        doms_.push_back(d);
        if (kind == domain_kind::bitset) {
          words_.resize(words_.size() + ((static_cast<std::size_t>(hi - lo) / word_bits) + 1U), 0);
        }
        else {
          wide_doms_.push_back(wide_domain {});
        }
        return x;
      }

      // The lowest set bit of x's bitset domain at or above `bit`; one exists.
      [[nodiscard]] constexpr std::size_t scan_up(const var_dom& d,
                                                  std::size_t    bit) const noexcept
      {
        std::size_t   w    {static_cast<std::size_t>(d.begin) + (bit / word_bits)};
        std::uint64_t word {words_[w] & (~std::uint64_t {0} << (bit % word_bits))};
        while (word == 0U) {
          word = words_[++w];
        }
        return ((w - static_cast<std::size_t>(d.begin)) * word_bits) + static_cast<std::size_t>(std::countr_zero(word));
      }

      // The highest set bit of x's bitset domain at or below `bit`; one exists.
      [[nodiscard]] constexpr std::size_t scan_down(const var_dom& d,
                                                    std::size_t    bit) const noexcept
      {
        std::size_t   w    {static_cast<std::size_t>(d.begin) + (bit / word_bits)};
        std::uint64_t word {words_[w] & (~std::uint64_t {0} >> (word_bits - 1U - (bit % word_bits)))};
        while (word == 0U) {
          word = words_[--w];
        }
        return ((w - static_cast<std::size_t>(d.begin)) * word_bits) + word_bits - 1U - static_cast<std::size_t>(std::countl_zero(word));
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::int64_t next_in_interval_holes(const var_dom& d,
                                                                                       std::int64_t   v) const noexcept
      {
        std::int64_t cand  {v + 1};
        const auto&  holes {wide_data(d).holes};
        std::size_t  i     {lower_bound_index(holes, cand)};
        while (i < holes.size() && holes[i] == cand) {
          ++cand;
          ++i;
        }
        return cand;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::int64_t prev_in_interval_holes(const var_dom& d,
                                                                                       std::int64_t   v) const noexcept
      {
        std::int64_t cand  {v - 1};
        const auto&  holes {wide_data(d).holes};
        std::size_t  i     {lower_bound_index(holes, cand)};
        while (cand > d.min && i < holes.size() && holes[i] == cand) {
          --cand;
          if (i > 0U) {
            --i;
          }
        }
        return cand;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::uint64_t present_count_in_closed_interval(const var_dom& d,
                                                                                                  std::int64_t   lo,
                                                                                                  std::int64_t   hi) const noexcept
      {
        const auto&         holes      {wide_data(d).holes};
        const std::size_t   left       {lower_bound_index(holes, lo)};
        const std::size_t   right      {lower_bound_index(holes, hi + 1)};
        const std::uint64_t hole_count {static_cast<std::uint64_t>(right - left)};
        const std::uint64_t width      {static_cast<std::uint64_t>(hi - lo + 1)};
        return width - hole_count;
      }

      constexpr void save_word(std::uint32_t  x,
                               const var_dom& d,
                               std::size_t    w,
                               std::uint64_t  word)
      {
        trail_entry e {};
        e.tag   = trail_tag::domain_word;
        e.var   = x;
        e.size  = static_cast<std::uint32_t>(d.size);
        e.index = w;
        e.word  = word;
        e.min   = d.min;
        e.max   = d.max;
        trail_.push_back(e);
      }

      [[nodiscard]] constexpr std::size_t save_wide_before(std::uint32_t  x,
                                                           const var_dom& d,
                                                           snapshot_kind  light   = snapshot_kind::full,
                                                           std::int64_t   removed = 0)
      {
        const std::size_t pos {trail_.size()};
        wide_snapshot     s;
        s.kind    = d.kind;
        s.size    = wide_data(d).size;
        s.light   = light;
        s.removed = removed;
        if (light == snapshot_kind::full) {
          s.holes_before  = wide_data(d).holes;
          s.values_before = wide_data(d).values;
        }
        const std::size_t snapshot {wide_trail_.size()};
        wide_trail_.push_back(std::move(s));
        trail_entry e              {};
        e.tag   = trail_tag::wide_domain;
        e.var   = x;
        e.index = snapshot;
        e.min   = d.min;
        e.max   = d.max;
        trail_.push_back(e);
        return pos;
      }

      // A bound move or an assignment leaves an interval's holes as they are: nothing to copy. Sorted values lose
      // some of theirs: copied.
      [[nodiscard]] static constexpr snapshot_kind bounds_or_full(const var_dom& d) noexcept
      {
        return d.kind == domain_kind::interval_holes ? snapshot_kind::bounds : snapshot_kind::full;
      }

      constexpr void finish_wide_after(std::size_t    pos,
                                       const var_dom& d)
      {
        const trail_entry& e {trail_[pos]};
        wide_snapshot&     s {wide_trail_[e.index]};
        s.next_min  = d.min;
        s.next_max  = d.max;
        s.next_kind = d.kind;
        if (s.light == snapshot_kind::full) {
          s.holes_after  = wide_data(d).holes;
          s.values_after = wide_data(d).values;
        }
      }

      // Clears the bits [from, to) of x's bitset domain, word by word, and updates size (not bounds).
      constexpr void clear_range(std::uint32_t x,
                                 var_dom&      d,
                                 std::size_t   from,
                                 std::size_t   to)
      {
        while (from < to) {
          const std::size_t   w {static_cast<std::size_t>(d.begin) + (from / word_bits)};
          const std::size_t   low {from % word_bits};
          const std::size_t   span {(to - from) < (word_bits - low) ? (to - from) : (word_bits - low)};
          const std::uint64_t mask {(span == word_bits ? ~std::uint64_t {0} : ((std::uint64_t {1} << span) - 1U)) << low};
          std::uint64_t&      word {words_[w]};
          const std::uint64_t hit {word & mask};
          if (hit != 0U) {
            save_word(x, d, w, word);
            word   &= ~mask;
            d.size -= static_cast<std::uint32_t>(std::popcount(hit));
          }
          from += span;
        }
      }

      constexpr change remove_bitset(std::uint32_t x,
                                     std::int64_t  v)
      {
        var_dom&            d    {doms_[x]};
        const auto          bit  {static_cast<std::size_t>(v - d.offset)};
        const std::size_t   w    {static_cast<std::size_t>(d.begin) + (bit / word_bits)};
        const std::uint64_t mask {std::uint64_t {1} << (bit % word_bits)};
        std::uint64_t&      word {words_[w]};
        if ((word & mask) == 0U) {
          return change::none;
        }
        if (d.size == 1U) {
          return change::failed;
        }
        save_word(x, d, w, word);
        word &= ~mask;
        --d.size;
        if (v == d.min) {
          d.min = d.offset + static_cast<std::int64_t>(scan_up(d, bit + 1U));
        }
        else if (v == d.max) {
          d.max = d.offset + static_cast<std::int64_t>(scan_down(d, bit - 1U));
        }
        else {
          return change::domain;
        }
        return d.size == 1U ? change::fixed : change::bounds;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr bool contains_wide(const var_dom& d,
                                                                      std::int64_t   v) const noexcept
      {
        return d.kind == domain_kind::interval_holes ? !contains_sorted(wide_data(d).holes, v)
                                                      : contains_sorted(wide_data(d).values, v);
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::uint64_t size_wide(const var_dom& d) const noexcept
      {
        return wide_data(d).size;
      }

      LOGICAL_CSP_NOINLINE constexpr void sync_wide_size(var_dom& d) noexcept
      {
        d.size = wide_data(d).size > 4'294'967'295ULL
                   ? ~std::uint32_t {0}
                   : static_cast<std::uint32_t>(wide_data(d).size);
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::int64_t next_wide(const var_dom& d,
                                                                          std::int64_t   v) const noexcept
      {
        if (d.kind == domain_kind::interval_holes) {
          std::int64_t cand  {v + 1};
          const auto&  holes {wide_data(d).holes};
          std::size_t  i     {lower_bound_index(holes, cand)};
          while (i < holes.size() && holes[i] == cand) {
            ++cand;
            ++i;
          }
          return cand;
        }
        const auto&       values {wide_data(d).values};
        const std::size_t i      {lower_bound_index(values, v + 1)};
        return values[i];
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::int64_t prev_wide(const var_dom& d,
                                                                          std::int64_t   v) const noexcept
      {
        if (d.kind == domain_kind::interval_holes) {
          std::int64_t cand  {v - 1};
          const auto&  holes {wide_data(d).holes};
          std::size_t  i     {lower_bound_index(holes, cand)};
          while (cand > d.min && i < holes.size() && holes[i] == cand) {
            --cand;
            if (i > 0U) {
              --i;
            }
          }
          return cand;
        }
        const auto&       values {wide_data(d).values};
        const std::size_t i      {lower_bound_index(values, v)};
        return values[i - 1U];
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr std::int64_t nth_wide(const var_dom& d,
                                                                         std::uint64_t  k) const noexcept
      {
        if (d.kind == domain_kind::interval_holes) {
          std::int64_t cur   {d.min};
          const auto&  holes {wide_data(d).holes};
          std::size_t  i     {lower_bound_index(holes, cur)};
          while (true) {
            const std::int64_t  next_hole {i < holes.size() ? holes[i] : d.max + 1};
            const std::uint64_t span      {
              next_hole > cur ? static_cast<std::uint64_t>(next_hole - cur) : std::uint64_t {0}};
            if (k < span) {
              return cur + static_cast<std::int64_t>(k);
            }
            k  -= span;
            cur = next_hole + 1;
            ++i;
          }
        }
        return wide_data(d).values[static_cast<std::size_t>(k)];
      }

      LOGICAL_CSP_NOINLINE constexpr void append_values_wide(const var_dom&                 d,
                                                             std::int64_t                   shift,
                                                             std::vector<std::int64_t>&     out) const
      {
        if (d.kind == domain_kind::interval_holes) {
          std::int64_t v {d.min};
          while (v <= d.max) {
            out.push_back(v + shift);
            v = next_wide(d, v);
          }
          return;
        }
        for (const std::int64_t v : wide_data(d).values) {
          out.push_back(v + shift);
        }
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr change remove_wide(std::uint32_t x,
                                                                      var_dom&      d,
                                                                      std::int64_t  v)
      {
        if (!contains_wide(d, v)) {
          return change::none;
        }
        if (wide_data(d).size == 1U) {
          return change::failed;
        }
        const std::size_t t {save_wide_before(x, d, snapshot_kind::one_value, v)};
        --wide_data(d).size;
        sync_wide_size(d);
        if (d.kind == domain_kind::interval_holes) {
          return remove_wide_interval_holes(d, v, t);
        }
        return remove_wide_explicit(d, v, t);
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr change remove_wide_interval_holes(var_dom&     d,
                                                                                     std::int64_t v,
                                                                                     std::size_t  t)
      {
        if (v == d.min) {
          d.min = next_in_interval_holes(d, v);
        }
        else if (v == d.max) {
          d.max = prev_in_interval_holes(d, v);
        }
        else {
          insert_sorted_unique(wide_data(d).holes, v);
          finish_wide_after(t, d);
          return change::domain;
        }
        finish_wide_after(t, d);
        return wide_data(d).size == 1U ? change::fixed : change::bounds;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr change remove_wide_explicit(var_dom&     d,
                                                                               std::int64_t v,
                                                                               std::size_t  t)
      {
        auto&             values {wide_data(d).values};
        const std::size_t i      {lower_bound_index(values, v)};
        values.erase(values.begin() + static_cast<std::ptrdiff_t>(i));
        d.min = values.front();
        d.max = values.back();
        finish_wide_after(t, d);
        if (v > d.min && v < d.max) {
          return change::domain;
        }
        return wide_data(d).size == 1U ? change::fixed : change::bounds;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr change restrict_min_wide(std::uint32_t x,
                                                                            var_dom&      d,
                                                                            std::int64_t  lo)
      {
        const std::size_t t {save_wide_before(x, d, bounds_or_full(d))};
        if (d.kind == domain_kind::interval_holes) {
          const std::uint64_t removed {present_count_in_closed_interval(d, d.min, lo - 1)};
          wide_data(d).size -= removed;
          sync_wide_size(d);
          d.min   = next_in_interval_holes(d, lo - 1);
        }
        else {
          auto&      values {wide_data(d).values};
          const auto first  {lower_bound_index(values, lo)};
          values.erase(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(first));
          wide_data(d).size = static_cast<std::uint64_t>(values.size());
          sync_wide_size(d);
          d.min  = values.front();
          d.max  = values.back();
        }
        finish_wide_after(t, d);
        return wide_data(d).size == 1U ? change::fixed : change::bounds;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr change restrict_max_wide(std::uint32_t x,
                                                                            var_dom&      d,
                                                                            std::int64_t  hi)
      {
        const std::size_t t {save_wide_before(x, d, bounds_or_full(d))};
        if (d.kind == domain_kind::interval_holes) {
          const std::uint64_t removed {present_count_in_closed_interval(d, hi + 1, d.max)};
          wide_data(d).size -= removed;
          sync_wide_size(d);
          d.max   = prev_in_interval_holes(d, hi + 1);
        }
        else {
          auto&      values        {wide_data(d).values};
          const auto first_removed {lower_bound_index(values, hi + 1)};
          values.erase(values.begin() + static_cast<std::ptrdiff_t>(first_removed), values.end());
          wide_data(d).size = static_cast<std::uint64_t>(values.size());
          sync_wide_size(d);
          d.min  = values.front();
          d.max  = values.back();
        }
        finish_wide_after(t, d);
        return wide_data(d).size == 1U ? change::fixed : change::bounds;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr change assign_wide(std::uint32_t x,
                                                                      var_dom&      d,
                                                                      std::int64_t  v)
      {
        if (!contains_wide(d, v)) {
          return change::failed;
        }
        const std::size_t t {save_wide_before(x, d, bounds_or_full(d))};
        if (d.kind == domain_kind::explicit_values) {
          wide_data(d).values.assign(1U, v);
        }
        wide_data(d).size  = 1U;
        d.size             = 1U;
        d.min              = v;
        d.max              = v;
        finish_wide_after(t, d);
        return change::fixed;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr bool trail_removed_in_wide_snapshot(const trail_entry& e,
                                                                                       std::int64_t       v) const noexcept
      {
        const wide_snapshot& s      {wide_trail_[e.index]};
        if (s.light == snapshot_kind::one_value) {
          return v == s.removed;
        }
        if (s.light == snapshot_kind::bounds) {
          // The values between the old and the new bounds that were not holes. The holes then are holes still:
          // the entries after this one only add holes inside the new bounds, and only `restrict_to_values`, at
          // the root, before any search, changes an interval into sorted values.
          const bool cut {(v >= e.min && v < s.next_min) || (v > s.next_max && v <= e.max)};
          return cut && !contains_sorted(wide_data(doms_[e.var]).holes, v);
        }
        const bool           before {contains_snapshot(e.min, e.max, s.kind, s.holes_before, s.values_before, v)};
        const bool           after  {contains_snapshot(s.next_min, s.next_max, s.next_kind, s.holes_after, s.values_after, v)};
        return before && !after;
      }

      [[nodiscard]] LOGICAL_CSP_NOINLINE constexpr bool trail_had_value_wide(std::size_t   from,
                                                                             std::size_t   to,
                                                                             std::uint32_t x,
                                                                             std::int64_t  v) const noexcept
      {
        for (std::size_t i {from}; i < to; ++i) {
          const trail_entry& e {trail_[i]};
          if (e.tag == trail_tag::wide_domain && e.var == x && trail_removed_in_wide_snapshot(e, v)) {
            return true;
          }
        }
        return false;
      }

      LOGICAL_CSP_NOINLINE constexpr void undo_wide_entry(const trail_entry& e)
      {
        const wide_snapshot& s {wide_trail_[e.index]};
        var_dom&             d {doms_[e.var]};
        d.kind              = s.kind;
        d.min               = e.min;
        d.max               = e.max;
        wide_data(d).size   = s.size;
        sync_wide_size(d);
        if (s.light == snapshot_kind::one_value) {
          if (s.kind == domain_kind::explicit_values) {
            insert_sorted_unique(wide_data(d).values, s.removed);
          }
          else if (s.removed != e.min && s.removed != e.max) {
            auto&             holes {wide_data(d).holes};
            const std::size_t i     {lower_bound_index(holes, s.removed)};
            holes.erase(holes.begin() + static_cast<std::ptrdiff_t>(i));
          }
        }
        else if (s.light == snapshot_kind::full) {
          wide_data(d).holes  = s.holes_before;
          wide_data(d).values = s.values_before;
        }
        wide_trail_.pop_back();
      }

      std::vector<var_dom>       doms_;
      std::vector<std::uint64_t> words_;
      std::vector<wide_domain>   wide_doms_;
      std::vector<std::uint64_t> state_;
      std::vector<trail_entry>   trail_;
      std::vector<wide_snapshot> wide_trail_;
    };
  } // namespace detail
} // namespace logical::csp

#undef LOGICAL_CSP_NOINLINE
#undef LOGICAL_CSP_HOT_INLINE

#endif // LOGICAL_CSP_DOMAIN_HPP

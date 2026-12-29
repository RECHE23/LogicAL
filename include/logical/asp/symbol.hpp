/*!
 * \file symbol.hpp
 * \brief Ground terms of answer set programs, hash-consed: integers, constants, strings and function terms (tuples
 *        are function terms with an empty name), each a 32-bit `symbol` into a `symbol_store`, so that two equal
 *        terms have the same id. Terms are ordered as clingo orders them: `#inf`, integers, constants, strings,
 *        function terms by arity, name and arguments, then `#sup`.
 */
#ifndef LOGICAL_ASP_SYMBOL_HPP
#define LOGICAL_ASP_SYMBOL_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../core/error.hpp"

namespace logical::asp {

  //! \brief A ground term: an index into a `symbol_store`.
  using symbol = std::uint32_t;

  //! \brief No symbol.
  inline constexpr symbol no_symbol {std::numeric_limits<symbol>::max()};

  //! \brief The kinds of ground terms, in the order clingo sorts them.
  enum class symbol_kind : std::uint8_t
  {
    infimum,  //!< `#inf`, below every other term.
    number,   //!< A 64-bit integer.
    constant, //!< A symbolic constant (`a`, `blue`), or the empty tuple `()`.
    string,   //!< A quoted string.
    function, //!< A function term `f(t1, ..., tn)` or a tuple `(t1, ..., tn)`, n >= 1.
    supremum, //!< `#sup`, above every other term.
  };

  namespace detail {

    //! \brief Mixes `v` into the hash `h` (never 0 for a non-zero start).
    [[nodiscard]] constexpr std::uint64_t mix(std::uint64_t h,
                                              std::uint64_t v) noexcept
    {
      h  = (h ^ v) * 0x9E3779B97F4A7C15ULL;
      h ^= h >> 32U;
      return h;
    }

    //! \brief `bits.at(k)`, in a constant expression too: Apple's libc++ has no constexpr `std::vector<bool>::at`.
    [[nodiscard]] constexpr bool bit_at(const std::vector<bool>& bits,
                                        std::size_t              k)
    {
      if (k >= bits.size()) {
        throw index_error("logical::asp: no such atom");
      }
      return bits[k];
    }

    //! \brief The hash of a string.
    [[nodiscard]] constexpr std::uint64_t hash_text(std::string_view text) noexcept
    {
      std::uint64_t h {0x84222325CBF29CE4ULL};
      for (const char c : text) {
        h = mix(h, static_cast<unsigned char>(c));
      }
      return h;
    }

    /*!
     * \brief An open-addressing set of ids keyed by 64-bit hashes; the caller confirms a candidate's content.
     *
     *        `find` walks the probe sequence of a hash and hands each id met to `same`, which compares contents (so
     *        a full 64-bit hash collision costs nothing but a comparison).
     */
    class id_table
    {
    public:

      //! \brief The id filed under `hash` that `same` accepts, or `no_symbol`.
      template <typename Same>
      [[nodiscard]] constexpr std::uint32_t find(std::uint64_t hash,
                                                 Same          same) const
      {
        const std::size_t mask {ids_.size() - 1};
        for (std::size_t s {static_cast<std::size_t>(hash) & mask}; ids_[s] != no_symbol; s = (s + 1) & mask) {
          if (same(ids_[s])) {
            return ids_[s];
          }
        }
        return no_symbol;
      }

      //! \brief Files `id` under `hash` (not checking for duplicates).
      constexpr void insert(std::uint64_t hash,
                            std::uint32_t id)
      {
        if (2 * (used_ + 1) > ids_.size()) {
          grow();
        }
        place(hash, id);
        ++used_;
      }

    private:

      constexpr void place(std::uint64_t hash,
                           std::uint32_t id)
      {
        const std::size_t mask {ids_.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(hash) & mask};
        while (ids_[s] != no_symbol) {
          s = (s + 1) & mask;
        }
        ids_[s]    = id;
        hashes_[s] = hash;
      }

      constexpr void grow()
      {
        std::vector<std::uint32_t>       old_ids    {std::move(ids_)};
        const std::vector<std::uint64_t> old_hashes {std::move(hashes_)};
        ids_.assign(2 * old_ids.size(), no_symbol);
        hashes_.assign(ids_.size(), 0);
        for (std::size_t k {0}; k < old_ids.size(); ++k) {
          if (old_ids[k] != no_symbol) {
            place(old_hashes[k], old_ids[k]);
          }
        }
      }

      std::vector<std::uint32_t> ids_    {std::vector<std::uint32_t>(16, no_symbol)};
      std::vector<std::uint64_t> hashes_ {std::vector<std::uint64_t>(16, 0)};
      std::size_t                used_   {0};
    };
  } // namespace detail

  /*!
   * \brief The store of ground terms: each distinct term once, named by a `symbol`.
   *
   *        Names (of constants and function symbols) and strings are interned apart, so comparing two names is
   *        comparing two ids when they are equal.
   */
  class symbol_store
  {
  public:

    constexpr symbol_store() = default;

    //! \brief The integer `value`.
    constexpr symbol number(std::int64_t value)
    {
      const std::uint64_t h {detail::mix(1, static_cast<std::uint64_t>(value))};
      const symbol        s {table_.find(h, [&](symbol c) {
                                           return entries_[c].kind == symbol_kind::number && entries_[c].value == value;
                                         })};
      return s != no_symbol ? s : add(h, {.kind = symbol_kind::number, .value = value});
    }

    //! \brief `#inf` (when `top` is false) or `#sup`.
    constexpr symbol extreme(bool top)
    {
      const symbol_kind   kind {top ? symbol_kind::supremum : symbol_kind::infimum};
      const std::uint64_t h    {detail::mix(top ? 5 : 4, 0)};
      const symbol        s    {table_.find(h, [&](symbol c) {
                                              return entries_[c].kind == kind;
                                            })};
      return s != no_symbol ? s : add(h, {.kind = kind});
    }

    //! \brief The constant `name` (the empty tuple `()` when `name` is empty).
    constexpr symbol constant(std::string_view name)
    {
      return function(name, {});
    }

    //! \brief The string `text` (unquoted, escapes already read).
    constexpr symbol string(std::string_view text)
    {
      const std::uint32_t n {intern(text)};
      const std::uint64_t h {detail::mix(2, n)};
      const symbol        s {table_.find(h, [&](symbol c) {
                                           return entries_[c].kind == symbol_kind::string && entries_[c].name == n;
                                         })};
      return s != no_symbol ? s : add(h, {.kind = symbol_kind::string, .name = n});
    }

    //! \brief The function term `name(args...)`, a constant when `args` is empty, a tuple when `name` is empty.
    constexpr symbol function(std::string_view        name,
                              std::span<const symbol> args)
    {
      const std::uint32_t n {intern(name)};
      std::uint64_t       h {detail::mix(3, n)};
      for (const symbol a : args) {
        h = detail::mix(h, a);
      }
      const symbol_kind kind {args.empty() ? symbol_kind::constant : symbol_kind::function};
      const symbol      s    {table_.find(h, [&](symbol c) {
                                            const entry& e {entries_[c]};
                                            if (e.kind != kind || e.name != n || e.size != args.size()) {
                                              return false;
                                            }
                                            for (std::size_t k {0}; k < args.size(); ++k) {
                                              if (arguments_[e.first + k] != args[k]) {
                                                return false;
                                              }
                                            }
                                            return true;
                                          })};
      if (s != no_symbol) {
        return s;
      }
      const auto first {static_cast<std::uint32_t>(arguments_.size())};
      arguments_.insert(arguments_.end(), args.begin(), args.end());
      return add(h, {.kind = kind, .name = n, .first = first, .size = static_cast<std::uint32_t>(args.size())});
    }

    //! \brief The number of distinct terms stored.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      return entries_.size();
    }

    //! \brief The kind of `s`.
    [[nodiscard]] constexpr symbol_kind kind(symbol s) const
    {
      return entries_.at(s).kind;
    }

    //! \brief The value of the integer `s` (0 for other kinds).
    [[nodiscard]] constexpr std::int64_t value(symbol s) const
    {
      return entries_.at(s).value;
    }

    //! \brief Whether `s` is an integer, its value then in `v` (one lookup instead of `kind` and `value`).
    [[nodiscard]] constexpr bool integer(symbol        s,
                                         std::int64_t& v) const
    {
      const entry& e {entries_.at(s)};
      v = e.value;
      return e.kind == symbol_kind::number;
    }

    //! \brief The name of the constant or function `s`, or the text of the string `s` (empty for other kinds).
    [[nodiscard]] constexpr std::string_view name(symbol s) const
    {
      const entry& e     {entries_.at(s)};
      const bool   named {e.kind == symbol_kind::constant || e.kind == symbol_kind::string || e.kind == symbol_kind::function};
      return named ? std::string_view {names_[e.name]} : std::string_view {};
    }

    //! \brief The interned id of the name or text of `s` (equal names have equal ids).
    [[nodiscard]] constexpr std::uint32_t name_id(symbol s) const
    {
      return entries_.at(s).name;
    }

    //! \brief The arguments of the function `s` (empty for other kinds).
    [[nodiscard]] constexpr std::span<const symbol> arguments(symbol s) const
    {
      const entry& e {entries_.at(s)};
      return std::span<const symbol> {arguments_}.subspan(e.first, e.size);
    }

    /*!
     * \brief The order of clingo: integers by value, then constants by name, then strings, then function terms by
     *        arity, name, and arguments from the first; a symbolic negation (`-a`, `-f(1)`) after every positive
     *        constant or function term.
     */
    [[nodiscard]] constexpr std::strong_ordering compare(symbol a,
                                                         symbol b) const
    {
      std::vector<std::pair<symbol, symbol>> pending {{a, b}};
      while (!pending.empty()) {
        const auto [x, y] {pending.back()};
        pending.pop_back();
        if (x == y) {
          continue;
        }
        const entry& ex {entries_.at(x)};
        const entry& ey {entries_.at(y)};
        if (ex.kind != ey.kind) {
          return ex.kind <=> ey.kind;
        }
        if (ex.kind == symbol_kind::number) {
          return ex.value <=> ey.value;
        }
        if (ex.kind != symbol_kind::string) {
          // A symbolic negation (`-a`, `-f(1)`) follows every positive term of its kind, whatever the arity.
          const bool nx {names_[ex.name].starts_with('-')};
          const bool ny {names_[ey.name].starts_with('-')};
          if (nx != ny) {
            return nx ? std::strong_ordering::greater : std::strong_ordering::less;
          }
        }
        if (ex.size != ey.size) {
          return ex.size <=> ey.size;
        }
        if (ex.name != ey.name) {
          return names_[ex.name] <=> names_[ey.name];
        }
        // Same function symbol: the arguments decide, the first one first.
        for (std::size_t k {ex.size}; k > 0; --k) {
          pending.emplace_back(arguments_[ex.first + k - 1], arguments_[ey.first + k - 1]);
        }
      }
      return std::strong_ordering::equal;
    }

    //! \brief `s` as clingo prints it: `-3`, `a`, `"text"` (with `\"`, `\\` and `\n` escaped), `f(1,b)`, `(1,)`.
    [[nodiscard]] constexpr std::string to_string(symbol s) const
    {
      std::string out;
      append(out, s);
      return out;
    }

    //! \brief Appends `s` to `out` as `to_string` spells it.
    constexpr void append(std::string& out,
                          symbol       s) const
    {
      // Frames (term, next argument); an argument index past the end closes the term.
      std::vector<std::pair<symbol, std::uint32_t>> frames {{s, 0}};
      while (!frames.empty()) {
        auto&        [t, k] {frames.back()};
        const entry& e      {entries_.at(t)};
        if (k == 0) {
          append_head(out, e);
          if (e.kind != symbol_kind::function) {
            frames.pop_back();
            continue;
          }
          out += '(';
        }
        if (k == e.size) {
          if (e.size == 1 && names_[e.name].empty()) {
            out += ',';
          }
          out += ')';
          frames.pop_back();
          continue;
        }
        if (k > 0) {
          out += ',';
        }
        ++k;
        frames.emplace_back(arguments_[e.first + k - 1], 0);
      }
    }

  private:

    struct entry
    {
      symbol_kind   kind  {symbol_kind::number};
      std::uint32_t name  {0}; //!< The interned name or string text.
      std::uint32_t first {0}; //!< The first argument in `arguments_`.
      std::uint32_t size  {0}; //!< The number of arguments.
      std::int64_t  value {0}; //!< The integer value.
    };

    constexpr symbol add(std::uint64_t h,
                         const entry&  e)
    {
      const auto s {static_cast<symbol>(entries_.size())};
      entries_.push_back(e);
      table_.insert(h, s);
      return s;
    }

    constexpr std::uint32_t intern(std::string_view text)
    {
      const std::uint64_t h  {detail::hash_text(text)};
      const std::uint32_t id {name_table_.find(h, [&](std::uint32_t c) {
                                                 return names_[c] == text;
                                               })};
      if (id != no_symbol) {
        return id;
      }
      const auto n {static_cast<std::uint32_t>(names_.size())};
      names_.emplace_back(text);
      name_table_.insert(h, n);
      return n;
    }

    constexpr void append_head(std::string& out,
                               const entry& e) const
    {
      if (e.kind == symbol_kind::number) {
        append_integer(out, e.value);
      }
      else if (e.kind == symbol_kind::infimum || e.kind == symbol_kind::supremum) {
        out += e.kind == symbol_kind::infimum ? "#inf" : "#sup";
      }
      else if (e.kind == symbol_kind::string) {
        out += '"';
        for (const char c : names_[e.name]) {
          if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
          }
          else if (c == '\n') {
            out += "\\n";
          }
          else {
            out += c;
          }
        }
        out += '"';
      }
      else {
        out += names_[e.name];
        if (e.kind == symbol_kind::constant && names_[e.name].empty()) {
          out += "()";
        }
      }
    }

    static constexpr void append_integer(std::string& out,
                                         std::int64_t value)
    {
      // The magnitude as unsigned, so that INT64_MIN prints too.
      std::uint64_t m {value < 0 ? 0U - static_cast<std::uint64_t>(value) : static_cast<std::uint64_t>(value)};
      std::string   digits;
      for (;;) {
        digits += static_cast<char>('0' + static_cast<int>(m % 10U));
        m      /= 10U;
        if (m == 0U) {
          break;
        }
      }
      if (value < 0) {
        out += '-';
      }
      out.append(digits.rbegin(), digits.rend());
    }

    std::vector<entry>       entries_;
    std::vector<symbol>      arguments_;
    std::vector<std::string> names_;
    detail::id_table         table_;
    detail::id_table         name_table_;
  };
} // namespace logical::asp

#endif // LOGICAL_ASP_SYMBOL_HPP

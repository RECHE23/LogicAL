/*!
 * \file term.hpp
 * \brief First-order terms: a symbol table interning atom and functor names, and `term_store`, an arena of atoms,
 *        integers, variables and compound terms referenced by `std::uint32_t` ids.
 *
 *        Its one key idea: a term is an index into one growing vector of cells, and the arguments of a compound
 *        term are a contiguous run of ids in a second vector. Creating a term only appends, so a store can be
 *        rolled back to an earlier `mark` (what a resolution engine does when it backtracks), and a block of
 *        cells built in one piece can be duplicated by relocation, which renames its variables apart for free.
 *        Variables are identified by their cell: two variables are the same exactly when their ids are equal.
 *        Bindings live outside the store (see `unify.hpp`), so a store never changes once a term is built.
 */
#ifndef LOGICAL_LOGIC_TERM_HPP
#define LOGICAL_LOGIC_TERM_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical::logic {

  //! \brief The id of a term in a `term_store`: the index of its cell.
  using term_id = std::uint32_t;

  //! \brief The id of a name in a `symbol_table`.
  using symbol_id = std::uint32_t;

  //! \brief The id no term or symbol has: an unbound variable's binding, an unnamed variable's name.
  inline constexpr std::uint32_t no_id {0xFFFFFFFFU};

  //! \brief The four kinds of term.
  enum class term_kind : std::uint8_t
  {
    atom,     //!< A constant symbol, `a` or `[]`.
    integer,  //!< A signed 64-bit integer.
    variable, //!< A logic variable, identified by its id.
    compound  //!< A functor applied to one or more arguments, `f(a, X)`.
  };

  namespace detail {

    //! \brief Appends the decimal digits of `value` to `out` (constant-evaluable, unlike `std::to_string`).
    constexpr void append_integer(std::string& out,
                                  std::int64_t value)
    {
      // Work on the magnitude as unsigned so that the most negative value has one.
      std::uint64_t magnitude  {value < 0 ? std::uint64_t {0} - static_cast<std::uint64_t>(value)
                                         : static_cast<std::uint64_t>(value)};
      char          digits[20] {};
      std::size_t   count      {0};
      digits[count++] = static_cast<char>('0' + static_cast<int>(magnitude % 10U));
      magnitude      /= 10U;
      while (magnitude != 0) {
        digits[count++] = static_cast<char>('0' + static_cast<int>(magnitude % 10U));
        magnitude      /= 10U;
      }
      if (value < 0) {
        out += '-';
      }
      while (count > 0) {
        out += digits[--count];
      }
    }

    //! \brief The decimal spelling of `value`.
    [[nodiscard]] constexpr std::string integer_string(std::int64_t value)
    {
      std::string out;
      append_integer(out, value);
      return out;
    }

    [[nodiscard]] constexpr bool is_lower(char c) noexcept
    {
      return c >= 'a' && c <= 'z';
    }

    [[nodiscard]] constexpr bool is_upper(char c) noexcept
    {
      return c >= 'A' && c <= 'Z';
    }

    [[nodiscard]] constexpr bool is_digit(char c) noexcept
    {
      return c >= '0' && c <= '9';
    }

    [[nodiscard]] constexpr bool is_alnum(char c) noexcept
    {
      return is_lower(c) || is_upper(c) || is_digit(c) || c == '_';
    }

    //! \brief Whether `c` is one of Prolog's symbol characters, which form atoms such as `=..` or `\+`.
    [[nodiscard]] constexpr bool is_symbol_char(char c) noexcept
    {
      return std::string_view {"+-*/\\^<>=~:.?@#&$"}.find(c) != std::string_view::npos;
    }

    //! \brief Whether the atom `name` reads back without quotes: a lowercase identifier, a run of symbol
    //!        characters, or one of `[]`, `!`, `;`, `{}`.
    [[nodiscard]] constexpr bool atom_needs_no_quotes(std::string_view name) noexcept
    {
      if (name.empty()) {
        return false;
      }
      if (name == "[]" || name == "!" || name == ";" || name == "{}") {
        return true;
      }
      if (is_lower(name.front())) {
        return std::ranges::all_of(name, is_alnum);
      }
      return std::ranges::all_of(name, is_symbol_char);
    }

    //! \brief Appends `name` as an atom that reads back as itself: quoted, with `'` and `\` escaped, when needed.
    constexpr void append_atom(std::string&     out,
                               std::string_view name)
    {
      if (atom_needs_no_quotes(name)) {
        out += name;
        return;
      }
      out += '\'';
      for (const char c : name) {
        if (c == '\'' || c == '\\') {
          out += '\\';
          out += c;
        }
        else if (c == '\n') {
          out += "\\n";
        }
        else if (c == '\t') {
          out += "\\t";
        }
        else {
          out += c;
        }
      }
      out += '\'';
    }
  } // namespace detail

  /*!
   * \brief Interns names: each distinct name gets one `symbol_id`, the ids dense from 0 in order of first interning.
   *
   *        Lookup is open addressing over a vector of ids (FNV-1a hash, linear probing, load at most one half).
   */
  class symbol_table
  {
  public:

    constexpr symbol_table() = default;

    /*!
     * \brief The id of `name`, interning it on first sight.
     * \param name Any byte string, empty included.
     * \return Its id.
     */
    constexpr symbol_id intern(std::string_view name)
    {
      if (2 * (names_.size() + 1) > slots_.size()) {
        grow();
      }
      const std::size_t slot {probe(name)};
      if (slots_[slot] != no_id) {
        return slots_[slot];
      }
      const auto id {static_cast<symbol_id>(names_.size())};
      names_.emplace_back(name);
      slots_[slot] = id;
      return id;
    }

    /*!
     * \brief The id of `name` if it was interned.
     * \param name The name looked up.
     * \return Its id, or nothing.
     */
    [[nodiscard]] constexpr std::optional<symbol_id> find(std::string_view name) const
    {
      if (slots_.empty()) {
        return std::nullopt;
      }
      const std::size_t slot {probe(name)};
      if (slots_[slot] == no_id) {
        return std::nullopt;
      }
      return slots_[slot];
    }

    /*!
     * \brief The name of symbol `id`.
     * \param id A symbol of this table.
     * \return Its name.
     * \throws std::out_of_range When `id` is not a symbol of this table.
     */
    [[nodiscard]] constexpr const std::string& name(symbol_id id) const
    {
      if (id >= names_.size()) {
        throw std::out_of_range("logical::logic::symbol_table: no such symbol");
      }
      return names_[id];
    }

    //! \brief The number of names interned.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      return names_.size();
    }

  private:

    [[nodiscard]] static constexpr std::uint64_t hash(std::string_view name) noexcept
    {
      std::uint64_t h {0xCBF29CE484222325ULL};
      for (const char c : name) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        h *= 0x100000001B3ULL;
      }
      return h;
    }

    //! \brief The slot holding `name`, or the empty slot where it would go; the table is never full.
    [[nodiscard]] constexpr std::size_t probe(std::string_view name) const
    {
      const std::size_t mask {slots_.size() - 1};
      std::size_t       slot {static_cast<std::size_t>(hash(name)) & mask};
      while (slots_[slot] != no_id && names_[slots_[slot]] != name) {
        slot = (slot + 1) & mask;
      }
      return slot;
    }

    constexpr void grow()
    {
      const std::size_t capacity {slots_.empty() ? std::size_t {16} : slots_.size() * 2};
      slots_.assign(capacity, no_id);
      const std::size_t mask     {capacity - 1};
      for (std::size_t id {0}; id < names_.size(); ++id) {
        std::size_t slot {static_cast<std::size_t>(hash(names_[id])) & mask};
        while (slots_[slot] != no_id) {
          slot = (slot + 1) & mask;
        }
        slots_[slot] = static_cast<symbol_id>(id);
      }
    }

    std::vector<std::string>   names_;
    std::vector<std::uint32_t> slots_;
  };

  class bindings;

  namespace detail {
    struct term_access;
  }

  /*!
   * \brief An append-only arena of terms with a symbol table, which can be rolled back to a `mark`.
   *
   *        Accessors take a term id of this store and throw `std::out_of_range` for any other id, and
   *        `std::invalid_argument` when the term is not of the kind the accessor reads.
   */
  class term_store
  {
  public:

    //! \brief The extent of a store at one moment, to roll it back to with `truncate`.
    struct mark
    {
      std::size_t cells {0}; //!< The number of term cells.
      std::size_t args  {0}; //!< The number of argument slots.

      [[nodiscard]] friend constexpr bool operator==(const mark&,
                                                     const mark&) noexcept = default;
    };

    //! \brief The id of the list constructor functor `'.'`, interned first by every store.
    static constexpr symbol_id dot_symbol {0};
    //! \brief The id of the empty list atom `[]`, interned second by every store.
    static constexpr symbol_id nil_symbol {1};

    //! \brief An empty store; its symbol table already holds `'.'` and `[]`.
    constexpr term_store()
    {
      (void)symbols_.intern(".");
      (void)symbols_.intern("[]");
    }

    //! \brief The symbol table (to intern names ahead of building terms).
    [[nodiscard]] constexpr symbol_table& symbols() noexcept
    {
      return symbols_;
    }

    //! \brief The symbol table.
    [[nodiscard]] constexpr const symbol_table& symbols() const noexcept
    {
      return symbols_;
    }

    /*!
     * \brief A new atom.
     * \param name Its name.
     * \return Its id.
     */
    constexpr term_id atom(std::string_view name)
    {
      return atom(symbols_.intern(name));
    }

    /*!
     * \brief A new atom.
     * \param symbol Its name, a symbol of this store.
     * \return Its id.
     * \throws std::out_of_range When `symbol` is not a symbol of this store.
     */
    constexpr term_id atom(symbol_id symbol)
    {
      check_symbol(symbol);
      return push_cell({.kind = term_kind::atom, .symbol = symbol, .arity = 0, .args = 0, .value = 0});
    }

    /*!
     * \brief A new integer.
     * \param value Its value.
     * \return Its id.
     */
    constexpr term_id integer(std::int64_t value)
    {
      return push_cell({.kind = term_kind::integer, .symbol = no_id, .arity = 0, .args = 0, .value = value});
    }

    /*!
     * \brief A new variable, distinct from every other.
     * \param name The name it prints with; empty for an unnamed one (printed `_G<id>`).
     * \return Its id.
     */
    constexpr term_id variable(std::string_view name = {})
    {
      const symbol_id symbol {name.empty() ? no_id : symbols_.intern(name)};
      return push_cell({.kind = term_kind::variable, .symbol = symbol, .arity = 0, .args = 0, .value = 0});
    }

    /*!
     * \brief A new compound term.
     * \param functor Its name.
     * \param args Its arguments, terms of this store; at least one.
     * \return Its id.
     * \throws std::invalid_argument When `args` is empty.
     * \throws std::out_of_range When an argument is not a term of this store.
     */
    constexpr term_id compound(std::string_view         functor,
                               std::span<const term_id> args)
    {
      return compound(symbols_.intern(functor), args);
    }

    /*!
     * \brief A new compound term.
     * \param functor Its name, a symbol of this store.
     * \param args Its arguments, terms of this store; at least one.
     * \return Its id.
     * \throws std::invalid_argument When `args` is empty.
     * \throws std::out_of_range When `functor` or an argument is not of this store.
     */
    constexpr term_id compound(symbol_id                functor,
                               std::span<const term_id> args)
    {
      check_symbol(functor);
      if (args.empty()) {
        throw std::invalid_argument("logical::logic::term_store: a compound term needs an argument");
      }
      for (const term_id a : args) {
        check_term(a);
      }
      const auto first {static_cast<std::uint32_t>(args_.size())};
      args_.insert(args_.end(), args.begin(), args.end());
      return push_cell({.kind   = term_kind::compound,
                        .symbol = functor,
                        .arity  = static_cast<std::uint32_t>(args.size()),
                        .args   = first,
                        .value  = 0});
    }

    /*!
     * \brief A new list `[e1, …, en | tail]`, built of `'.'/2` cells.
     * \param elements Its elements, terms of this store.
     * \param tail Its tail; `no_id` (the default) for the empty list.
     * \return Its id (a new empty list when both are empty).
     * \throws std::out_of_range When an element or the tail is not a term of this store.
     */
    constexpr term_id list(std::span<const term_id> elements,
                           term_id                  tail = no_id)
    {
      term_id rest {tail == no_id ? atom(nil_symbol) : tail};
      check_term(rest);
      for (std::size_t k {elements.size()}; k > 0; --k) {
        const term_id pair[2] {elements[k - 1], rest};
        rest = compound(dot_symbol, pair);
      }
      return rest;
    }

    //! \brief The number of terms (cells); the ids are `0 … size() - 1`.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      return cells_.size();
    }

    //! \brief The present extent, to `truncate` back to.
    [[nodiscard]] constexpr mark top() const noexcept
    {
      return {.cells = cells_.size(), .args = args_.size()};
    }

    /*!
     * \brief Removes every term created after `m` was taken; their ids become invalid.
     * \param m An extent no larger than the present one.
     * \throws std::out_of_range When `m` is past the present extent.
     */
    constexpr void truncate(const mark& m)
    {
      if (m.cells > cells_.size() || m.args > args_.size()) {
        throw std::out_of_range("logical::logic::term_store: truncation past the end");
      }
      cells_.resize(m.cells);
      args_.resize(m.args);
    }

    //! \brief The kind of term `t`.
    [[nodiscard]] constexpr term_kind kind(term_id t) const
    {
      return cell_of(t).kind;
    }

    //! \brief Whether `t` is an atom.
    [[nodiscard]] constexpr bool is_atom(term_id t) const
    {
      return kind(t) == term_kind::atom;
    }

    //! \brief Whether `t` is an integer.
    [[nodiscard]] constexpr bool is_integer(term_id t) const
    {
      return kind(t) == term_kind::integer;
    }

    //! \brief Whether `t` is a variable.
    [[nodiscard]] constexpr bool is_variable(term_id t) const
    {
      return kind(t) == term_kind::variable;
    }

    //! \brief Whether `t` is a compound term.
    [[nodiscard]] constexpr bool is_compound(term_id t) const
    {
      return kind(t) == term_kind::compound;
    }

    /*!
     * \brief The name symbol of an atom or a compound term's functor, or a variable's name (`no_id` when unnamed).
     * \throws std::invalid_argument When `t` is an integer.
     */
    [[nodiscard]] constexpr symbol_id symbol(term_id t) const
    {
      const cell& c {cell_of(t)};
      if (c.kind == term_kind::integer) {
        throw std::invalid_argument("logical::logic::term_store: an integer has no symbol");
      }
      return c.symbol;
    }

    /*!
     * \brief The name of an atom, of a compound term's functor or of a variable (empty when unnamed).
     * \throws std::invalid_argument When `t` is an integer.
     */
    [[nodiscard]] constexpr std::string_view name(term_id t) const
    {
      const symbol_id s {symbol(t)};
      return s == no_id ? std::string_view {} : std::string_view {symbols_.name(s)};
    }

    //! \brief The number of arguments: positive for a compound term, 0 for any other.
    [[nodiscard]] constexpr std::size_t arity(term_id t) const
    {
      return cell_of(t).arity;
    }

    /*!
     * \brief Argument `i` (from 0) of a compound term.
     * \throws std::invalid_argument When `t` is not compound.
     * \throws std::out_of_range When `i` is not below its arity.
     */
    [[nodiscard]] constexpr term_id arg(term_id     t,
                                        std::size_t i) const
    {
      const cell& c {cell_of(t)};
      if (c.kind != term_kind::compound) {
        throw std::invalid_argument("logical::logic::term_store: not a compound term");
      }
      if (i >= c.arity) {
        throw std::out_of_range("logical::logic::term_store: argument index out of range");
      }
      return args_[c.args + i];
    }

    /*!
     * \brief The arguments of a compound term (empty for any other term); valid until the store grows.
     */
    [[nodiscard]] constexpr std::span<const term_id> args(term_id t) const
    {
      const cell& c {cell_of(t)};
      return std::span<const term_id> {args_}.subspan(c.args, c.arity);
    }

    /*!
     * \brief The value of an integer.
     * \throws std::invalid_argument When `t` is not an integer.
     */
    [[nodiscard]] constexpr std::int64_t value(term_id t) const
    {
      const cell& c {cell_of(t)};
      if (c.kind != term_kind::integer) {
        throw std::invalid_argument("logical::logic::term_store: not an integer");
      }
      return c.value;
    }

    /*!
     * \brief Whether `a` and `b` are the same term: same atoms and integers, the same variables (by id), the same
     *        functors over equal arguments. Bindings are not followed.
     */
    [[nodiscard]] constexpr bool equal(term_id a,
                                       term_id b) const
    {
      check_term(a);
      check_term(b);
      std::vector<std::pair<term_id, term_id>> pending {{a, b}};
      while (!pending.empty()) {
        const auto [x, y] {pending.back()};
        pending.pop_back();
        if (x == y) {
          continue;
        }
        const cell& cx {cells_[x]};
        const cell& cy {cells_[y]};
        if (!same_functor(cx, cy) || cx.kind == term_kind::variable) {
          return false;
        }
        for (std::uint32_t k {0}; k < cx.arity; ++k) {
          pending.emplace_back(args_[cx.args + k], args_[cy.args + k]);
        }
      }
      return true;
    }

    /*!
     * \brief The distinct variables of `t`, in order of first occurrence (left to right, depth first).
     */
    [[nodiscard]] constexpr std::vector<term_id> variables(term_id t) const
    {
      check_term(t);
      std::vector<term_id> found;
      std::vector<term_id> pending {t};
      while (!pending.empty()) {
        const term_id x {pending.back()};
        pending.pop_back();
        const cell& c   {cells_[x]};
        if (c.kind == term_kind::variable) {
          bool seen {false};
          for (const term_id v : found) {
            seen = seen || v == x;
          }
          if (!seen) {
            found.push_back(x);
          }
        }
        for (std::uint32_t k {c.arity}; k > 0; --k) {
          pending.push_back(args_[c.args + k - 1]);
        }
      }
      return found;
    }

    //! \brief Whether `t` holds no variable.
    [[nodiscard]] constexpr bool is_ground(term_id t) const
    {
      return variables(t).empty();
    }

    /*!
     * \brief A copy of `t` with every variable replaced by a fresh one (same name), its cells contiguous: the
     *        renaming apart of resolution.
     * \param t A term of this store.
     * \return The copy's id; the copy occupies the cells and argument slots appended by this call.
     */
    constexpr term_id rename(term_id t)
    {
      check_term(t);
      std::vector<term_id> var_from;
      std::vector<term_id> var_to;
      // First pass: allocate the copy's cells in pre-order, remembering the source of each.
      std::vector<term_id> source;
      std::vector<term_id> pending {t};
      while (!pending.empty()) {
        const term_id x {pending.back()};
        pending.pop_back();
        source.push_back(x);
        const cell& c {cells_[x]};
        for (std::uint32_t k {c.arity}; k > 0; --k) {
          pending.push_back(args_[c.args + k - 1]);
        }
      }
      // Second pass: emit the cells. A variable met again maps to the copy made at its first occurrence.
      std::vector<term_id> image(source.size(), no_id);
      for (std::size_t k {0}; k < source.size(); ++k) {
        const cell c {cells_[source[k]]};
        if (c.kind == term_kind::variable) {
          std::size_t found {var_from.size()};
          for (std::size_t j {0}; j < var_from.size(); ++j) {
            if (var_from[j] == source[k]) {
              found = j;
            }
          }
          if (found < var_from.size()) {
            image[k] = var_to[found];
            continue;
          }
          var_from.push_back(source[k]);
          var_to.push_back(push_cell(c));
          image[k] = var_to.back();
          continue;
        }
        image[k] = push_cell(c);
      }
      // Third pass: the argument slots, in the same pre-order, pointing at the images. The children of node k
      // are found by skipping whole subtrees, so the size of each subtree is computed first.
      std::vector<std::size_t> extent(source.size(), 1);
      for (std::size_t k {source.size()}; k > 0; --k) {
        const cell& c     {cells_[source[k - 1]]};
        std::size_t child {k};
        for (std::uint32_t a {0}; a < c.arity; ++a) {
          extent[k - 1] += extent[child];
          child         += extent[child];
        }
      }
      for (std::size_t k {0}; k < source.size(); ++k) {
        const cell& c {cells_[source[k]]};
        if (c.kind != term_kind::compound) {
          continue;
        }
        cell& out         {cells_[image[k]]};
        out.args = static_cast<std::uint32_t>(args_.size());
        std::size_t child {k + 1};
        for (std::uint32_t a {0}; a < c.arity; ++a) {
          args_.push_back(image[child]);
          child += extent[child];
        }
      }
      return image.front();
    }

    /*!
     * \brief Appends a copy of the cells and argument slots between two marks, every reference into that block
     *        moved by the same offset: the copy of a self-contained block (such as one `rename` produced) with its
     *        variables renamed apart.
     * \param from The start of the block.
     * \param to Its end.
     * \return The amount added to the id of every cell of the block.
     * \throws std::out_of_range When the marks are not an ordered extent of this store.
     */
    constexpr term_id relocate(const mark& from,
                               const mark& to)
    {
      if (from.cells > to.cells || from.args > to.args || to.cells > cells_.size() || to.args > args_.size()) {
        throw std::out_of_range("logical::logic::term_store: bad block");
      }
      const auto        cell_offset {static_cast<term_id>(cells_.size() - from.cells)};
      const auto        arg_offset  {static_cast<std::uint32_t>(args_.size() - from.args)};
      const std::size_t old_cells   {cells_.size()};
      const std::size_t old_args    {args_.size()};
      cells_.resize(old_cells + (to.cells - from.cells));
      std::copy(cells_.begin() + static_cast<std::ptrdiff_t>(from.cells),
                cells_.begin() + static_cast<std::ptrdiff_t>(to.cells),
                cells_.begin() + static_cast<std::ptrdiff_t>(old_cells));
      for (std::size_t k {old_cells}; k < cells_.size(); ++k) {
        if (cells_[k].kind == term_kind::compound) {
          cells_[k].args += arg_offset;
        }
      }
      // An argument slot names an older cell: one past the block's end would be younger than the slot itself.
      const auto low {static_cast<term_id>(from.cells)};
      args_.resize(old_args + (to.args - from.args));
      std::copy(args_.begin() + static_cast<std::ptrdiff_t>(from.args),
                args_.begin() + static_cast<std::ptrdiff_t>(to.args),
                args_.begin() + static_cast<std::ptrdiff_t>(old_args));
      for (std::size_t k {old_args}; k < args_.size(); ++k) {
        if (args_[k] >= low) {
          args_[k] += cell_offset;
        }
      }
      return cell_offset;
    }

    /*!
     * \brief `t` printed in canonical syntax: functional notation (`+(1,2)`), lists as `[a,b|T]`, atoms quoted
     *        where needed, named variables by name and unnamed ones as `_G<id>`. Bindings are not followed.
     */
    [[nodiscard]] constexpr std::string to_string(term_id t) const;

    /*!
     * \brief `t` printed as `to_string(t)` does, its bound variables replaced by their values.
     * \param t A term of this store.
     * \param binds Bindings of this store's variables.
     * \return The text; a cycle through bindings prints as `...` where it closes.
     */
    [[nodiscard]] constexpr std::string to_string(term_id         t,
                                                  const bindings& binds) const;

    //! \brief Throws `std::out_of_range` unless `t` is a term of this store.
    constexpr void check_term(term_id t) const
    {
      if (t >= cells_.size()) {
        throw std::out_of_range("logical::logic::term_store: no such term");
      }
    }

  private:

    struct cell
    {
      term_kind     kind   {term_kind::atom};
      symbol_id     symbol {no_id};
      std::uint32_t arity  {0};
      std::uint32_t args   {0};
      std::int64_t  value  {0};
    };

    [[nodiscard]] static constexpr bool same_functor(const cell& a,
                                                     const cell& b) noexcept
    {
      if (a.kind != b.kind) {
        return false;
      }
      if (a.kind == term_kind::integer) {
        return a.value == b.value;
      }
      return a.symbol == b.symbol && a.arity == b.arity;
    }

    constexpr term_id push_cell(const cell& c)
    {
      cells_.push_back(c);
      return static_cast<term_id>(cells_.size() - 1);
    }

    [[nodiscard]] constexpr const cell& cell_of(term_id t) const
    {
      check_term(t);
      return cells_[t];
    }

    constexpr void check_symbol(symbol_id s) const
    {
      if (s >= symbols_.size()) {
        throw std::out_of_range("logical::logic::term_store: no such symbol");
      }
    }

    symbol_table          symbols_;
    std::vector<cell>     cells_;
    std::vector<term_id>  args_;

    friend struct detail::term_access;
  };

  namespace detail {
    //! \brief Unchecked access for engine internals after validating the term id at the API boundary.
    struct term_access
    {
      [[nodiscard]] static constexpr const auto& cell(const term_store& store,
                                                      term_id           id) noexcept
      {
        return store.cells_[id];
      }

      [[nodiscard]] static constexpr std::span<const term_id> args(const term_store& store,
                                                                   term_id           id) noexcept
      {
        const auto& c {store.cells_[id]};
        return std::span<const term_id> {store.args_}.subspan(c.args, c.arity);
      }
    };
  } // namespace detail

  /*!
   * \brief Bindings of variables to terms, with a trail to undo them: the state of a unification or a proof.
   *
   *        Bindings are kept apart from the store so that the store's terms never change. A binding is undone by
   *        rolling the trail back to an earlier size (`undo`), in last-in first-out order.
   */
  class bindings
  {
  public:

    constexpr bindings() = default;

    /*!
     * \brief The end of the chain of bindings from `t`: `t` itself unless it is a bound variable.
     */
    [[nodiscard]] constexpr term_id deref(term_id t) const noexcept
    {
      while (t < value_.size() && value_[t] != no_id) {
        t = value_[t];
      }
      return t;
    }

    //! \brief The term variable `v` is bound to, or `no_id`.
    [[nodiscard]] constexpr term_id value(term_id v) const noexcept
    {
      return v < value_.size() ? value_[v] : no_id;
    }

    /*!
     * \brief Binds the unbound variable `v` to `t`, and records it on the trail.
     * \throws std::invalid_argument When `v` is already bound.
     */
    constexpr void bind(term_id v,
                        term_id t)
    {
      if (v >= value_.size()) {
        value_.resize(static_cast<std::size_t>(v) + 1 + (value_.size() / 2), no_id);
      }
      if (value_[v] != no_id) {
        throw std::invalid_argument("logical::logic::bindings: variable already bound");
      }
      value_[v] = t;
      trail_.push_back(v);
    }

    //! \brief The number of bindings made and not undone: a point to `undo` back to.
    [[nodiscard]] constexpr std::size_t trail_size() const noexcept
    {
      return trail_.size();
    }

    /*!
     * \brief Undoes the bindings made since the trail had `size` entries.
     * \throws std::out_of_range When `size` is past the trail's present size.
     */
    constexpr void undo(std::size_t size)
    {
      if (size > trail_.size()) {
        throw std::out_of_range("logical::logic::bindings: undo past the trail");
      }
      while (trail_.size() > size) {
        value_[trail_.back()] = no_id;
        trail_.pop_back();
      }
    }

    //! \brief The variables bound, oldest first.
    [[nodiscard]] constexpr const std::vector<term_id>& trail() const noexcept
    {
      return trail_;
    }

  private:

    std::vector<term_id> value_;
    std::vector<term_id> trail_;
  };

  namespace detail {

    /*!
     * \brief Writes `t` in canonical syntax, every term seen through `deref`.
     *
     *        With a `naming` vector, variables print as `_0`, `_1`, … in the order they are first met across every
     *        call sharing that vector (the canonical form of an answer); without, by name or as `_G<id>`. With
     *        `binds`, bound variables are replaced by their values.
     */
    [[nodiscard]] constexpr std::string write_term(const term_store&     store,
                                                   term_id               t,
                                                   const bindings      * binds,
                                                   std::vector<term_id>* naming)
    {
      auto deref = [binds](term_id x) { return binds == nullptr ? x : binds->deref(x); };
      enum class step : std::uint8_t { term, list_rest, text, leave };
      struct item
      {
        step             what;
        term_id          t;
        std::string_view text;
      };
      std::string       out;
      std::vector<item> pending {{step::term, t, {}}};
      std::vector<bool> open; // compound cells being written: a binding cycle closes on one of them
      auto              enter = [&](term_id c) {
                                  if (open.size() <= c) {
                                    open.resize(static_cast<std::size_t>(c) + 1, false);
                                  }
                                  const bool was {open[c]};
                                  open[c] = true;
                                  return !was;
                                };
      while (!pending.empty()) {
        const item it {pending.back()};
        pending.pop_back();
        if (it.what == step::text) {
          out += it.text;
          continue;
        }
        if (it.what == step::leave) {
          open[it.t] = false;
          continue;
        }
        const term_id x {deref(it.t)};
        if (it.what == step::list_rest) {
          if (store.is_compound(x) && store.symbol(x) == term_store::dot_symbol && store.arity(x) == 2) {
            if (!enter(x)) {
              out += "|...]";
              continue;
            }
            out += ',';
            pending.push_back({step::leave, x, {}});
            pending.push_back({step::list_rest, store.arg(x, 1), {}});
            pending.push_back({step::term, store.arg(x, 0), {}});
          }
          else if (store.is_atom(x) && store.symbol(x) == term_store::nil_symbol) {
            out += ']';
          }
          else {
            out += '|';
            pending.push_back({step::text, 0, "]"});
            pending.push_back({step::term, x, {}});
          }
          continue;
        }
        switch (store.kind(x)) {
          case term_kind::atom:
            append_atom(out, store.name(x));
            break;
          case term_kind::integer:
            append_integer(out, store.value(x));
            break;
          case term_kind::variable:
            if (naming != nullptr) {
              std::size_t index {naming->size()};
              for (std::size_t k {0}; k < naming->size(); ++k) {
                if ((*naming)[k] == x) {
                  index = k;
                }
              }
              if (index == naming->size()) {
                naming->push_back(x);
              }
              out += '_';
              append_integer(out, static_cast<std::int64_t>(index));
            }
            else if (store.symbol(x) != no_id) {
              out += store.name(x);
            }
            else {
              out += "_G";
              append_integer(out, static_cast<std::int64_t>(x));
            }
            break;
          default: // compound
            if (!enter(x)) {
              out += "...";
              break;
            }
            pending.push_back({step::leave, x, {}});
            if (store.symbol(x) == term_store::dot_symbol && store.arity(x) == 2) {
              out += '[';
              pending.push_back({step::list_rest, store.arg(x, 1), {}});
              pending.push_back({step::term, store.arg(x, 0), {}});
              break;
            }
            append_atom(out, store.name(x));
            out += '(';
            pending.push_back({step::text, 0, ")"});
            for (std::size_t k {store.arity(x)}; k > 0; --k) {
              pending.push_back({step::term, store.arg(x, k - 1), {}});
              if (k > 1) {
                pending.push_back({step::text, 0, ","});
              }
            }
            break;
        }
      }
      return out;
    }
  } // namespace detail

  constexpr std::string term_store::to_string(term_id t) const
  {
    check_term(t);
    return detail::write_term(*this, t, nullptr, nullptr);
  }

  constexpr std::string term_store::to_string(term_id         t,
                                              const bindings& binds) const
  {
    check_term(t);
    return detail::write_term(*this, t, &binds, nullptr);
  }
} // namespace logical::logic

#endif // LOGICAL_LOGIC_TERM_HPP

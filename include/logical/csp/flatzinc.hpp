/*!
 * \file flatzinc.hpp
 * \brief A header-only, `constexpr`, iterative FlatZinc 1.6 reader that builds a `logical::csp::model` and its output
 *        specification from FlatZinc text, and formats solutions back to standard FlatZinc output.
 *
 *        Its one key idea: FlatZinc 1.6 declarations, constraints and the `solve` item are LL(1) with bounded nesting
 *        except for annotations, so a single-token-lookahead parser with an iterative annotation skipper and an
 *        open-addressing `constexpr` symbol table reads arbitrarily large models in linear time without recursion.
 *        Search annotations on `solve` (and solver-specific annotations on declarations and constraints) are parsed
 *        and ignored; `output_var` and `output_array` annotations are recorded in declaration order.
 *
 *        Supported constraints:
 *        - Integer linear: `int_lin_eq`, `int_lin_le`, `int_lin_ne` with `_reif` and `_imp` variants;
 *          `bool_lin_eq`, `bool_lin_le`.
 *        - Integer comparisons: `int_eq`, `int_ne`, `int_le`, `int_lt` with `_reif` and `_imp` variants.
 *        - Integer arithmetic: `int_plus`, `int_times`, `int_abs`, `int_min`, `int_max`.
 *        - Booleans: `bool2int`, `bool_clause`, `bool_eq`/`bool_le`/`bool_lt` (+ `_reif`, `_imp`), `bool_not`,
 *          `bool_and`, `bool_or`, `bool_xor` (2- and 3-argument, plus `bool_xor_reif`), `array_bool_and`,
 *          `array_bool_or`.
 *        - Element: `array_int_element`, `array_bool_element`, `array_var_int_element`, `array_var_bool_element`.
 *        - Constant-set membership: `set_in`, `set_in_reif`.
 *        - LogicAL globals: `logical_all_different_int`, `logical_table_int`, `logical_table_bool`,
 *          `logical_array_int_minimum` (`array_int_minimum`), `logical_array_int_maximum` (`array_int_maximum`).
 *        Any other constraint throws `parse_error` naming it.
 */
#ifndef LOGICAL_CSP_FLATZINC_HPP
#define LOGICAL_CSP_FLATZINC_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "domain.hpp"
#include "model.hpp"
#include "search.hpp"

namespace logical::csp {

  namespace detail {

    //! \brief Appends the decimal representation of \p value to \p out.
    constexpr void fzn_append_int(std::string& out,
                                  std::int64_t value)
    {
      if (value < 0) {
        out += '-';
      }
      std::uint64_t mag {value < 0 ? std::uint64_t {0} - static_cast<std::uint64_t>(value)
                                   : static_cast<std::uint64_t>(value)};
      if (mag == 0U) {
        out += '0';
        return;
      }
      std::array<char, 20> digits {};
      std::size_t          count  {0};
      while (mag != 0U) {
        digits[count] = static_cast<char>('0' + static_cast<int>(mag % 10U));
        ++count;
        mag /= 10U;
      }
      while (count > 0U) {
        --count;
        out += digits[count];
      }
    }

    //! \brief Formats a FlatZinc error message with its 1-based line and column.
    [[nodiscard]] constexpr std::string fzn_error_text(std::string_view message,
                                                       std::size_t      line,
                                                       std::size_t      column)
    {
      std::string out {"line "};
      fzn_append_int(out, static_cast<std::int64_t>(line));
      out += ", column ";
      fzn_append_int(out, static_cast<std::int64_t>(column));
      out += ": ";
      out += message;
      return out;
    }
  } // namespace detail

  /*!
   * \brief A FlatZinc syntax, type, or unsupported-constraint error, carrying its 1-based line and column.
   */
  class parse_error : public std::invalid_argument
  {
  public:

    /*!
     * \brief Constructs an error at \p line, \p column.
     * \param message Description of what failed.
     * \param line    1-based line number.
     * \param column  1-based column number in bytes.
     */
    parse_error(const std::string& message,
                std::size_t        line,
                std::size_t        column)
      : std::invalid_argument(detail::fzn_error_text(message, line, column)),
        line_ {line}, column_ {column}
    {}

    //! \brief The 1-based line number where the error occurred.
    [[nodiscard]] std::size_t line() const noexcept
    {
      return line_;
    }

    //! \brief The 1-based column number where the error occurred.
    [[nodiscard]] std::size_t column() const noexcept
    {
      return column_;
    }

  private:

    std::size_t line_;
    std::size_t column_;
  };

  //! \brief One scalar element in a FlatZinc output item: either a model variable or a fixed constant.
  struct fzn_output_elem
  {
    var          variable {};      //!< The model variable (meaningful when `is_var` is true).
    std::int64_t constant {0};     //!< The constant value, 0 or 1 for Booleans (when `is_var` is false).
    bool         is_var   {false}; //!< Whether the value comes from the solver's solution vector.
  };

  //! \brief One variable or array annotated with `:: output_var` or `:: output_array(...)`.
  struct fzn_output
  {
    std::string                                        name;             //!< The FlatZinc identifier.
    bool                                               is_bool  {false}; //!< True for Boolean outputs.
    bool                                               is_array {false}; //!< True for `output_array`, false for `output_var`.
    std::vector<std::pair<std::int64_t, std::int64_t>> dims;             //!< Index ranges `[lo, hi]` per dimension.
    std::vector<fzn_output_elem>                       elements;         //!< Flattened output elements in row-major order.
  };

  //! \brief A parsed FlatZinc problem: the constraint model together with its output and search specifications.
  struct fzn_problem
  {
    ::logical::csp::model     model;         //!< The built constraint model.
    std::vector<fzn_output>   outputs;       //!< Items marked `output_var` or `output_array`, in declaration order.
    std::vector<var>          decision_vars; //!< Declared variables not annotated `is_defined_var`, in declaration order.
    std::vector<branch_group> search_groups; //!< Search groups parsed from `solve` annotations (`int_search`, `bool_search`, `seq_search`).
  };

  namespace detail {

    //! \brief A finite integer set stored as sorted, merged, disjoint closed intervals `[lo, hi]`.
    using fzn_int_set = std::vector<std::pair<std::int64_t, std::int64_t>>;

    //! \brief Sentinel index for an empty slot in `fzn_symbol_table`.
    inline constexpr std::size_t fzn_no_slot {~std::size_t {0}};

    //! \brief Throws `parse_error` with \p message at \p line, \p column.
    [[noreturn]] inline void fzn_fail(std::string_view message,
                                      std::size_t      line,
                                      std::size_t      column)
    {
      throw parse_error(std::string {message}, line, column);
    }

    //! \brief Builds a canonical `fzn_int_set` from an arbitrary list of integer values.
    [[nodiscard]] constexpr fzn_int_set make_fzn_int_set(std::vector<std::int64_t> values)
    {
      fzn_int_set out;
      if (values.empty()) {
        return out;
      }
      std::ranges::sort(values);
      std::int64_t lo {values.front()};
      std::int64_t hi {values.front()};
      for (std::size_t i {1}; i < values.size(); ++i) {
        const std::int64_t v {values[i]};
        if (v > hi) {
          if (v - 1 == hi) {
            hi = v;
          }
          else {
            out.emplace_back(lo, hi);
            lo = v;
            hi = v;
          }
        }
      }
      out.emplace_back(lo, hi);
      return out;
    }

    //! \brief Whether \p value belongs to the sorted disjoint interval set \p s.
    [[nodiscard]] constexpr bool fzn_set_contains(const fzn_int_set& s,
                                                  std::int64_t       value) noexcept
    {
      return std::ranges::any_of(s, [value](const auto& iv) { return value >= iv.first && value <= iv.second; });
    }

    //! \brief A `constexpr` open-addressing hash table mapping identifier slices to dense indices.
    class fzn_symbol_table
    {
    public:

      constexpr fzn_symbol_table() : slots_(8, slot {})
      {}

      //! \brief Looks up \p key; returns `fzn_no_slot` when absent.
      [[nodiscard]] constexpr std::size_t find(std::string_view key) const noexcept
      {
        const std::size_t mask {slots_.size() - 1U};
        std::size_t       pos  {static_cast<std::size_t>(hash_sv(key)) & mask};
        while (slots_[pos].value != fzn_no_slot) {
          if (slots_[pos].key == key) {
            return slots_[pos].value;
          }
          pos = (pos + 1U) & mask;
        }
        return fzn_no_slot;
      }

      //! \brief Inserts `key -> value`; returns false without modifying the table if \p key already exists.
      constexpr bool insert(std::string_view key,
                            std::size_t      value)
      {
        if ((count_ + 1U) * 2U > slots_.size()) {
          grow();
        }
        const std::size_t mask {slots_.size() - 1U};
        std::size_t       pos  {static_cast<std::size_t>(hash_sv(key)) & mask};
        while (slots_[pos].value != fzn_no_slot) {
          if (slots_[pos].key == key) {
            return false;
          }
          pos = (pos + 1U) & mask;
        }
        slots_[pos] = slot {.key = key, .value = value};
        ++count_;
        return true;
      }

    private:

      struct slot
      {
        std::string_view key;
        std::size_t      value {fzn_no_slot};
      };

      [[nodiscard]] static constexpr std::uint64_t hash_sv(std::string_view s) noexcept
      {
        std::uint64_t h {14695981039346656037ULL};
        for (const char ch : s) {
          h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
          h *= 1099511628211ULL;
        }
        return h;
      }

      constexpr void grow()
      {
        const std::vector<slot> old  {std::move(slots_)};
        const std::size_t       next {old.size() * 2U};
        slots_.assign(next, slot {});
        const std::size_t mask       {next - 1U};
        for (const slot& entry : old) {
          if (entry.value != fzn_no_slot) {
            std::size_t pos {static_cast<std::size_t>(hash_sv(entry.key)) & mask};
            while (slots_[pos].value != fzn_no_slot) {
              pos = (pos + 1U) & mask;
            }
            slots_[pos] = entry;
          }
        }
      }

      std::vector<slot> slots_;
      std::size_t       count_ {0};
    };

    //! \brief FlatZinc token kinds.
    enum class fzn_tok_kind : std::uint8_t
    {
      eof,
      ident,
      integer,
      float_lit,
      string_lit,
      colon_colon,
      dot_dot,
      colon,
      semi,
      comma,
      eq,
      lparen,
      rparen,
      lbracket,
      rbracket,
      lbrace,
      rbrace,
    };

    //! \brief One lexed FlatZinc token.
    struct fzn_token
    {
      fzn_tok_kind     kind    {fzn_tok_kind::eof};
      std::string_view text;
      std::int64_t     integer {0};
      std::size_t      line    {1};
      std::size_t      column  {1};
    };

    //! \brief Iterative FlatZinc lexer producing tokens as slices into the source text.
    class fzn_lexer
    {
    public:

      constexpr explicit fzn_lexer(std::string_view text) noexcept : text_ {text}
      {}

      //! \brief Returns the next token (`eof` repeatedly once input is exhausted).
      [[nodiscard]] constexpr fzn_token next()
      {
        skip_layout();
        fzn_token tok;
        tok.line   = line_;
        tok.column = column_;
        if (pos_ == text_.size()) {
          return tok;
        }
        const std::size_t start {pos_};
        const char        c     {text_[pos_]};
        if (is_ident_start(c)) {
          while (pos_ < text_.size() && is_ident_char(text_[pos_])) {
            advance();
          }
          tok.kind = fzn_tok_kind::ident;
          tok.text = text_.substr(start, pos_ - start);
          return tok;
        }
        if (c == '-' || is_digit(c)) {
          return lex_number(tok);
        }
        if (c == '"') {
          return lex_string(tok);
        }
        if (c == ':') {
          advance();
          if (pos_ < text_.size() && text_[pos_] == ':') {
            advance();
            tok.kind = fzn_tok_kind::colon_colon;
          }
          else {
            tok.kind = fzn_tok_kind::colon;
          }
          tok.text = text_.substr(start, pos_ - start);
          return tok;
        }
        if (c == '.') {
          advance();
          if (pos_ < text_.size() && text_[pos_] == '.') {
            advance();
            tok.kind = fzn_tok_kind::dot_dot;
            tok.text = text_.substr(start, pos_ - start);
            return tok;
          }
          fzn_fail("expected '..'", tok.line, tok.column);
        }
        advance();
        tok.text = text_.substr(start, 1);
        switch (c) {
          case ';':
            tok.kind = fzn_tok_kind::semi;
            return tok;
          case ',':
            tok.kind = fzn_tok_kind::comma;
            return tok;
          case '=':
            tok.kind = fzn_tok_kind::eq;
            return tok;
          case '(':
            tok.kind = fzn_tok_kind::lparen;
            return tok;
          case ')':
            tok.kind = fzn_tok_kind::rparen;
            return tok;
          case '[':
            tok.kind = fzn_tok_kind::lbracket;
            return tok;
          case ']':
            tok.kind = fzn_tok_kind::rbracket;
            return tok;
          case '{':
            tok.kind = fzn_tok_kind::lbrace;
            return tok;
          case '}':
            tok.kind = fzn_tok_kind::rbrace;
            return tok;
          default:
            fzn_fail("unexpected character", tok.line, tok.column);
        }
      }

    private:

      [[nodiscard]] static constexpr bool is_digit(char c) noexcept
      {
        return c >= '0' && c <= '9';
      }

      [[nodiscard]] static constexpr bool is_ident_start(char c) noexcept
      {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
      }

      [[nodiscard]] static constexpr bool is_ident_char(char c) noexcept
      {
        return is_ident_start(c) || is_digit(c);
      }

      constexpr void advance() noexcept
      {
        if (text_[pos_] == '\n') {
          ++line_;
          column_ = 1;
        }
        else {
          ++column_;
        }
        ++pos_;
      }

      constexpr void skip_layout() noexcept
      {
        while (pos_ < text_.size()) {
          const char c {text_[pos_]};
          if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            advance();
          }
          else if (c == '%') {
            while (pos_ < text_.size() && text_[pos_] != '\n') {
              advance();
            }
          }
          else {
            return;
          }
        }
      }

      [[nodiscard]] constexpr fzn_token lex_number(fzn_token tok)
      {
        const std::size_t start    {pos_};
        const bool        negative {text_[pos_] == '-'};
        if (negative) {
          advance();
          if (pos_ == text_.size() || !is_digit(text_[pos_])) {
            fzn_fail("expected digits after '-'", tok.line, tok.column);
          }
        }
        const std::uint64_t limit    {negative ? (std::uint64_t {1} << 63U) : ((std::uint64_t {1} << 63U) - 1U)};
        std::uint64_t       mag      {0};
        bool                overflow {false};
        while (pos_ < text_.size() && is_digit(text_[pos_])) {
          const auto digit {static_cast<std::uint64_t>(text_[pos_] - '0')};
          if (mag > (limit - digit) / 10U) {
            overflow = true;
          }
          else {
            mag = (mag * 10U) + digit;
          }
          advance();
        }
        bool is_float {false};
        if (pos_ < text_.size() && text_[pos_] == '.' && (pos_ + 1U == text_.size() || text_[pos_ + 1U] != '.')) {
          is_float = true;
          advance();
          while (pos_ < text_.size() && is_digit(text_[pos_])) {
            advance();
          }
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
          is_float = true;
          advance();
          if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
            advance();
          }
          if (pos_ == text_.size() || !is_digit(text_[pos_])) {
            fzn_fail("expected exponent digits in float literal", tok.line, tok.column);
          }
          while (pos_ < text_.size() && is_digit(text_[pos_])) {
            advance();
          }
        }
        tok.text = text_.substr(start, pos_ - start);
        if (is_float) {
          tok.kind = fzn_tok_kind::float_lit;
          return tok;
        }
        if (overflow) {
          fzn_fail("integer literal out of range", tok.line, tok.column);
        }
        tok.kind    = fzn_tok_kind::integer;
        tok.integer = negative ? static_cast<std::int64_t>(std::uint64_t {0} - mag) : static_cast<std::int64_t>(mag);
        return tok;
      }

      [[nodiscard]] constexpr fzn_token lex_string(fzn_token tok)
      {
        const std::size_t start {pos_};
        advance(); // opening '"'
        while (pos_ < text_.size() && text_[pos_] != '"') {
          if (text_[pos_] == '\\') {
            advance();
            if (pos_ == text_.size()) {
              fzn_fail("unterminated string literal", tok.line, tok.column);
            }
          }
          advance();
        }
        if (pos_ == text_.size()) {
          fzn_fail("unterminated string literal", tok.line, tok.column);
        }
        advance(); // closing '"'
        tok.kind = fzn_tok_kind::string_lit;
        tok.text = text_.substr(start, pos_ - start);
        return tok;
      }

      std::string_view text_;
      std::size_t      pos_    {0};
      std::size_t      line_   {1};
      std::size_t      column_ {1};
    };

    //! \brief Kind of a declared FlatZinc symbol.
    enum class fzn_sym_kind : std::uint8_t
    {
      par_int,
      par_bool,
      par_set,
      par_int_array,
      par_bool_array,
      par_set_array,
      var_int,
      var_bool,
      var_int_array,
      var_bool_array,
    };

    //! \brief One declared parameter or variable entry in the parser's symbol table.
    struct fzn_symbol
    {
      fzn_sym_kind    kind     {fzn_sym_kind::par_int};
      fzn_output_elem elem     {};  //!< Scalar value or variable reference.
      std::size_t     pool_idx {0}; //!< Index into sets_, par_arrays_, par_set_arrays_, or var_arrays_.
      std::int64_t    index_lo {1}; //!< Array lower index bound.
      std::int64_t    index_hi {0}; //!< Array upper index bound.
    };

    //! \brief Parsed scalar domain specification from a `var` declaration.
    struct fzn_var_type
    {
      bool                      is_bool      {false};
      bool                      has_domain   {false};
      bool                      is_set       {false};
      std::int64_t              lo           {0};
      std::int64_t              hi           {0};
      std::vector<std::int64_t> set_values;
    };

    //! \brief Parsed annotation summary for a variable, array, or constraint.
    struct fzn_ann_info
    {
      bool                                               output_var     {false};
      bool                                               output_array   {false};
      bool                                               is_defined_var {false};
      bool                                               domain         {false};
      std::vector<std::pair<std::int64_t, std::int64_t>> dims;
    };

    //! \brief Iterative FlatZinc 1.6 parser building a `fzn_problem`.
    class fzn_parser
    {
    public:

      constexpr explicit fzn_parser(std::string_view text) : lexer_ {text}, cur_ {lexer_.next()}
      {}

      //! \brief Parses the complete FlatZinc text into a `fzn_problem`.
      [[nodiscard]] constexpr fzn_problem parse()
      {
        bool solved {false};
        while (cur_.kind != fzn_tok_kind::eof) {
          if (solved) {
            fzn_fail("unexpected token after solve item", cur_.line, cur_.column);
          }
          if (cur_.kind != fzn_tok_kind::ident) {
            fzn_fail("expected declaration, constraint, or solve item", cur_.line, cur_.column);
          }
          if (cur_.text == "predicate") {
            parse_predicate();
          }
          else if (cur_.text == "array") {
            parse_array_decl();
          }
          else if (cur_.text == "var") {
            parse_var_scalar_decl();
          }
          else if (cur_.text == "int" || cur_.text == "bool" || cur_.text == "set") {
            parse_par_scalar_decl();
          }
          else if (cur_.text == "constraint") {
            parse_constraint();
          }
          else if (cur_.text == "solve") {
            parse_solve();
            solved = true;
          }
          else {
            fzn_fail("unexpected item keyword '" + std::string {cur_.text} + "'", cur_.line, cur_.column);
          }
        }
        if (!solved) {
          fzn_fail("missing solve item", cur_.line, cur_.column);
        }
        return std::move(problem_);
      }

    private:

      // -------------------------------------------------------------------------------------------------------------
      // Token helpers
      // -------------------------------------------------------------------------------------------------------------

      constexpr void bump()
      {
        cur_ = lexer_.next();
      }

      constexpr void expect(fzn_tok_kind     kind,
                            std::string_view what)
      {
        if (cur_.kind != kind) {
          fzn_fail(what, cur_.line, cur_.column);
        }
        bump();
      }

      constexpr void expect_keyword(std::string_view kw)
      {
        if (cur_.kind != fzn_tok_kind::ident || cur_.text != kw) {
          fzn_fail("expected '" + std::string {kw} + "'", cur_.line, cur_.column);
        }
        bump();
      }

      [[nodiscard]] constexpr std::string_view expect_ident()
      {
        if (cur_.kind != fzn_tok_kind::ident) {
          fzn_fail("expected identifier", cur_.line, cur_.column);
        }
        const std::string_view name {cur_.text};
        bump();
        return name;
      }

      [[nodiscard]] constexpr std::int64_t expect_integer()
      {
        if (cur_.kind != fzn_tok_kind::integer) {
          fzn_fail("expected integer literal", cur_.line, cur_.column);
        }
        const std::int64_t val {cur_.integer};
        bump();
        return val;
      }

      // -------------------------------------------------------------------------------------------------------------
      // Symbol table helpers
      // -------------------------------------------------------------------------------------------------------------

      constexpr void add_symbol(std::string_view  name,
                                const fzn_symbol& sym,
                                std::size_t       line,
                                std::size_t       column)
      {
        const std::size_t idx {symbols_.size()};
        if (!names_.insert(name, idx)) {
          fzn_fail("duplicate identifier '" + std::string {name} + "'", line, column);
        }
        symbols_.push_back(sym);
      }

      [[nodiscard]] constexpr const fzn_symbol& lookup(std::string_view name,
                                                       std::size_t      line,
                                                       std::size_t      column) const
      {
        const std::size_t idx {names_.find(name)};
        if (idx == fzn_no_slot) {
          fzn_fail("unknown identifier '" + std::string {name} + "'", line, column);
        }
        return symbols_[idx];
      }

      [[nodiscard]] constexpr std::size_t check_array_index(const fzn_symbol& sym,
                                                            std::int64_t      index,
                                                            std::size_t       line,
                                                            std::size_t       column) const
      {
        if (index < sym.index_lo || index > sym.index_hi) {
          fzn_fail("array index out of bounds", line, column);
        }
        return static_cast<std::size_t>(index - sym.index_lo);
      }

      // -------------------------------------------------------------------------------------------------------------
      // Annotations (iterative, zero recursion)
      // -------------------------------------------------------------------------------------------------------------

      constexpr void skip_remaining_paren_args(std::size_t start_line,
                                               std::size_t start_col)
      {
        std::size_t depth {1};
        while (depth > 0U) {
          if (cur_.kind == fzn_tok_kind::eof) {
            fzn_fail("unterminated annotation", start_line, start_col);
          }
          if (cur_.kind == fzn_tok_kind::lparen) {
            ++depth;
          }
          else if (cur_.kind == fzn_tok_kind::rparen) {
            --depth;
          }
          bump();
        }
      }

      constexpr void skip_annotation_args()
      {
        if (cur_.kind != fzn_tok_kind::lparen) {
          return;
        }
        const std::size_t start_line {cur_.line};
        const std::size_t start_col  {cur_.column};
        bump();
        skip_remaining_paren_args(start_line, start_col);
      }

      [[nodiscard]] constexpr fzn_ann_info parse_annotations(bool allow_output_var,
                                                             bool allow_output_array)
      {
        fzn_ann_info info;
        while (cur_.kind == fzn_tok_kind::colon_colon) {
          bump();
          const std::string_view ann_name {expect_ident()};
          if (allow_output_var && ann_name == "output_var") {
            info.output_var = true;
          }
          else if (allow_output_var && ann_name == "is_defined_var") {
            info.is_defined_var = true;
          }
          else if (ann_name == "domain") {
            info.domain = true;
          }
          else if (allow_output_array && ann_name == "output_array") {
            info.output_array = true;
            expect(fzn_tok_kind::lparen, "expected '(' after output_array");
            expect(fzn_tok_kind::lbracket, "expected '[' in output_array");
            if (cur_.kind != fzn_tok_kind::rbracket) {
              while (true) {
                if (cur_.kind == fzn_tok_kind::lbrace) {
                  bump();
                  expect(fzn_tok_kind::rbrace, "expected '}' in empty output_array dimension");
                  info.dims.emplace_back(1, 0);
                }
                else {
                  const std::int64_t lo {expect_integer()};
                  expect(fzn_tok_kind::dot_dot, "expected '..' in output_array dimension");
                  const std::int64_t hi {expect_integer()};
                  info.dims.emplace_back(lo, hi);
                }
                if (cur_.kind != fzn_tok_kind::comma) {
                  break;
                }
                bump();
              }
            }
            expect(fzn_tok_kind::rbracket, "expected ']' in output_array");
            expect(fzn_tok_kind::rparen, "expected ')' after output_array");
          }
          else {
            skip_annotation_args();
          }
        }
        return info;
      }

      // -------------------------------------------------------------------------------------------------------------
      // Declarations
      // -------------------------------------------------------------------------------------------------------------

      constexpr void parse_predicate()
      {
        const std::size_t start_line {cur_.line};
        const std::size_t start_col  {cur_.column};
        bump(); // 'predicate'
        while (cur_.kind != fzn_tok_kind::semi) {
          if (cur_.kind == fzn_tok_kind::eof) {
            fzn_fail("unterminated predicate declaration", start_line, start_col);
          }
          bump();
        }
        bump(); // ';'
      }

      [[nodiscard]] constexpr fzn_var_type parse_var_scalar_type()
      {
        fzn_var_type vt;
        if (cur_.kind == fzn_tok_kind::ident) {
          if (cur_.text == "bool") {
            vt.is_bool = true;
            bump();
            return vt;
          }
          if (cur_.text == "int") {
            bump();
            return vt;
          }
          fzn_fail("unsupported variable type '" + std::string {cur_.text} + "'", cur_.line, cur_.column);
        }
        if (cur_.kind == fzn_tok_kind::integer) {
          vt.has_domain = true;
          vt.lo         = expect_integer();
          expect(fzn_tok_kind::dot_dot, "expected '..' in variable range");
          vt.hi         = expect_integer();
          return vt;
        }
        if (cur_.kind == fzn_tok_kind::lbrace) {
          vt.has_domain = true;
          vt.is_set     = true;
          bump();
          if (cur_.kind != fzn_tok_kind::rbrace) {
            while (true) {
              vt.set_values.push_back(expect_integer());
              if (cur_.kind != fzn_tok_kind::comma) {
                break;
              }
              bump();
            }
          }
          expect(fzn_tok_kind::rbrace, "expected '}' in variable set domain");
          return vt;
        }
        fzn_fail("expected variable type", cur_.line, cur_.column);
      }

      constexpr void parse_par_scalar_decl()
      {
        const std::string_view type_kw {cur_.text};
        bump();
        if (type_kw == "set") {
          expect_keyword("of");
          expect_keyword("int");
        }
        expect(fzn_tok_kind::colon, "expected ':' in parameter declaration");
        const std::size_t      name_line {cur_.line};
        const std::size_t      name_col  {cur_.column};
        const std::string_view name      {expect_ident()};
        (void)parse_annotations(false, false);
        expect(fzn_tok_kind::eq, "expected '=' in parameter declaration");
        fzn_symbol sym;
        if (type_kw == "int") {
          sym.kind          = fzn_sym_kind::par_int;
          sym.elem.constant = parse_par_int_expr();
        }
        else if (type_kw == "bool") {
          sym.kind          = fzn_sym_kind::par_bool;
          sym.elem.constant = parse_par_bool_expr();
        }
        else {
          sym.kind     = fzn_sym_kind::par_set;
          sym.pool_idx = sets_.size();
          sets_.push_back(parse_set_expr());
        }
        expect(fzn_tok_kind::semi, "expected ';' after parameter declaration");
        add_symbol(name, sym, name_line, name_col);
      }

      [[nodiscard]] static constexpr fzn_int_set var_type_domain(const fzn_var_type& vt)
      {
        if (vt.is_set) {
          return make_fzn_int_set(vt.set_values);
        }
        return vt.lo <= vt.hi ? fzn_int_set {{vt.lo, vt.hi}} : fzn_int_set {};
      }

      constexpr void parse_var_scalar_decl()
      {
        bump(); // 'var'
        const fzn_var_type vt            {parse_var_scalar_type()};
        expect(fzn_tok_kind::colon, "expected ':' in variable declaration");
        const std::size_t      name_line {cur_.line};
        const std::size_t      name_col  {cur_.column};
        const std::string_view name      {expect_ident()};
        const fzn_ann_info     anns      {parse_annotations(true, false)};
        fzn_output_elem        elem;
        bool                   created   {false};
        if (cur_.kind == fzn_tok_kind::eq) {
          bump();
          elem = vt.is_bool ? parse_bool_expr() : parse_int_expr();
          if (vt.has_domain) {
            enforce_alias_domain(elem, var_type_domain(vt));
          }
        }
        else if (vt.is_bool) {
          elem    = make_var_elem(problem_.model.bool_var());
          created = true;
        }
        else if (!vt.has_domain) {
          fzn_fail("unbounded integer variable '" + std::string {name} + "' is not supported", name_line, name_col);
        }
        else if (vt.is_set) {
          if (vt.set_values.empty()) {
            mark_unsat();
          }
          else {
            elem    = make_var_elem(problem_.model.int_var(vt.set_values));
            created = true;
          }
        }
        else if (vt.lo > vt.hi) {
          mark_unsat();
        }
        else {
          elem    = make_var_elem(problem_.model.int_var(vt.lo, vt.hi));
          created = true;
        }
        if (created && !anns.is_defined_var) {
          problem_.decision_vars.push_back(elem.variable);
        }

        expect(fzn_tok_kind::semi, "expected ';' after variable declaration");
        fzn_symbol sym;
        sym.kind = vt.is_bool ? fzn_sym_kind::var_bool : fzn_sym_kind::var_int;
        sym.elem = elem;
        add_symbol(name, sym, name_line, name_col);
        if (anns.output_var) {
          fzn_output out;
          out.name     = std::string {name};
          out.is_bool  = vt.is_bool;
          out.is_array = false;
          out.elements.push_back(elem);
          problem_.outputs.push_back(std::move(out));
        }
      }

      constexpr void parse_array_decl()
      {
        bump(); // 'array'
        expect(fzn_tok_kind::lbracket, "expected '[' in array declaration");
        const std::int64_t idx_lo {expect_integer()};
        expect(fzn_tok_kind::dot_dot, "expected '..' in array index set");
        const std::int64_t idx_hi {expect_integer()};
        expect(fzn_tok_kind::rbracket, "expected ']' in array declaration");
        expect_keyword("of");

        const std::size_t expected_len {idx_hi >= idx_lo ? static_cast<std::size_t>(idx_hi - idx_lo + 1) : 0U};

        if (cur_.kind == fzn_tok_kind::ident && cur_.text == "var") {
          bump();
          const fzn_var_type vt                 {parse_var_scalar_type()};
          expect(fzn_tok_kind::colon, "expected ':' in array declaration");
          const std::size_t      name_line      {cur_.line};
          const std::size_t      name_col       {cur_.column};
          const std::string_view name           {expect_ident()};
          const fzn_ann_info     anns           {parse_annotations(false, true)};
          expect(fzn_tok_kind::eq, "expected '=' in array declaration");
          const std::size_t            arr_line {cur_.line};
          const std::size_t            arr_col  {cur_.column};
          std::vector<fzn_output_elem> elems    {parse_var_array_literal(vt.is_bool)};
          if (elems.size() != expected_len) {
            fzn_fail("array length does not match index set", arr_line, arr_col);
          }
          if (vt.has_domain) {
            const fzn_int_set dom {var_type_domain(vt)};
            for (const fzn_output_elem& elem : elems) {
              enforce_alias_domain(elem, dom);
            }
          }
          expect(fzn_tok_kind::semi, "expected ';' after array declaration");
          fzn_symbol sym;
          sym.kind     = vt.is_bool ? fzn_sym_kind::var_bool_array : fzn_sym_kind::var_int_array;
          sym.pool_idx = var_arrays_.size();
          sym.index_lo = idx_lo;
          sym.index_hi = idx_hi;
          if (anns.output_array) {
            fzn_output out;
            out.name     = std::string {name};
            out.is_bool  = vt.is_bool;
            out.is_array = true;
            out.dims     = anns.dims;
            out.elements = elems;
            problem_.outputs.push_back(std::move(out));
          }
          var_arrays_.push_back(std::move(elems));
          add_symbol(name, sym, name_line, name_col);
          return;
        }

        const std::size_t      type_line {cur_.line};
        const std::size_t      type_col  {cur_.column};
        const std::string_view type_kw   {expect_ident()};
        if (type_kw != "int" && type_kw != "bool" && type_kw != "set") {
          fzn_fail("unsupported array element type '" + std::string {type_kw} + "'", type_line, type_col);
        }
        if (type_kw == "set") {
          expect_keyword("of");
          expect_keyword("int");
        }
        expect(fzn_tok_kind::colon, "expected ':' in array declaration");
        const std::size_t      name_line {cur_.line};
        const std::size_t      name_col  {cur_.column};
        const std::string_view name      {expect_ident()};
        (void)parse_annotations(false, false);
        expect(fzn_tok_kind::eq, "expected '=' in array declaration");
        const std::size_t arr_line {cur_.line};
        const std::size_t arr_col  {cur_.column};
        fzn_symbol        sym;
        sym.index_lo = idx_lo;
        sym.index_hi = idx_hi;
        if (type_kw == "set") {
          std::vector<std::size_t> set_ids;
          expect(fzn_tok_kind::lbracket, "expected '[' for set array literal");
          if (cur_.kind != fzn_tok_kind::rbracket) {
            while (true) {
              set_ids.push_back(sets_.size());
              sets_.push_back(parse_set_expr());
              if (cur_.kind != fzn_tok_kind::comma) {
                break;
              }
              bump();
            }
          }
          expect(fzn_tok_kind::rbracket, "expected ']' for set array literal");
          if (set_ids.size() != expected_len) {
            fzn_fail("array length does not match index set", arr_line, arr_col);
          }
          sym.kind     = fzn_sym_kind::par_set_array;
          sym.pool_idx = par_set_arrays_.size();
          par_set_arrays_.push_back(std::move(set_ids));
        }
        else {
          const bool                is_bool {type_kw == "bool"};
          std::vector<std::int64_t> vals    {parse_par_array_literal(is_bool)};
          if (vals.size() != expected_len) {
            fzn_fail("array length does not match index set", arr_line, arr_col);
          }
          sym.kind     = is_bool ? fzn_sym_kind::par_bool_array : fzn_sym_kind::par_int_array;
          sym.pool_idx = par_arrays_.size();
          par_arrays_.push_back(std::move(vals));
        }
        expect(fzn_tok_kind::semi, "expected ';' after array declaration");
        add_symbol(name, sym, name_line, name_col);
      }

      // -------------------------------------------------------------------------------------------------------------
      // Expression readers
      // -------------------------------------------------------------------------------------------------------------

      [[nodiscard]] constexpr std::int64_t parse_par_int_expr()
      {
        if (cur_.kind == fzn_tok_kind::integer) {
          const std::int64_t v {cur_.integer};
          bump();
          return v;
        }
        if (cur_.kind == fzn_tok_kind::ident) {
          const std::size_t      line {cur_.line};
          const std::size_t      col  {cur_.column};
          const std::string_view name {cur_.text};
          bump();
          const fzn_symbol& sym       {lookup(name, line, col)};
          if (cur_.kind == fzn_tok_kind::lbracket) {
            bump();
            const std::int64_t idx {parse_par_int_expr()};
            expect(fzn_tok_kind::rbracket, "expected ']' in array subscript");
            if (sym.kind != fzn_sym_kind::par_int_array) {
              fzn_fail("expected integer parameter array", line, col);
            }
            return par_arrays_[sym.pool_idx][check_array_index(sym, idx, line, col)];
          }
          if (sym.kind != fzn_sym_kind::par_int) {
            fzn_fail("expected integer parameter", line, col);
          }
          return sym.elem.constant;
        }
        fzn_fail("expected integer parameter expression", cur_.line, cur_.column);
      }

      [[nodiscard]] constexpr std::int64_t parse_par_bool_expr()
      {
        if (cur_.kind == fzn_tok_kind::ident) {
          if (cur_.text == "true") {
            bump();
            return 1;
          }
          if (cur_.text == "false") {
            bump();
            return 0;
          }
          const std::size_t      line {cur_.line};
          const std::size_t      col  {cur_.column};
          const std::string_view name {cur_.text};
          bump();
          const fzn_symbol& sym       {lookup(name, line, col)};
          if (cur_.kind == fzn_tok_kind::lbracket) {
            bump();
            const std::int64_t idx {parse_par_int_expr()};
            expect(fzn_tok_kind::rbracket, "expected ']' in array subscript");
            if (sym.kind != fzn_sym_kind::par_bool_array) {
              fzn_fail("expected Boolean parameter array", line, col);
            }
            return par_arrays_[sym.pool_idx][check_array_index(sym, idx, line, col)];
          }
          if (sym.kind != fzn_sym_kind::par_bool) {
            fzn_fail("expected Boolean parameter", line, col);
          }
          return sym.elem.constant;
        }
        fzn_fail("expected Boolean parameter expression", cur_.line, cur_.column);
      }

      [[nodiscard]] constexpr fzn_output_elem parse_int_expr()
      {
        if (cur_.kind == fzn_tok_kind::integer) {
          const std::int64_t v {cur_.integer};
          bump();
          return fzn_output_elem {.constant = v, .is_var = false};
        }
        if (cur_.kind == fzn_tok_kind::ident) {
          const std::size_t      line {cur_.line};
          const std::size_t      col  {cur_.column};
          const std::string_view name {cur_.text};
          bump();
          const fzn_symbol& sym       {lookup(name, line, col)};
          if (cur_.kind == fzn_tok_kind::lbracket) {
            bump();
            const std::int64_t idx {parse_par_int_expr()};
            expect(fzn_tok_kind::rbracket, "expected ']' in array subscript");
            const std::size_t pos  {check_array_index(sym, idx, line, col)};
            if (sym.kind == fzn_sym_kind::var_int_array) {
              return var_arrays_[sym.pool_idx][pos];
            }
            if (sym.kind == fzn_sym_kind::par_int_array) {
              return fzn_output_elem {.constant = par_arrays_[sym.pool_idx][pos], .is_var = false};
            }
            fzn_fail("expected integer array", line, col);
          }
          if (sym.kind == fzn_sym_kind::var_int || sym.kind == fzn_sym_kind::par_int) {
            return sym.elem;
          }
          fzn_fail("expected integer expression", line, col);
        }
        fzn_fail("expected integer expression", cur_.line, cur_.column);
      }

      [[nodiscard]] constexpr fzn_output_elem parse_bool_expr()
      {
        if (cur_.kind == fzn_tok_kind::ident) {
          if (cur_.text == "true") {
            bump();
            return fzn_output_elem {.constant = 1, .is_var = false};
          }
          if (cur_.text == "false") {
            bump();
            return fzn_output_elem {.constant = 0, .is_var = false};
          }
          const std::size_t      line {cur_.line};
          const std::size_t      col  {cur_.column};
          const std::string_view name {cur_.text};
          bump();
          const fzn_symbol& sym       {lookup(name, line, col)};
          if (cur_.kind == fzn_tok_kind::lbracket) {
            bump();
            const std::int64_t idx {parse_par_int_expr()};
            expect(fzn_tok_kind::rbracket, "expected ']' in array subscript");
            const std::size_t pos  {check_array_index(sym, idx, line, col)};
            if (sym.kind == fzn_sym_kind::var_bool_array) {
              return var_arrays_[sym.pool_idx][pos];
            }
            if (sym.kind == fzn_sym_kind::par_bool_array) {
              return fzn_output_elem {.constant = par_arrays_[sym.pool_idx][pos], .is_var = false};
            }
            fzn_fail("expected Boolean array", line, col);
          }
          if (sym.kind == fzn_sym_kind::var_bool || sym.kind == fzn_sym_kind::par_bool) {
            return sym.elem;
          }
          fzn_fail("expected Boolean expression", line, col);
        }
        fzn_fail("expected Boolean expression", cur_.line, cur_.column);
      }

      [[nodiscard]] constexpr fzn_int_set parse_set_expr()
      {
        if (cur_.kind == fzn_tok_kind::lbrace) {
          bump();
          std::vector<std::int64_t> vals;
          if (cur_.kind != fzn_tok_kind::rbrace) {
            while (true) {
              vals.push_back(parse_par_int_expr());
              if (cur_.kind != fzn_tok_kind::comma) {
                break;
              }
              bump();
            }
          }
          expect(fzn_tok_kind::rbrace, "expected '}' in set literal");
          return make_fzn_int_set(std::move(vals));
        }
        if (cur_.kind == fzn_tok_kind::integer) {
          const std::int64_t lo {expect_integer()};
          expect(fzn_tok_kind::dot_dot, "expected '..' in set range");
          const std::int64_t hi {expect_integer()};
          return lo <= hi ? fzn_int_set {{lo, hi}} : fzn_int_set {};
        }
        if (cur_.kind == fzn_tok_kind::ident) {
          const std::size_t      line {cur_.line};
          const std::size_t      col  {cur_.column};
          const std::string_view name {cur_.text};
          bump();
          const fzn_symbol& sym       {lookup(name, line, col)};
          if (cur_.kind == fzn_tok_kind::lbracket) {
            bump();
            const std::int64_t idx {parse_par_int_expr()};
            expect(fzn_tok_kind::rbracket, "expected ']' in array subscript");
            if (sym.kind != fzn_sym_kind::par_set_array) {
              fzn_fail("expected set parameter array", line, col);
            }
            return sets_[par_set_arrays_[sym.pool_idx][check_array_index(sym, idx, line, col)]];
          }
          if (sym.kind != fzn_sym_kind::par_set) {
            fzn_fail("expected set parameter", line, col);
          }
          return sets_[sym.pool_idx];
        }
        fzn_fail("expected integer set expression", cur_.line, cur_.column);
      }

      [[nodiscard]] constexpr std::vector<std::int64_t> parse_par_array_literal(bool is_bool)
      {
        expect(fzn_tok_kind::lbracket, "expected '[' for parameter array literal");
        std::vector<std::int64_t> out;
        if (cur_.kind != fzn_tok_kind::rbracket) {
          while (true) {
            out.push_back(is_bool ? parse_par_bool_expr() : parse_par_int_expr());
            if (cur_.kind != fzn_tok_kind::comma) {
              break;
            }
            bump();
          }
        }
        expect(fzn_tok_kind::rbracket, "expected ']' for parameter array literal");
        return out;
      }

      [[nodiscard]] constexpr std::vector<std::int64_t> parse_par_array_expr(bool is_bool)
      {
        if (cur_.kind == fzn_tok_kind::lbracket) {
          return parse_par_array_literal(is_bool);
        }
        const std::size_t      line     {cur_.line};
        const std::size_t      col      {cur_.column};
        const std::string_view name     {expect_ident()};
        const fzn_symbol&      sym      {lookup(name, line, col)};
        const fzn_sym_kind     expected {is_bool ? fzn_sym_kind::par_bool_array : fzn_sym_kind::par_int_array};
        if (sym.kind != expected) {
          fzn_fail(is_bool ? "expected Boolean parameter array" : "expected integer parameter array", line, col);
        }
        return par_arrays_[sym.pool_idx];
      }

      [[nodiscard]] constexpr std::vector<fzn_output_elem> parse_var_array_literal(bool is_bool)
      {
        expect(fzn_tok_kind::lbracket, "expected '[' for array literal");
        std::vector<fzn_output_elem> out;
        if (cur_.kind != fzn_tok_kind::rbracket) {
          while (true) {
            out.push_back(is_bool ? parse_bool_expr() : parse_int_expr());
            if (cur_.kind != fzn_tok_kind::comma) {
              break;
            }
            bump();
          }
        }
        expect(fzn_tok_kind::rbracket, "expected ']' for array literal");
        return out;
      }

      [[nodiscard]] constexpr std::vector<fzn_output_elem> parse_var_array_expr(bool is_bool)
      {
        if (cur_.kind == fzn_tok_kind::lbracket) {
          return parse_var_array_literal(is_bool);
        }
        const std::size_t      line     {cur_.line};
        const std::size_t      col      {cur_.column};
        const std::string_view name     {expect_ident()};
        const fzn_symbol&      sym      {lookup(name, line, col)};
        const fzn_sym_kind     var_kind {is_bool ? fzn_sym_kind::var_bool_array : fzn_sym_kind::var_int_array};
        const fzn_sym_kind     par_kind {is_bool ? fzn_sym_kind::par_bool_array : fzn_sym_kind::par_int_array};
        if (sym.kind == var_kind) {
          return var_arrays_[sym.pool_idx];
        }
        if (sym.kind == par_kind) {
          std::vector<fzn_output_elem> out;
          out.reserve(par_arrays_[sym.pool_idx].size());
          for (const std::int64_t v : par_arrays_[sym.pool_idx]) {
            out.push_back(fzn_output_elem {.constant = v, .is_var = false});
          }
          return out;
        }
        fzn_fail(is_bool ? "expected Boolean array" : "expected integer array", line, col);
      }

      // -------------------------------------------------------------------------------------------------------------
      // Lowering helpers
      // -------------------------------------------------------------------------------------------------------------

      [[nodiscard]] static constexpr fzn_output_elem make_var_elem(var x) noexcept
      {
        return fzn_output_elem {.variable = x, .constant = 0, .is_var = true};
      }

      [[nodiscard]] static constexpr linear_expr to_linear(const fzn_output_elem& e)
      {
        return e.is_var ? linear_expr {e.variable} : linear_expr {e.constant};
      }

      [[nodiscard]] constexpr var materialize(const fzn_output_elem& e)
      {
        return e.is_var ? e.variable : problem_.model.int_var(e.constant, e.constant);
      }

      constexpr void mark_unsat()
      {
        problem_.model.clause({}, {});
      }

      [[nodiscard]] static constexpr linear_constraint negate_linear(const linear_constraint& lc)
      {
        if (lc.rel == relation::less_equal) {
          return {.expr = -lc.expr + 1, .rel = relation::less_equal};
        }
        const relation flipped {lc.rel == relation::equal ? relation::not_equal : relation::equal};
        return {.expr = lc.expr, .rel = flipped};
      }

      constexpr void post_reify(const fzn_output_elem&   r,
                                const linear_constraint& lc)
      {
        if (r.is_var) {
          problem_.model.reify(r.variable, lc);
          return;
        }
        problem_.model.add(r.constant != 0 ? lc : negate_linear(lc));
      }

      constexpr void post_imply(const fzn_output_elem&   r,
                                const linear_constraint& lc)
      {
        if (r.is_var) {
          problem_.model.imply(r.variable, lc);
          return;
        }
        if (r.constant != 0) {
          problem_.model.add(lc);
        }
      }

      constexpr void post_clause(const std::vector<fzn_output_elem>& pos,
                                 const std::vector<fzn_output_elem>& neg)
      {
        std::vector<var> p_vars;
        std::vector<var> n_vars;
        for (const fzn_output_elem& e : pos) {
          if (!e.is_var) {
            if (e.constant != 0) {
              return;
            }
            continue;
          }
          p_vars.push_back(e.variable);
        }
        for (const fzn_output_elem& e : neg) {
          if (!e.is_var) {
            if (e.constant == 0) {
              return;
            }
            continue;
          }
          n_vars.push_back(e.variable);
        }
        problem_.model.clause(p_vars, n_vars);
      }

      constexpr void post_bool_and(const fzn_output_elem& a,
                                   const fzn_output_elem& b,
                                   const fzn_output_elem& r)
      {
        post_clause({a}, {r});
        post_clause({b}, {r});
        post_clause({r}, {a, b});
      }

      constexpr void post_bool_or(const fzn_output_elem& a,
                                  const fzn_output_elem& b,
                                  const fzn_output_elem& r)
      {
        post_clause({r}, {a});
        post_clause({r}, {b});
        post_clause({a, b}, {r});
      }

      constexpr void post_bool_xor(const fzn_output_elem& a,
                                   const fzn_output_elem& b,
                                   const fzn_output_elem& r)
      {
        post_clause({a, b}, {r});
        post_clause({}, {a, b, r});
        post_clause({a, r}, {b});
        post_clause({b, r}, {a});
      }

      constexpr void post_array_bool_and(const std::vector<fzn_output_elem>& xs,
                                         const fzn_output_elem&              r)
      {
        for (const fzn_output_elem& x : xs) {
          post_clause({x}, {r});
        }
        post_clause({r}, xs);
      }

      constexpr void post_array_bool_or(const std::vector<fzn_output_elem>& xs,
                                        const fzn_output_elem&              r)
      {
        for (const fzn_output_elem& x : xs) {
          post_clause({r}, {x});
        }
        post_clause(xs, {r});
      }

      constexpr void post_interval_reif(const fzn_output_elem& x,
                                        std::int64_t           lo,
                                        std::int64_t           hi,
                                        const fzn_output_elem& r)
      {
        if (lo == hi) {
          post_reify(r, to_linear(x) == lo);
          return;
        }
        const fzn_output_elem b_lo {make_var_elem(problem_.model.bool_var())};
        const fzn_output_elem b_hi {make_var_elem(problem_.model.bool_var())};
        post_reify(b_lo, to_linear(x) >= lo);
        post_reify(b_hi, to_linear(x) <= hi);
        post_bool_and(b_lo, b_hi, r);
      }

      constexpr void post_set_in(const fzn_output_elem& x,
                                 const fzn_int_set&     s)
      {
        if (s.empty()) {
          mark_unsat();
          return;
        }
        problem_.model.add(to_linear(x) >= s.front().first);
        problem_.model.add(to_linear(x) <= s.back().second);
        if (s.size() == 1U) {
          return;
        }
        std::vector<fzn_output_elem> bits;
        bits.reserve(s.size());
        for (const auto& [lo, hi] : s) {
          const fzn_output_elem bi {make_var_elem(problem_.model.bool_var())};
          post_interval_reif(x, lo, hi, bi);
          bits.push_back(bi);
        }
        post_clause(bits, {});
      }

      constexpr void post_set_in_reif(const fzn_output_elem& x,
                                      const fzn_int_set&     s,
                                      const fzn_output_elem& r)
      {
        if (s.empty()) {
          post_clause({}, {r});
          return;
        }
        if (s.size() == 1U) {
          post_interval_reif(x, s[0].first, s[0].second, r);
          return;
        }
        std::vector<fzn_output_elem> bits;
        bits.reserve(s.size());
        for (const auto& [lo, hi] : s) {
          const fzn_output_elem bi {make_var_elem(problem_.model.bool_var())};
          post_interval_reif(x, lo, hi, bi);
          bits.push_back(bi);
        }
        post_array_bool_or(bits, r);
      }

      constexpr void enforce_alias_domain(const fzn_output_elem& elem,
                                          const fzn_int_set&     dom)
      {
        if (!elem.is_var) {
          if (!fzn_set_contains(dom, elem.constant)) {
            mark_unsat();
          }
          return;
        }
        if (dom.size() == 1U) {
          const domain_store& d {problem_.model.domains()};
          if (d.min(elem.variable.id) >= dom[0].first && d.max(elem.variable.id) <= dom[0].second) {
            return;
          }
        }
        post_set_in(elem, dom);
      }

      [[nodiscard]] constexpr linear_expr build_linear_sum(const std::vector<std::int64_t>&    as,
                                                           const std::vector<fzn_output_elem>& bs,
                                                           std::int64_t                        rhs,
                                                           std::size_t                         line,
                                                           std::size_t                         col) const
      {
        if (as.size() != bs.size()) {
          fzn_fail("coefficient and variable arrays differ in length", line, col);
        }
        linear_expr expr;
        expr.constant = checked_linear(-rhs);
        expr.terms.reserve(as.size());
        for (std::size_t i {0}; i < as.size(); ++i) {
          const std::int64_t a {checked_linear(as[i])};
          if (bs[i].is_var) {
            expr.terms.push_back(term {.coef = a, .x = bs[i].variable});
          }
          else {
            expr.constant = checked_linear(expr.constant + checked_product(a, bs[i].constant));
          }
        }
        return expr;
      }

      constexpr void post_linear_mode(const linear_constraint& lc,
                                      std::uint8_t             mode)
      {
        if (mode == 0U) {
          problem_.model.add(lc);
          return;
        }
        expect(fzn_tok_kind::comma, "expected ',' before reification Boolean");
        const fzn_output_elem r {parse_bool_expr()};
        if (mode == 1U) {
          post_reify(r, lc);
        }
        else {
          post_imply(r, lc);
        }
      }

      constexpr void post_par_element(bool is_bool)
      {
        const fzn_output_elem           idx {parse_int_expr()};
        expect(fzn_tok_kind::comma, "expected ',' in element constraint");
        const std::vector<std::int64_t> arr {parse_par_array_expr(is_bool)};
        expect(fzn_tok_kind::comma, "expected ',' in element constraint");
        const fzn_output_elem           res {is_bool ? parse_bool_expr() : parse_int_expr()};
        if (arr.empty()) {
          mark_unsat();
          return;
        }
        if (!idx.is_var) {
          if (idx.constant < 1 || std::cmp_greater(idx.constant, arr.size())) {
            mark_unsat();
          }
          else {
            problem_.model.add(to_linear(res) == arr[static_cast<std::size_t>(idx.constant - 1)]);
          }
          return;
        }
        problem_.model.element(idx.variable, arr, materialize(res), 1);
      }

      constexpr void post_var_element(bool is_bool)
      {
        const fzn_output_elem              idx {parse_int_expr()};
        expect(fzn_tok_kind::comma, "expected ',' in element constraint");
        const std::vector<fzn_output_elem> xs  {parse_var_array_expr(is_bool)};
        expect(fzn_tok_kind::comma, "expected ',' in element constraint");
        const fzn_output_elem              res {is_bool ? parse_bool_expr() : parse_int_expr()};
        if (xs.empty()) {
          mark_unsat();
          return;
        }
        if (!idx.is_var) {
          if (idx.constant < 1 || std::cmp_greater(idx.constant, xs.size())) {
            mark_unsat();
          }
          else {
            problem_.model.add(to_linear(res) == to_linear(xs[static_cast<std::size_t>(idx.constant - 1)]));
          }
          return;
        }
        std::vector<var> elem_vars;
        elem_vars.reserve(xs.size());
        for (const fzn_output_elem& e : xs) {
          elem_vars.push_back(materialize(e));
        }
        problem_.model.element_var(idx.variable, elem_vars, materialize(res), 1);
      }

      constexpr void post_table(bool        is_bool,
                                std::size_t line,
                                std::size_t col)
      {
        const std::vector<fzn_output_elem> xs   {parse_var_array_expr(is_bool)};
        expect(fzn_tok_kind::comma, "expected ',' in table constraint");
        const std::vector<std::int64_t>    flat {parse_par_array_expr(is_bool)};
        if (xs.empty()) {
          fzn_fail("table constraint requires at least one variable", line, col);
        }
        const std::size_t arity {xs.size()};
        if (flat.size() % arity != 0U) {
          fzn_fail("table data length is not a multiple of variable count", line, col);
        }
        std::vector<var> vars;
        vars.reserve(arity);
        for (const fzn_output_elem& e : xs) {
          vars.push_back(materialize(e));
        }
        const std::size_t                      rows {flat.size() / arity};
        std::vector<std::vector<std::int64_t>> tuples;
        tuples.reserve(rows);
        for (std::size_t r {0}; r < rows; ++r) {
          tuples.emplace_back(flat.begin() + static_cast<std::ptrdiff_t>(r * arity),
                              flat.begin() + static_cast<std::ptrdiff_t>((r + 1U) * arity));
        }
        problem_.model.table(vars, tuples);
      }

      constexpr void post_array_extremum(bool        is_max,
                                         std::size_t line,
                                         std::size_t col)
      {
        const fzn_output_elem              y  {parse_int_expr()};
        expect(fzn_tok_kind::comma, "expected ',' in extremum constraint");
        const std::vector<fzn_output_elem> xs {parse_var_array_expr(false)};
        if (xs.empty()) {
          fzn_fail("array extremum requires at least one variable", line, col);
        }
        std::vector<var> vars;
        vars.reserve(xs.size());
        for (const fzn_output_elem& e : xs) {
          vars.push_back(materialize(e));
        }
        if (is_max) {
          problem_.model.maximum(materialize(y), vars);
        }
        else {
          problem_.model.minimum(materialize(y), vars);
        }
      }

      // -------------------------------------------------------------------------------------------------------------
      // Constraint dispatch
      // -------------------------------------------------------------------------------------------------------------

      //! \brief Splits a constraint suffix into base name and reification mode (`0` plain, `1` `_reif`, `2` `_imp`).
      [[nodiscard]] static constexpr std::pair<std::string_view, std::uint8_t> split_mode(std::string_view name) noexcept
      {
        if (name.ends_with("_reif")) {
          return {name.substr(0, name.size() - 5U), std::uint8_t {1}};
        }
        if (name.ends_with("_imp")) {
          return {name.substr(0, name.size() - 4U), std::uint8_t {2}};
        }
        return {name, std::uint8_t {0}};
      }

      [[nodiscard]] constexpr bool try_dispatch_linear(std::string_view name,
                                                       std::size_t      line,
                                                       std::size_t      col)
      {
        const auto [base, mode] = split_mode(name);
        if (base == "int_lin_eq" || base == "int_lin_le" || base == "int_lin_ne") {
          expect(fzn_tok_kind::lparen, "expected '(' after constraint name");
          const std::vector<std::int64_t>    as  {parse_par_array_expr(false)};
          expect(fzn_tok_kind::comma, "expected ',' in linear constraint");
          const std::vector<fzn_output_elem> bs  {parse_var_array_expr(false)};
          expect(fzn_tok_kind::comma, "expected ',' in linear constraint");
          const std::int64_t                 c   {parse_par_int_expr()};
          const linear_expr                  e   {build_linear_sum(as, bs, c, line, col)};
          relation                           rel {relation::not_equal};
          if (base == "int_lin_eq") {
            rel = relation::equal;
          }
          else if (base == "int_lin_le") {
            rel = relation::less_equal;
          }
          post_linear_mode({.expr = e, .rel = rel}, mode);
          return true;
        }
        if (base == "int_eq" || base == "int_ne" || base == "int_le" || base == "int_lt") {
          expect(fzn_tok_kind::lparen, "expected '(' after constraint name");
          const fzn_output_elem a {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ',' in comparison constraint");
          const fzn_output_elem b {parse_int_expr()};
          linear_constraint     lc;
          if (base == "int_eq") {
            lc = to_linear(a) == to_linear(b);
          }
          else if (base == "int_ne") {
            lc = to_linear(a) != to_linear(b);
          }
          else if (base == "int_le") {
            lc = to_linear(a) <= to_linear(b);
          }
          else {
            lc = to_linear(a) < to_linear(b);
          }
          post_linear_mode(lc, mode);
          return true;
        }
        if (base == "bool_eq" || base == "bool_le" || base == "bool_lt") {
          expect(fzn_tok_kind::lparen, "expected '(' after constraint name");
          const fzn_output_elem a    {parse_bool_expr()};
          expect(fzn_tok_kind::comma, "expected ',' in Boolean comparison");
          const fzn_output_elem   b  {parse_bool_expr()};
          linear_constraint       lc;
          if (base == "bool_eq") {
            lc = to_linear(a) == to_linear(b);
          }
          else if (base == "bool_le") {
            lc = to_linear(a) <= to_linear(b);
          }
          else {
            lc = to_linear(a) < to_linear(b);
          }
          post_linear_mode(lc, mode);
          return true;
        }
        return false;
      }

      [[nodiscard]] constexpr bool try_dispatch_arith_and_bool(std::string_view name,
                                                               std::size_t      line,
                                                               std::size_t      col)
      {
        if (name == "int_plus") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem c {parse_int_expr()};
          problem_.model.add(to_linear(a) + to_linear(b) == to_linear(c));
          return true;
        }
        if (name == "int_times") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem c {parse_int_expr()};
          problem_.model.times(materialize(c), materialize(a), materialize(b));
          return true;
        }
        if (name == "int_abs") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_int_expr()};
          problem_.model.abs(materialize(b), materialize(a));
          return true;
        }
        if (name == "int_min" || name == "int_max") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem c {parse_int_expr()};
          if (name == "int_min") {
            problem_.model.minimum(materialize(c), {materialize(a), materialize(b)});
          }
          else {
            problem_.model.maximum(materialize(c), {materialize(a), materialize(b)});
          }
          return true;
        }
        if (name == "bool2int") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_bool_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_int_expr()};
          problem_.model.add(to_linear(a) == to_linear(b));
          return true;
        }
        if (name == "bool_not") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_bool_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_bool_expr()};
          problem_.model.add(to_linear(a) + to_linear(b) == 1);
          return true;
        }
        if (name == "bool_clause") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const std::vector<fzn_output_elem> pos {parse_var_array_expr(true)};
          expect(fzn_tok_kind::comma, "expected ','");
          const std::vector<fzn_output_elem> neg {parse_var_array_expr(true)};
          post_clause(pos, neg);
          return true;
        }
        if (name == "bool_and" || name == "bool_or" || name == "bool_xor_reif") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_bool_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_bool_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem r {parse_bool_expr()};
          if (name == "bool_and") {
            post_bool_and(a, b, r);
          }
          else if (name == "bool_or") {
            post_bool_or(a, b, r);
          }
          else {
            post_bool_xor(a, b, r);
          }
          return true;
        }
        if (name == "bool_xor") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem a {parse_bool_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem b {parse_bool_expr()};
          if (cur_.kind == fzn_tok_kind::comma) {
            bump();
            const fzn_output_elem r {parse_bool_expr()};
            post_bool_xor(a, b, r);
          }
          else {
            problem_.model.add(to_linear(a) + to_linear(b) == 1);
          }
          return true;
        }
        if (name == "array_bool_and" || name == "array_bool_or") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const std::vector<fzn_output_elem> xs {parse_var_array_expr(true)};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem              r  {parse_bool_expr()};
          if (name == "array_bool_and") {
            post_array_bool_and(xs, r);
          }
          else {
            post_array_bool_or(xs, r);
          }
          return true;
        }
        if (name == "bool_lin_eq") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const std::vector<std::int64_t>    as {parse_par_array_expr(false)};
          expect(fzn_tok_kind::comma, "expected ','");
          const std::vector<fzn_output_elem> bs {parse_var_array_expr(true)};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_output_elem              y  {parse_int_expr()};
          const linear_expr                  e  {build_linear_sum(as, bs, 0, line, col)};
          problem_.model.add(e == to_linear(y));
          return true;
        }
        if (name == "bool_lin_le") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const std::vector<std::int64_t>    as {parse_par_array_expr(false)};
          expect(fzn_tok_kind::comma, "expected ','");
          const std::vector<fzn_output_elem> bs {parse_var_array_expr(true)};
          expect(fzn_tok_kind::comma, "expected ','");
          const std::int64_t                 c  {parse_par_int_expr()};
          const linear_expr                  e  {build_linear_sum(as, bs, c, line, col)};
          problem_.model.add({.expr = e, .rel = relation::less_equal});
          return true;
        }
        return false;
      }

      [[nodiscard]] constexpr bool try_dispatch_global(std::string_view name,
                                                       std::size_t      line,
                                                       std::size_t      col)
      {
        if (name == "array_int_element" || name == "array_bool_element") {
          expect(fzn_tok_kind::lparen, "expected '('");
          post_par_element(name == "array_bool_element");
          return true;
        }
        if (name == "array_var_int_element" || name == "array_var_bool_element") {
          expect(fzn_tok_kind::lparen, "expected '('");
          post_var_element(name == "array_var_bool_element");
          return true;
        }
        if (name == "set_in" || name == "set_in_reif") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const fzn_output_elem x {parse_int_expr()};
          expect(fzn_tok_kind::comma, "expected ','");
          const fzn_int_set     s {parse_set_expr()};
          if (name == "set_in") {
            post_set_in(x, s);
          }
          else {
            expect(fzn_tok_kind::comma, "expected ','");
            const fzn_output_elem r {parse_bool_expr()};
            post_set_in_reif(x, s, r);
          }
          return true;
        }
        if (name == "logical_all_different_int") {
          expect(fzn_tok_kind::lparen, "expected '('");
          const std::vector<fzn_output_elem> xs {parse_var_array_expr(false)};
          std::vector<var>                   vars;
          vars.reserve(xs.size());
          for (const fzn_output_elem& e : xs) {
            vars.push_back(materialize(e));
          }
          problem_.model.all_different(vars, consistency::domain);
          return true;
        }
        if (name == "logical_table_int" || name == "logical_table_bool") {
          expect(fzn_tok_kind::lparen, "expected '('");
          post_table(name == "logical_table_bool", line, col);
          return true;
        }
        if (name == "logical_array_int_minimum" || name == "array_int_minimum"
            || name == "logical_array_int_maximum" || name == "array_int_maximum") {
          expect(fzn_tok_kind::lparen, "expected '('");
          post_array_extremum(name == "logical_array_int_maximum" || name == "array_int_maximum", line, col);
          return true;
        }
        return false;
      }

      constexpr void parse_constraint()
      {
        bump(); // 'constraint'
        const std::size_t      name_line {cur_.line};
        const std::size_t      name_col  {cur_.column};
        const std::string_view name      {expect_ident()};
        if (name == "int_lin_eq") {
          expect(fzn_tok_kind::lparen, "expected '(' after constraint name");
          const std::vector<std::int64_t>    as {parse_par_array_expr(false)};
          expect(fzn_tok_kind::comma, "expected ',' in linear constraint");
          const std::vector<fzn_output_elem> bs {parse_var_array_expr(false)};
          expect(fzn_tok_kind::comma, "expected ',' in linear constraint");
          const std::int64_t                 c  {parse_par_int_expr()};
          const linear_expr                  e  {build_linear_sum(as, bs, c, name_line, name_col)};
          expect(fzn_tok_kind::rparen, "expected ')' after constraint arguments");
          const fzn_ann_info anns               {parse_annotations(false, false)};
          expect(fzn_tok_kind::semi, "expected ';' after constraint");
          problem_.model.add({.expr = e, .rel = relation::equal},
                             anns.domain ? consistency::domain : consistency::bounds);
          return;
        }
        const bool             handled   {try_dispatch_linear(name, name_line, name_col)
                                          || try_dispatch_arith_and_bool(name, name_line, name_col)
                                          || try_dispatch_global(name, name_line, name_col)};
        if (!handled) {
          fzn_fail("unsupported constraint '" + std::string {name} + "'", name_line, name_col);
        }
        expect(fzn_tok_kind::rparen, "expected ')' after constraint arguments");
        (void)parse_annotations(false, false);
        expect(fzn_tok_kind::semi, "expected ';' after constraint");
      }

      [[nodiscard]] static constexpr variable_selection map_var_choice(std::string_view name) noexcept
      {
        if (name == "input_order") {
          return variable_selection::input_order;
        }
        if (name == "first_fail") {
          return variable_selection::first_fail;
        }
        if (name == "anti_first_fail") {
          return variable_selection::anti_first_fail;
        }
        if (name == "smallest") {
          return variable_selection::smallest;
        }
        if (name == "largest") {
          return variable_selection::largest;
        }
        return variable_selection::dom_wdeg;
      }

      [[nodiscard]] static constexpr value_selection map_val_choice(std::string_view name) noexcept
      {
        if (name == "indomain_max") {
          return value_selection::max;
        }
        if (name == "indomain_split") {
          return value_selection::split;
        }
        if (name == "indomain_median") {
          return value_selection::median;
        }
        if (name == "indomain_random") {
          return value_selection::random;
        }
        return value_selection::min;
      }

      constexpr void parse_leaf_search(bool is_bool)
      {
        const std::size_t start_line             {cur_.line};
        const std::size_t start_col              {cur_.column};
        expect(fzn_tok_kind::lparen, "expected '(' after search annotation");
        const std::vector<fzn_output_elem> elems {parse_var_array_expr(is_bool)};
        expect(fzn_tok_kind::comma, "expected ',' in search annotation");
        const std::string_view var_sel           {expect_ident()};
        expect(fzn_tok_kind::comma, "expected ',' in search annotation");
        const std::string_view val_sel           {expect_ident()};
        skip_remaining_paren_args(start_line, start_col);
        branch_group g;
        g.variables = map_var_choice(var_sel);
        g.values    = map_val_choice(val_sel);
        for (const fzn_output_elem& e : elems) {
          if (e.is_var) {
            g.vars.push_back(e.variable);
          }
        }
        if (!g.vars.empty()) {
          problem_.search_groups.push_back(std::move(g));
        }
      }

      constexpr void parse_solve_annotations()
      {
        while (cur_.kind == fzn_tok_kind::colon_colon) {
          bump();
          std::string_view ann_name  {expect_ident()};
          std::size_t      seq_depth {0};
          while (true) {
            if (ann_name == "seq_search") {
              expect(fzn_tok_kind::lparen, "expected '(' after seq_search");
              expect(fzn_tok_kind::lbracket, "expected '[' in seq_search");
              if (cur_.kind == fzn_tok_kind::rbracket) {
                bump();
                expect(fzn_tok_kind::rparen, "expected ')' after seq_search");
              }
              else {
                ++seq_depth;
                ann_name = expect_ident();
                continue;
              }
            }
            else if (ann_name == "int_search" || ann_name == "bool_search") {
              parse_leaf_search(ann_name == "bool_search");
            }
            else {
              skip_annotation_args();
            }
            bool next_item {false};
            while (seq_depth > 0U) {
              if (cur_.kind == fzn_tok_kind::comma) {
                bump();
                ann_name  = expect_ident();
                next_item = true;
                break;
              }
              expect(fzn_tok_kind::rbracket, "expected ']' in seq_search");
              expect(fzn_tok_kind::rparen, "expected ')' after seq_search");
              --seq_depth;
            }
            if (!next_item) {
              break;
            }
          }
        }
      }

      constexpr void parse_solve()
      {
        bump(); // 'solve'
        parse_solve_annotations();
        const std::size_t      line {cur_.line};
        const std::size_t      col  {cur_.column};
        const std::string_view kind {expect_ident()};
        if (kind == "satisfy") {
          expect(fzn_tok_kind::semi, "expected ';' after solve item");
          return;
        }
        if (kind == "minimize") {
          const fzn_output_elem obj {parse_int_expr()};
          expect(fzn_tok_kind::semi, "expected ';' after solve item");
          problem_.model.minimize(to_linear(obj));
          return;
        }
        if (kind == "maximize") {
          const fzn_output_elem obj {parse_int_expr()};
          expect(fzn_tok_kind::semi, "expected ';' after solve item");
          problem_.model.maximize(to_linear(obj));
          return;
        }
        fzn_fail("expected 'satisfy', 'minimize', or 'maximize'", line, col);
      }

      fzn_lexer                                    lexer_;
      fzn_token                                    cur_;
      fzn_problem                                  problem_;
      fzn_symbol_table                             names_;
      std::vector<fzn_symbol>                      symbols_;
      std::vector<fzn_int_set>                     sets_;
      std::vector<std::vector<std::int64_t>>       par_arrays_;
      std::vector<std::vector<std::size_t>>        par_set_arrays_;
      std::vector<std::vector<fzn_output_elem>>    var_arrays_;
    };

    //! \brief Formats one scalar output element into \p out.
    constexpr void append_output_value(std::string&                     out,
                                       const fzn_output_elem&           elem,
                                       bool                             is_bool,
                                       const std::vector<std::int64_t>& values)
    {
      std::int64_t val {elem.constant};
      if (elem.is_var) {
        if (elem.variable.id >= values.size()) {
          throw std::out_of_range("logical::csp::format_flatzinc_solution: variable index out of range");
        }
        val = values[elem.variable.id];
      }
      if (is_bool) {
        out += val != 0 ? "true" : "false";
      }
      else {
        fzn_append_int(out, val);
      }
    }
  } // namespace detail

  /*!
   * \brief Parses FlatZinc 1.6 text into a `logical::csp::model` and its output specification.
   *
   *        Search annotations on `solve` (and non-output annotations on declarations and constraints) are parsed
   *        iteratively and ignored. Empty variable domains produce an unsatisfiable model.
   *
   * \param text The FlatZinc source text.
   * \return The built model and the ordered list of `output_var` / `output_array` items.
   * \throws parse_error           On syntax errors, type mismatches, duplicate or unknown identifiers, out-of-range
   *                               literals, unbounded integer variables, or unsupported constraints (the message names
   *                               the offending constraint).
   * \throws std::out_of_range     If a domain bound or linear coefficient exceeds the model's limits.
   * \throws std::length_error     If a variable domain spans more than `max_domain_width` values.
   */
  [[nodiscard]] constexpr fzn_problem parse_flatzinc(std::string_view text)
  {
    detail::fzn_parser parser {text};
    return parser.parse();
  }

  /*!
   * \brief Formats a solution vector in standard FlatZinc output syntax: one assignment line per `output_var` or
   *        `output_array` item (without the trailing `----------` separator).
   * \param problem The parsed FlatZinc problem.
   * \param values  The solution values indexed by variable id (as returned by `solve` or `searcher`).
   * \return The formatted FlatZinc output lines.
   * \throws std::out_of_range If an output item references a variable index not present in \p values.
   */
  [[nodiscard]] constexpr std::string format_flatzinc_solution(const fzn_problem&               problem,
                                                               const std::vector<std::int64_t>& values)
  {
    std::string out;
    for (const fzn_output& item : problem.outputs) {
      out += item.name;
      out += " = ";
      if (!item.is_array) {
        detail::append_output_value(out, item.elements[0], item.is_bool, values);
      }
      else {
        if (!item.dims.empty()) {
          out += "array";
          detail::fzn_append_int(out, static_cast<std::int64_t>(item.dims.size()));
          out += "d(";
          for (const auto& [lo, hi] : item.dims) {
            detail::fzn_append_int(out, lo);
            out += "..";
            detail::fzn_append_int(out, hi);
            out += ", ";
          }
        }
        out += '[';
        for (std::size_t i {0}; i < item.elements.size(); ++i) {
          if (i > 0U) {
            out += ", ";
          }
          detail::append_output_value(out, item.elements[i], item.is_bool, values);
        }
        out += ']';
        if (!item.dims.empty()) {
          out += ')';
        }
      }
      out += ";\n";
    }
    return out;
  }
} // namespace logical::csp

#endif // LOGICAL_CSP_FLATZINC_HPP

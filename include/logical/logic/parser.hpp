/*!
 * \file parser.hpp
 * \brief A reader for a subset of Prolog's syntax: facts, rules `h :- b1, b2.`, queries `?- g.`, atoms (plain,
 *        symbolic and quoted), variables, integers, compound terms, lists `[a, b | T]`, the standard operators and
 *        line (`%`) and block comments. Errors are `parse_error`s carrying the line and column.
 *
 *        Its one key idea: an operator-precedence parser over a fixed table of the ISO operators the library's
 *        engines understand (`:-`, `;`, `->`, `,`, `\+`, the comparisons, `is`, the arithmetic operators), reading
 *        terms straight into a `term_store`. Each clause's variables are scoped to it, `_` being fresh at every
 *        occurrence. Everything is `constexpr`, so a program written as a string literal can be read and run by the
 *        compiler.
 */
#ifndef LOGICAL_LOGIC_PARSER_HPP
#define LOGICAL_LOGIC_PARSER_HPP

#include "term.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical::logic {

  /*!
   * \brief A syntax error, with the position (from 1) of the offending character or token.
   */
  class parse_error : public std::invalid_argument
  {
  public:

    /*!
     * \brief An error at `line`, `column`.
     * \param message What is wrong.
     * \param line The line, from 1.
     * \param column The column, from 1, in bytes.
     */
    parse_error(const std::string& message,
                std::size_t        line,
                std::size_t        column)
      : std::invalid_argument("line " + detail::integer_string(static_cast<std::int64_t>(line)) + ", column "
                              + detail::integer_string(static_cast<std::int64_t>(column)) + ": " + message),
        line_ {line}, column_ {column}
    {}

    //! \brief The line of the error, from 1.
    [[nodiscard]] std::size_t line() const noexcept
    {
      return line_;
    }

    //! \brief The column of the error, from 1.
    [[nodiscard]] std::size_t column() const noexcept
    {
      return column_;
    }

  private:

    std::size_t line_;
    std::size_t column_;
  };

  //! \brief One clause or query read from a program text.
  struct parsed_clause
  {
    term_id term  {no_id};                                   //!< The clause (`H`, or `:-(H, B)`), or the goal of a query.
    bool    query {false};                                   //!< Whether it was a query `?- G.`.
    //! \brief Its named variables (`_` excluded) and their terms, in order of first occurrence.
    std::vector<std::pair<std::string, term_id>> variables;
    std::size_t                                  line   {0}; //!< The line where it starts.
    std::size_t                                  column {0}; //!< The column where it starts.
  };

  //! \brief The associativity class of an operator, as in ISO Prolog.
  enum class operator_type : std::uint8_t
  {
    xfx, //!< Infix, both arguments of lower priority.
    xfy, //!< Infix, right-associative.
    yfx, //!< Infix, left-associative.
    fy,  //!< Prefix, its argument up to its own priority.
    fx   //!< Prefix, its argument of lower priority.
  };

  //! \brief An entry of the operator table.
  struct operator_def
  {
    std::string_view name;     //!< Its name.
    int              priority; //!< Its priority, 1 to 1200.
    operator_type    type;     //!< Its type.
  };

  //! \brief The operators the reader knows (a subset of ISO Prolog's table).
  inline constexpr std::array<operator_def, 31> operator_table {{
    {.name = ":-", .priority = 1200, .type = operator_type::xfx},
    {.name = ":-", .priority = 1200, .type = operator_type::fx},
    {.name = "?-", .priority = 1200, .type = operator_type::fx},
    {.name = ";", .priority = 1100, .type = operator_type::xfy},
    {.name = "->", .priority = 1050, .type = operator_type::xfy},
    {.name = ",", .priority = 1000, .type = operator_type::xfy},
    {.name = "\\+", .priority = 900, .type = operator_type::fy},
    {.name = "=", .priority = 700, .type = operator_type::xfx},
    {.name = "\\=", .priority = 700, .type = operator_type::xfx},
    {.name = "==", .priority = 700, .type = operator_type::xfx},
    {.name = "\\==", .priority = 700, .type = operator_type::xfx},
    {.name = "is", .priority = 700, .type = operator_type::xfx},
    {.name = "<", .priority = 700, .type = operator_type::xfx},
    {.name = ">", .priority = 700, .type = operator_type::xfx},
    {.name = "=<", .priority = 700, .type = operator_type::xfx},
    {.name = ">=", .priority = 700, .type = operator_type::xfx},
    {.name = "=:=", .priority = 700, .type = operator_type::xfx},
    {.name = "=\\=", .priority = 700, .type = operator_type::xfx},
    {.name = "+", .priority = 500, .type = operator_type::yfx},
    {.name = "-", .priority = 500, .type = operator_type::yfx},
    {.name = "/\\", .priority = 500, .type = operator_type::yfx},
    {.name = "\\/", .priority = 500, .type = operator_type::yfx},
    {.name = "*", .priority = 400, .type = operator_type::yfx},
    {.name = "/", .priority = 400, .type = operator_type::yfx},
    {.name = "//", .priority = 400, .type = operator_type::yfx},
    {.name = "mod", .priority = 400, .type = operator_type::yfx},
    {.name = "rem", .priority = 400, .type = operator_type::yfx},
    {.name = "-", .priority = 200, .type = operator_type::fy},
    {.name = "+", .priority = 200, .type = operator_type::fy},
    {.name = "\\", .priority = 200, .type = operator_type::fy},
    {.name = "^", .priority = 200, .type = operator_type::xfy},
  }};

  namespace detail {

    enum class token_kind : std::uint8_t
    {
      name,     //!< An atom: identifier, symbol characters, solo character or quoted.
      variable, //!< A variable name.
      integer,  //!< An unsigned integer literal (its magnitude).
      punct,    //!< One of `( ) [ ] { } , |`.
      end,      //!< The end of a clause: `.` followed by layout or the end of the text.
      eof       //!< The end of the text.
    };

    struct token
    {
      token_kind    kind          {token_kind::eof};
      std::string   text;
      std::uint64_t magnitude     {0};
      std::size_t   line          {1};
      std::size_t   column        {1};
      bool          layout_before {false}; //!< Whether layout or a comment precedes it.
      bool          quoted        {false}; //!< Whether it is a quoted atom (never an operator then).
    };

    //! \brief The table entry of the infix or prefix operator `name`, or an entry of priority 0 when there is none.
    [[nodiscard]] constexpr operator_def find_operator(std::string_view name,
                                                       bool             prefix)
    {
      for (const operator_def& op : operator_table) {
        const bool is_prefix {op.type == operator_type::fy || op.type == operator_type::fx};
        if (op.name == name && is_prefix == prefix) {
          return op;
        }
      }
      return {.name = name, .priority = 0, .type = operator_type::xfx};
    }

    //! \brief Splits a text into tokens.
    class lexer
    {
    public:

      constexpr explicit lexer(std::string_view text) : text_ {text}
      {}

      [[nodiscard]] constexpr std::vector<token> run()
      {
        std::vector<token> out;
        while (true) {
          const bool layout {skip_layout()};
          token      t;
          t.line          = line_;
          t.column        = column_;
          t.layout_before = layout;
          if (pos_ == text_.size()) {
            out.push_back(std::move(t));
            return out;
          }
          const char c {text_[pos_]};
          if (is_digit(c)) {
            t.kind = token_kind::integer;
            std::uint64_t value {0};
            while (pos_ < text_.size() && is_digit(text_[pos_])) {
              const auto digit {static_cast<std::uint64_t>(text_[pos_] - '0')};
              if (value > ((std::uint64_t {1} << 63U) - digit) / 10U) {
                fail("integer literal out of range", t.line, t.column);
              }
              value = (value * 10U) + digit;
              advance();
            }
            t.magnitude = value;
          }
          else if (is_alnum(c)) {
            t.kind = is_lower(c) ? token_kind::name : token_kind::variable;
            while (pos_ < text_.size() && is_alnum(text_[pos_])) {
              t.text += text_[pos_];
              advance();
            }
          }
          else if (c == '\'') {
            t.kind   = token_kind::name;
            t.quoted = true;
            advance();
            read_quoted(t);
          }
          else if (c == '.' && end_follows()) {
            t.kind = token_kind::end;
            advance();
          }
          else if (is_symbol_char(c)) {
            t.kind = token_kind::name;
            while (pos_ < text_.size() && is_symbol_char(text_[pos_])) {
              t.text += text_[pos_];
              advance();
            }
          }
          else if (c == '!' || c == ';') {
            t.kind = token_kind::name;
            t.text = std::string(1, c);
            advance();
          }
          else if (std::string_view {"()[]{},|"}.find(c) != std::string_view::npos) {
            t.kind = token_kind::punct;
            t.text = std::string(1, c);
            advance();
          }
          else {
            fail(std::string {"unexpected character '"} + c + "'", line_, column_);
          }
          out.push_back(std::move(t));
        }
      }

    private:

      constexpr void advance()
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

      //! \brief Whether a `.` at the present position ends a clause: layout, `%` or the end of text follows it.
      [[nodiscard]] constexpr bool end_follows() const
      {
        if (pos_ + 1 == text_.size()) {
          return true;
        }
        const char n {text_[pos_ + 1]};
        return n == ' ' || n == '\t' || n == '\n' || n == '\r' || n == '%';
      }

      //! \brief Skips spaces and comments; returns whether it skipped anything.
      constexpr bool skip_layout()
      {
        bool skipped {false};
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
          else if (c == '/' && pos_ + 1 < text_.size() && text_[pos_ + 1] == '*') {
            const std::size_t line   {line_};
            const std::size_t column {column_};
            advance();
            advance();
            while (pos_ + 1 < text_.size() && (text_[pos_] != '*' || text_[pos_ + 1] != '/')) {
              advance();
            }
            if (pos_ + 1 >= text_.size()) {
              fail("unterminated block comment", line, column);
            }
            advance();
            advance();
          }
          else {
            return skipped;
          }
          skipped = true;
        }
        return skipped;
      }

      constexpr void read_quoted(token& t)
      {
        while (true) {
          if (pos_ == text_.size()) {
            fail("unterminated quoted atom", t.line, t.column);
          }
          const char c {text_[pos_]};
          advance();
          if (c == '\'') {
            if (pos_ < text_.size() && text_[pos_] == '\'') {
              t.text += '\'';
              advance();
              continue;
            }
            return;
          }
          if (c == '\\') {
            if (pos_ == text_.size()) {
              fail("unterminated quoted atom", t.line, t.column);
            }
            const char e {text_[pos_]};
            advance();
            if (e == 'n') {
              t.text += '\n';
            }
            else if (e == 't') {
              t.text += '\t';
            }
            else if (e == '\\' || e == '\'' || e == '"' || e == '`') {
              t.text += e;
            }
            else {
              fail(std::string {"unknown escape '\\"} + e + "'", line_, column_ - 1);
            }
            continue;
          }
          if (c == '\n') {
            fail("newline in quoted atom", t.line, t.column);
          }
          t.text += c;
        }
      }

      [[noreturn]] static void fail(const std::string& message,
                                    std::size_t        line,
                                    std::size_t        column)
      {
        throw parse_error(message, line, column);
      }

      std::string_view text_;
      std::size_t      pos_    {0};
      std::size_t      line_   {1};
      std::size_t      column_ {1};
    };

    //! \brief Reads clauses from tokens into a store.
    class reader
    {
    public:

      constexpr reader(term_store&        store,
                       std::vector<token> tokens) : store_ {store}, tokens_ {std::move(tokens)}
      {}

      //! \brief The next token, where an error about what follows is reported.
      [[nodiscard]] constexpr const token& next() const
      {
        return peek();
      }

      //! \brief Whether only the end of text remains.
      [[nodiscard]] constexpr bool at_eof() const
      {
        return peek().kind == token_kind::eof;
      }

      //! \brief Reads one clause ended by `.`; `final_end_optional` accepts the end of text in place of the `.`.
      constexpr parsed_clause clause(bool final_end_optional)
      {
        variables_.clear();
        parsed_clause out;
        out.line   = peek().line;
        out.column = peek().column;
        out.term   = parse(1200).first;
        const token& t {peek()};
        if (t.kind == token_kind::end) {
          ++pos_;
        }
        else if (!final_end_optional || t.kind != token_kind::eof) {
          fail_at(t, "operator expected");
        }
        out.variables = std::move(variables_);
        if (store_.is_compound(out.term) && store_.arity(out.term) == 1 && store_.name(out.term) == "?-") {
          out.query = true;
          out.term  = store_.arg(out.term, 0);
        }
        return out;
      }

    private:

      [[nodiscard]] constexpr const token& peek(std::size_t ahead = 0) const
      {
        const std::size_t at {pos_ + ahead};
        return tokens_[std::min(at, tokens_.size() - 1)];
      }

      [[noreturn]] static void fail_at(const token&       t,
                                       const std::string& message)
      {
        throw parse_error(message, t.line, t.column);
      }

      constexpr void expect_punct(std::string_view text)
      {
        const token& t {peek()};
        if (t.kind != token_kind::punct || t.text != text) {
          fail_at(t, "expected '" + std::string {text} + "'");
        }
        ++pos_;
      }

      //! \brief Whether `t` cannot start a term: what a prefix operator before it must then be read as an atom.
      [[nodiscard]] static constexpr bool ends_term(const token& t)
      {
        if (t.kind == token_kind::end || t.kind == token_kind::eof) {
          return true;
        }
        if (t.kind == token_kind::punct) {
          return t.text == ")" || t.text == "]" || t.text == "}" || t.text == "," || t.text == "|";
        }
        return false;
      }

      [[nodiscard]] constexpr bool is_open_ct(std::size_t ahead) const
      {
        const token& t {peek(ahead)};
        return t.kind == token_kind::punct && t.text == "(" && !t.layout_before;
      }

      constexpr term_id variable(const std::string& name)
      {
        if (name == "_") {
          return store_.variable();
        }
        for (const auto& [known, id] : variables_) {
          if (known == name) {
            return id;
          }
        }
        const term_id id {store_.variable(name)};
        variables_.emplace_back(name, id);
        return id;
      }

      //! \brief The arguments of a compound term or the elements of a list, at priority 999, separated by `,`.
      constexpr std::vector<term_id> arguments()
      {
        std::vector<term_id> args {parse(999).first};
        while (peek().kind == token_kind::punct && peek().text == ",") {
          ++pos_;
          args.push_back(parse(999).first);
        }
        return args;
      }

      constexpr std::pair<term_id, int> primary(int max_priority)
      {
        const token t {peek()};
        ++pos_;
        switch (t.kind) {
          case token_kind::integer:
            if (t.magnitude > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
              fail_at(t, "integer literal out of range");
            }
            return {store_.integer(static_cast<std::int64_t>(t.magnitude)), 0};
          case token_kind::variable:
            return {variable(t.text), 0};
          case token_kind::punct:
            if (t.text == "(") {
              const term_id inner {parse(1200).first};
              expect_punct(")");
              return {inner, 0};
            }
            if (t.text == "[") {
              if (peek().kind == token_kind::punct && peek().text == "]") {
                ++pos_;
                return {named(std::string {"[]"}), 0};
              }
              const std::vector<term_id> elements {arguments()};
              term_id                    tail     {no_id};
              if (peek().kind == token_kind::punct && peek().text == "|") {
                ++pos_;
                tail = parse(999).first;
              }
              expect_punct("]");
              return {store_.list(elements, tail), 0};
            }
            if (t.text == "{") {
              if (peek().kind == token_kind::punct && peek().text == "}") {
                ++pos_;
                return {named(std::string {"{}"}), 0};
              }
              const term_id inner   {parse(1200).first};
              expect_punct("}");
              const term_id args[1] {inner};
              return {store_.compound("{}", args), 0};
            }
            fail_at(t, "unexpected '" + t.text + "'");
          case token_kind::name:
            return name_term(t, max_priority);
          default: // the end of a clause or of the text
            break;
        }
        fail_at(t, "unexpected end of clause");
      }

      //! \brief An atom just read, possibly the functor of a compound term `[](…)`/`{}(…)`.
      constexpr term_id named(const std::string& name)
      {
        if (is_open_ct(0)) {
          ++pos_;
          const std::vector<term_id> args {arguments()};
          expect_punct(")");
          return store_.compound(name, args);
        }
        return store_.atom(name);
      }

      constexpr std::pair<term_id, int> name_term(const token& t,
                                                  int          max_priority)
      {
        if (is_open_ct(0)) {
          return {named(t.text), 0};
        }
        if (!t.quoted && t.text == "-" && peek().kind == token_kind::integer && !peek().layout_before) {
          const token n {peek()};
          ++pos_;
          if (n.magnitude == (std::uint64_t {1} << 63U)) {
            return {store_.integer(std::numeric_limits<std::int64_t>::min()), 0};
          }
          return {store_.integer(-static_cast<std::int64_t>(n.magnitude)), 0};
        }
        const operator_def prefix {t.quoted ? operator_def {.name = t.text, .priority = 0, .type = operator_type::fx}
                                              : find_operator(t.text, true)};
        if (prefix.priority != 0 && !ends_term(peek())) {
          const token& next          {peek()};
          const bool   next_is_infix {next.kind == token_kind::name && !next.quoted && !is_open_ct(1)
                                      && find_operator(next.text, false).priority != 0
                                      && find_operator(next.text, true).priority == 0};
          if (!next_is_infix) {
            if (prefix.priority > max_priority) {
              fail_at(t, "operator priority clash");
            }
            const int     operand_max {prefix.type == operator_type::fy ? prefix.priority : prefix.priority - 1};
            const term_id operand     {parse(operand_max).first};
            const term_id args[1]     {operand};
            return {store_.compound(t.text, args), prefix.priority};
          }
        }
        return {store_.atom(t.text), 0};
      }

      //! \brief A term of priority at most `max_priority`, and its priority.
      constexpr std::pair<term_id, int> parse(int max_priority)
      {
        auto [left, left_priority] {primary(max_priority)};
        while (true) {
          const token& t {peek()};
          std::string  name;
          if (t.kind == token_kind::name && !t.quoted) {
            name = t.text;
          }
          else if (t.kind == token_kind::punct && t.text == ",") {
            name = ",";
          }
          else {
            break;
          }
          const operator_def op {find_operator(name, false)};
          if (op.priority == 0) {
            break;
          }
          const int left_max  {op.type == operator_type::yfx ? op.priority : op.priority - 1};
          const int right_max {op.type == operator_type::xfy ? op.priority : op.priority - 1};
          if (op.priority > max_priority || left_priority > left_max) {
            break;
          }
          ++pos_;
          const term_id right   {parse(right_max).first};
          const term_id args[2] {left, right};
          left          = store_.compound(name, args);
          left_priority = op.priority;
        }
        return {left, left_priority};
      }

      term_store&                                  store_;
      std::vector<token>                           tokens_;
      std::size_t                                  pos_ {0};
      std::vector<std::pair<std::string, term_id>> variables_;
    };
  } // namespace detail

  /*!
   * \brief Reads every clause and query of a program text into `store`.
   * \param store Where the terms go.
   * \param text The program: clauses and queries, each ended by a `.` followed by layout or the end of text.
   * \return The clauses and queries in order.
   * \throws parse_error On a syntax error.
   */
  constexpr std::vector<parsed_clause> parse_program(term_store&      store,
                                                     std::string_view text)
  {
    detail::reader             reader {store, detail::lexer {text}.run()};
    std::vector<parsed_clause> out;
    while (!reader.at_eof()) {
      out.push_back(reader.clause(false));
    }
    return out;
  }

  /*!
   * \brief Reads one term (a goal, a clause or a query) into `store`; a final `.` is optional.
   * \param store Where the term goes.
   * \param text The term.
   * \return It, with its named variables; `query` is set when it was written `?- G`.
   * \throws parse_error On a syntax error, an empty text, or text after the term.
   */
  constexpr parsed_clause parse_term(term_store&      store,
                                     std::string_view text)
  {
    detail::reader reader {store, detail::lexer {text}.run()};
    parsed_clause  out    {reader.clause(true)};
    if (!reader.at_eof()) {
      throw parse_error("text after the term", reader.next().line, reader.next().column);
    }
    return out;
  }
} // namespace logical::logic

#endif // LOGICAL_LOGIC_PARSER_HPP

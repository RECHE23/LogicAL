/*!
 * \file parser.hpp
 * \brief A reader for a subset of Prolog's syntax: facts, rules `h :- b1, b2.`, queries `?- g.`, atoms (plain,
 *        symbolic and quoted), variables, integers, compound terms, lists `[a, b | T]`, the standard operators and
 *        line (`%`) and block comments. Errors are `parse_error`s carrying the line and column.
 *
 *        Its one key idea: an operator-precedence parser over a fixed table of the ISO operators the library's
 *        engines understand (`:-`, `;`, `->`, `,`, `\+`, the comparisons, `is`, the arithmetic operators), reading
 *        terms straight into a `term_store` with a stack of its own for the constructs still open, and tokens read one
 *        at a time: a term nested a million deep costs memory in proportion, never native stack. Each clause's variables are scoped to it, `_` being fresh at every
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

  //! \brief The limits of the reader.
  struct parse_options
  {
    //! \brief The most constructs open at once (parentheses, brackets, braces, argument lists, operators awaiting an
    //!        operand), past which reading stops with a `parse_error`; 0, the default, for no limit but memory: the
    //!        reader keeps them on a stack of its own, never the native one.
    std::size_t max_depth {0};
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

      //! \brief The next token; past the end of the text, an `eof` token each time.
      [[nodiscard]] constexpr token next()
      {
        const bool layout {skip_layout()};
        token      t;
        t.line          = line_;
        t.column        = column_;
        t.layout_before = layout;
        if (pos_ == text_.size()) {
          return t;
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
        return t;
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

    //! \brief Reads clauses from a text into a store, with an explicit stack of the constructs still open: the
    //!        depth of nesting is bounded by memory (or by `max_depth`), never by the native stack.
    class reader
    {
    public:

      constexpr reader(term_store&      store,
                       std::string_view text,
                       std::size_t      max_depth) : store_ {store}, lexer_ {text}, max_depth_ {max_depth}
      {}

      //! \brief The next token, where an error about what follows is reported.
      [[nodiscard]] constexpr const token& next()
      {
        return peek();
      }

      //! \brief Whether only the end of text remains.
      [[nodiscard]] constexpr bool at_eof()
      {
        return peek().kind == token_kind::eof;
      }

      //! \brief Reads one clause ended by `.`; `final_end_optional` accepts the end of text in place of the `.`.
      constexpr parsed_clause clause(bool final_end_optional)
      {
        for (const symbol_id s : named_) {
          by_name_[s] = no_id;
        }
        named_.clear();
        variables_.clear();
        parsed_clause out;
        out.line   = peek().line;
        out.column = peek().column;
        out.term   = parse();
        const token& t {peek()};
        if (t.kind == token_kind::end) {
          (void)take();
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

      //! \brief A construct read in part: what the term being read will become part of.
      enum class frame_kind : std::uint8_t
      {
        top,       //!< The clause itself.
        paren,     //!< `( … )`.
        brace,     //!< `{ … }`.
        arguments, //!< The arguments of `f( … )`, those read so far on `items_`.
        list,      //!< The elements of `[ … ]`, those read so far on `items_`.
        tail,      //!< The tail after `|` of a list.
        prefix,    //!< The operand of a prefix operator.
        infix      //!< The right operand of an infix operator, the left one held.
      };

      struct frame
      {
        frame_kind  kind      {frame_kind::top};
        int         inner_max {1200};  //!< The highest priority the term read inside may have.
        symbol_id   name      {no_id}; //!< The functor or operator.
        int         priority  {0};     //!< An operator's priority: the result's.
        term_id     left      {no_id}; //!< An infix operator's left operand.
        std::size_t items     {0};     //!< Where this construct's arguments or elements start on `items_`.
      };

      [[nodiscard]] constexpr const token& peek(std::size_t ahead = 0)
      {
        while (buffered_ <= ahead) {
          look_[buffered_++] = lexer_.next();
        }
        return look_[ahead];
      }

      constexpr token take()
      {
        (void)peek();
        token t {std::move(look_[0])};
        look_[0] = std::move(look_[1]);
        --buffered_;
        return t;
      }

      [[noreturn]] static void fail_at(const token&       t,
                                       const std::string& message)
      {
        throw parse_error(message, t.line, t.column);
      }

      [[nodiscard]] constexpr bool punct_is(std::size_t      ahead,
                                            std::string_view text)
      {
        const token& t {peek(ahead)};
        return t.kind == token_kind::punct && t.text == text;
      }

      constexpr void expect_punct(std::string_view text)
      {
        if (!punct_is(0, text)) {
          fail_at(peek(), "expected '" + std::string {text} + "'");
        }
        (void)take();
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

      [[nodiscard]] constexpr bool is_open_ct(std::size_t ahead)
      {
        const token& t {peek(ahead)};
        return t.kind == token_kind::punct && t.text == "(" && !t.layout_before;
      }

      constexpr term_id variable(const std::string& name)
      {
        if (name == "_") {
          return store_.variable();
        }
        const symbol_id s {store_.symbols().intern(name)};
        if (by_name_.size() <= s) {
          by_name_.resize(static_cast<std::size_t>(s) + 1, no_id);
        }
        if (by_name_[s] == no_id) {
          by_name_[s] = store_.variable(name);
          named_.push_back(s);
          variables_.emplace_back(name, by_name_[s]);
        }
        return by_name_[s];
      }

      constexpr void open(const frame& f,
                          const token& at)
      {
        if (max_depth_ != 0 && frames_.size() > max_depth_) {
          fail_at(at, "nesting deeper than the limit");
        }
        frames_.push_back(f);
      }

      //! \brief Starts reading a term at the present frame's priority: either one is complete (`true`, in `term`
      //!        and `priority`), or a construct was opened whose inner term must be read next (`false`).
      constexpr bool start_term(term_id& term,
                                int&     priority)
      {
        const int   max_priority {frames_.back().inner_max};
        const token t            {take()};
        priority = 0;
        switch (t.kind) {
          case token_kind::integer:
            if (t.magnitude > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
              fail_at(t, "integer literal out of range");
            }
            term = store_.integer(static_cast<std::int64_t>(t.magnitude));
            return true;
          case token_kind::variable:
            term = variable(t.text);
            return true;
          case token_kind::punct:
            if (t.text == "(") {
              open({.kind = frame_kind::paren, .inner_max = 1200}, t);
              return false;
            }
            if (t.text == "[") {
              if (punct_is(0, "]")) {
                (void)take();
                return named("[]", term, t);
              }
              open({.kind = frame_kind::list, .inner_max = 999, .items = items_.size()}, t);
              return false;
            }
            if (t.text == "{") {
              if (punct_is(0, "}")) {
                (void)take();
                return named("{}", term, t);
              }
              open({.kind = frame_kind::brace, .inner_max = 1200}, t);
              return false;
            }
            fail_at(t, "unexpected '" + t.text + "'");
          case token_kind::name:
            break;
          default: // the end of a clause or of the text
            fail_at(t, "unexpected end of clause");
        }
        if (is_open_ct(0)) {
          return named(t.text, term, t);
        }
        if (!t.quoted && t.text == "-" && peek().kind == token_kind::integer && !peek().layout_before) {
          const token n {take()};
          term = n.magnitude == (std::uint64_t {1} << 63U) ? store_.integer(std::numeric_limits<std::int64_t>::min())
                                                           : store_.integer(-static_cast<std::int64_t>(n.magnitude));
          return true;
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
            open({.kind      = frame_kind::prefix,
                  .inner_max = prefix.type == operator_type::fy ? prefix.priority : prefix.priority - 1,
                  .name      = store_.symbols().intern(t.text),
                  .priority  = prefix.priority},
                 t);
            return false;
          }
        }
        term = store_.atom(t.text);
        return true;
      }

      //! \brief An atom just read, or the functor of a compound term when `(` follows it at once.
      constexpr bool named(std::string_view name,
                           term_id&         term,
                           const token&     at)
      {
        if (is_open_ct(0)) {
          (void)take();
          open({.kind = frame_kind::arguments, .inner_max = 999, .name = store_.symbols().intern(name), .items = items_.size()},
               at);
          return false;
        }
        term = store_.atom(name);
        return true;
      }

      //! \brief An infix operator that may follow a term of priority `priority` in the present frame, if any.
      constexpr bool infix_follows(int           priority,
                                   operator_def& op)
      {
        const token& t {peek()};
        std::string  name;
        if (t.kind == token_kind::name && !t.quoted) {
          name = t.text;
        }
        else if (t.kind == token_kind::punct && t.text == ",") {
          name = ",";
        }
        else {
          return false;
        }
        op = find_operator(name, false);
        if (op.priority == 0) {
          return false;
        }
        const int left_max {op.type == operator_type::yfx ? op.priority : op.priority - 1};
        return op.priority <= frames_.back().inner_max && priority <= left_max;
      }

      //! \brief A term of priority at most 1200, read with an explicit stack: operator precedence, each construct
      //!        a frame closed when its term is complete.
      constexpr term_id parse()
      {
        frames_.assign(1, frame {});
        items_.clear();
        term_id term     {no_id};
        int     priority {0};
        bool    complete {false};
        term_id result   {no_id}; // the term, once the top frame closes on it
        while (result == no_id) {
          if (!complete) {
            complete = start_term(term, priority);
            continue;
          }
          operator_def op {};
          if (infix_follows(priority, op)) {
            const token t {take()};
            open({.kind      = frame_kind::infix,
                  .inner_max = op.type == operator_type::xfy ? op.priority : op.priority - 1,
                  .name      = store_.symbols().intern(op.name),
                  .priority  = op.priority,
                  .left      = term},
                 t);
            complete = false;
            continue;
          }
          frame& f {frames_.back()};
          switch (f.kind) {
            case frame_kind::top:
              result = term;
              break;
            case frame_kind::infix: {
                const term_id args[2] {f.left, term};
                term     = store_.compound(f.name, args);
                priority = f.priority;
                frames_.pop_back();
              }
              break;
            case frame_kind::prefix: {
                const term_id args[1] {term};
                term     = store_.compound(f.name, args);
                priority = f.priority;
                frames_.pop_back();
              }
              break;
            case frame_kind::paren:
              expect_punct(")");
              priority = 0;
              frames_.pop_back();
              break;
            case frame_kind::brace: {
                expect_punct("}");
                const term_id args[1] {term};
                term     = store_.compound("{}", args);
                priority = 0;
                frames_.pop_back();
              }
              break;
            case frame_kind::arguments:
              items_.push_back(term);
              if (punct_is(0, ",")) {
                (void)take();
                complete = false;
                break;
              }
              expect_punct(")");
              term = store_.compound(f.name, std::span<const term_id> {items_}.subspan(f.items));
              items_.resize(f.items);
              priority = 0;
              frames_.pop_back();
              break;
            case frame_kind::list:
              items_.push_back(term);
              if (punct_is(0, ",")) {
                (void)take();
                complete = false;
                break;
              }
              if (punct_is(0, "|")) {
                (void)take();
                f.kind   = frame_kind::tail;
                complete = false;
                break;
              }
              expect_punct("]");
              term = store_.list(std::span<const term_id> {items_}.subspan(f.items));
              items_.resize(f.items);
              priority = 0;
              frames_.pop_back();
              break;
            default: // tail
              expect_punct("]");
              term = store_.list(std::span<const term_id> {items_}.subspan(f.items), term);
              items_.resize(f.items);
              priority = 0;
              frames_.pop_back();
              break;
          }
        }
        return result;
      }

      term_store&                                  store_;
      lexer                                        lexer_;
      std::size_t                                  max_depth_;
      token                                        look_[2];
      std::size_t                                  buffered_ {0};
      std::vector<frame>                           frames_;
      std::vector<term_id>                         items_;
      std::vector<term_id>                         by_name_; //!< Per symbol: the clause's variable of that name.
      std::vector<symbol_id>                       named_;   //!< The symbols `by_name_` holds a variable for.
      std::vector<std::pair<std::string, term_id>> variables_;
    };
  } // namespace detail

  /*!
   * \brief Reads every clause and query of a program text into `store`.
   * \param store Where the terms go.
   * \param text The program: clauses and queries, each ended by a `.` followed by layout or the end of text.
   * \param options The limits of the reader.
   * \return The clauses and queries in order.
   * \throws parse_error On a syntax error, or nesting deeper than `options.max_depth`.
   */
  constexpr std::vector<parsed_clause> parse_program(term_store&          store,
                                                     std::string_view     text,
                                                     const parse_options& options = {})
  {
    detail::reader             reader {store, text, options.max_depth};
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
   * \param options The limits of the reader.
   * \return It, with its named variables; `query` is set when it was written `?- G`.
   * \throws parse_error On a syntax error, an empty text, text after the term, or nesting deeper than
   *         `options.max_depth`.
   */
  constexpr parsed_clause parse_term(term_store&          store,
                                     std::string_view     text,
                                     const parse_options& options = {})
  {
    detail::reader reader {store, text, options.max_depth};
    parsed_clause  out    {reader.clause(true)};
    if (!reader.at_eof()) {
      throw parse_error("text after the term", reader.next().line, reader.next().column);
    }
    return out;
  }
} // namespace logical::logic

#endif // LOGICAL_LOGIC_PARSER_HPP

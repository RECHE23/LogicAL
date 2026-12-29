/*!
 * \file syntax.hpp
 * \brief The input language of answer set programs (the ASP-Core-2 subset that gringo reads): its abstract syntax
 *        and its reader.
 *
 *        A program is a sequence of statements ending in `.`: facts `p(1, a).`, rules `h :- b1, not b2, X < Y.`,
 *        disjunctive rules `a ; b :- c.` (`|` also separates), integrity constraints `:- a, not b.`, and the
 *        directives `#show p/2.`, `#show.` and `#const n = 3.`. Terms are integers, constants (`a`, `blue`),
 *        strings (`"text"`), variables (`X`, `_X`, and `_`, anonymous: each occurrence a new variable), function
 *        terms `f(X, a)` and tuples `(1, 2)`, `(1,)`, `()`, arithmetic `+ - * / \ **`, unary `-`, `|t|`, and intervals
 *        `1..n` (in facts and heads, one atom per value; in a body as `X = 1..n`). Argument lists of atoms may hold
 *        pools, `p(1; 2)` and `q(1, a; 2, b)`, read as one rule per alternative. A body literal is an atom, `not`
 *        or `not not` before an atom, or a comparison `= != < <= > >=`. `-p(X)` is the classical negation of `p`.
 *        Comments run from `%` to the end of the line, or between `%*` and `*%`.
 */
#ifndef LOGICAL_ASP_SYNTAX_HPP
#define LOGICAL_ASP_SYNTAX_HPP

#include "../core/error.hpp"
#include "../core/parse_error.hpp"
#include "../core/stop.hpp"
#include "../core/text.hpp"
#include "symbol.hpp"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical::asp {

  //! \brief A syntax error in an ASP program, at a line and a column (see `logical::parse_error`, the base of every
  //!        layer's).
  class parse_error : public ::logical::parse_error
  {
  public:

    using ::logical::parse_error::parse_error;
  };

  namespace detail {
    //! \brief \p size as a 32-bit offset into a flat array of the program or the grounding.
    //! \throws std::length_error Naming \p what when \p size does not fit.
    [[nodiscard]] constexpr std::uint32_t offset(std::size_t size,
                                                 const char* what)
    {
      if (size > std::numeric_limits<std::uint32_t>::max()) {
        throw size_error(what);
      }
      return static_cast<std::uint32_t>(size);
    }
  } // namespace detail

  //! \brief The operation of a term node.
  enum class term_op : std::uint8_t
  {
    value,     //!< A ground integer, constant or string, in `term_node::value`.
    variable,  //!< A variable, `term_node::variable`.
    function,  //!< A function term or tuple of `term_node::arity` arguments, named by `term_node::value`.
    interval,  //!< `a..b`: every integer from a to b.
    negate,    //!< Unary minus.
    absolute,  //!< `|t|`.
    add,       //!< `+`.
    subtract,  //!< `-`.
    multiply,  //!< `*`.
    divide,    //!< `/`, truncating toward zero.
    remainder, //!< `\`, with the sign of the dividend.
    power,     //!< `**`.
  };

  /*!
   * \brief One node of a term, stored after its operands in a program's term arena, so that a term is the
   *        `size` nodes ending at its root.
   */
  struct term_node
  {
    term_op       op         {term_op::value};
    std::uint32_t size       {1};         //!< The nodes of this term, itself included.
    std::uint32_t arity      {0};         //!< The arguments of a function (or operands of an operator).
    symbol        value      {no_symbol}; //!< The ground value, or a function's name as a constant.
    std::uint32_t variable   {0};         //!< The variable's index in its rule.
    bool          ground     {true};      //!< No variable occurs in it.
    bool          multiple   {false};     //!< An interval occurs in it (it may stand for several values).
    bool          arithmetic {false};     //!< An arithmetic operator applies to a variable in it.
  };

  //! \brief A predicate: name, arity, and whether it is classically negated (`-p`).
  struct predicate
  {
    std::string   name;            //!< Its name.
    std::uint32_t arity   {0};     //!< Its number of arguments.
    bool          negated {false}; //!< `-name`, the classical negation of `name/arity`.
  };

  //! \brief An atom: a predicate and its arguments (term roots in the arena).
  struct atom_syntax
  {
    std::uint32_t              predicate {0}; //!< Index into `program::predicates()`.
    std::vector<std::uint32_t> arguments;     //!< One term root per argument.
  };

  //! \brief The comparison operators.
  enum class comparison : std::uint8_t
  {
    equal,         //!< `=`
    not_equal,     //!< `!=` (also `<>`)
    less,          //!< `<`
    less_equal,    //!< `<=`
    greater,       //!< `>`
    greater_equal, //!< `>=`
  };

  //! \brief The sign of a body literal.
  enum class literal_sign : std::uint8_t
  {
    positive,        //!< `a`
    negative,        //!< `not a`
    double_negative, //!< `not not a`
  };

  //! \brief The aggregate functions.
  enum class aggregate_function : std::uint8_t
  {
    count,    //!< `#count`: the number of distinct tuples.
    sum,      //!< `#sum`: the sum of the first terms (integers) of the distinct tuples.
    sum_plus, //!< `#sum+`: as `#sum`, over the positive first terms only.
    min,      //!< `#min`: the least first term (`#sup` when empty).
    max,      //!< `#max`: the greatest first term (`#inf` when empty).
  };

  //! \brief A bound of an aggregate: `aggregate op term`.
  struct guard_syntax
  {
    comparison    op   {comparison::equal}; //!< The comparison, with the aggregate on its left.
    std::uint32_t term {0};                 //!< The bound.
  };
  struct literal_syntax;

  /*!
   * \brief An element `t1, ..., tn : L1, ..., Lm` of an aggregate: a tuple counted once when some instance of its
   *        condition holds. In a set aggregate `{ L : C }` the tuple is the literal `L` itself (`literal_tuple`).
   */
  struct aggregate_element_syntax
  {
    std::vector<std::uint32_t>  terms;                 //!< The tuple.
    std::vector<literal_syntax> condition;             //!< The condition.
    bool                        literal_tuple {false}; //!< The tuple is the condition's first literal.
  };

  //! \brief An aggregate `#count{...} >= 2`: its function, elements and bounds.
  struct aggregate_syntax
  {
    aggregate_function                    function {aggregate_function::count}; //!< The function.
    std::vector<aggregate_element_syntax> elements;                             //!< The elements.
    std::vector<guard_syntax>             guards;                               //!< The bounds (none: true).
  };

  //! \brief The kinds of body literals.
  enum class literal_kind : std::uint8_t
  {
    atom,        //!< A signed atom.
    comparison,  //!< A comparison of two terms.
    aggregate,   //!< A signed aggregate.
    conditional, //!< `L : C`: the signed atom holds for every instance of the condition `C`.
  };

  //! \brief A body literal: a signed atom, a comparison, a signed aggregate, or a conditional literal.
  struct literal_syntax
  {
    literal_kind                kind  {literal_kind::atom};     //!< What it is.
    literal_sign                sign  {literal_sign::positive}; //!< The sign of an atom or aggregate.
    atom_syntax                 atom;                           //!< The atom.
    comparison                  op    {comparison::equal};      //!< The comparison.
    std::uint32_t               left  {0};                      //!< The comparison's left term.
    std::uint32_t               right {0};                      //!< The comparison's right term.
    aggregate_syntax            aggregate;                      //!< The aggregate.
    std::vector<literal_syntax> condition;                      //!< The condition of a conditional literal.
  };

  //! \brief An element `a : C` of a choice rule's head.
  struct choice_element_syntax
  {
    atom_syntax                 atom;      //!< The atom that may be chosen.
    std::vector<literal_syntax> condition; //!< When it may be.
  };

  /*!
   * \brief A rule: a head (empty for an integrity constraint; several atoms for a disjunction; elements for a choice
   *        rule `l { a : C ; b } u :- body.`) and a body.
   */
  struct rule_syntax
  {
    std::vector<atom_syntax>           head;              //!< The head atoms, read as a disjunction.
    std::vector<literal_syntax>        body;              //!< The body literals, read as a conjunction.
    std::uint32_t                      variables {0};     //!< Its variables, numbered from 0.
    std::vector<std::string>           names;             //!< Per variable, its name (`_` for an anonymous one).
    std::size_t                        line      {0};     //!< Where it starts.
    bool                               choice    {false}; //!< A choice rule.
    std::vector<choice_element_syntax> choices;           //!< The elements of a choice rule.
    std::vector<guard_syntax>          guards;            //!< The bounds of a choice rule, on the count of chosen atoms.
  };

  /*!
   * \brief A fact whose arguments are all plain values (`edge(1,2).`, `color(red).`), kept apart from the rules: its
   *        predicate and the position of its arguments in `program::fact_arguments()`, as many as the predicate's
   *        arity. Instance files are mostly such facts, which take no term nodes and no rule here.
   */
  struct fact_syntax
  {
    std::uint32_t predicate {0}; //!< Index into `program::predicates()`.
    std::uint32_t first     {0}; //!< Its first argument in `program::fact_arguments()`.
  };

  /*!
   * \brief One term of an objective: `w@p, t1, ..., tn : C` of a `#minimize` or `#maximize` statement, or a weak
   *        constraint `:~ C. [w@p, t1, ..., tn]`. Each distinct `(w, p, t1, ..., tn)` whose condition holds adds `w`
   *        to the cost at priority `p` (`#maximize` negates `w`).
   */
  struct minimize_syntax
  {
    std::uint32_t               weight   {0};         //!< The weight term.
    std::uint32_t               priority {no_symbol}; //!< The priority term (no_symbol: 0).
    std::vector<std::uint32_t>  terms;                //!< The rest of the tuple.
    std::vector<literal_syntax> condition;            //!< The condition.
    bool                        maximize  {false};    //!< From `#maximize`: the weight counts negated.
    std::uint32_t               variables {0};        //!< Its variables, numbered from 0.
    std::vector<std::string>    names;                //!< Per variable, its name.
    std::size_t                 line      {0};        //!< Where it starts.
  };

  /*!
   * \brief A non-ground answer set program: its symbols, terms, predicates, rules and directives.
   */
  class program
  {
  public:

    constexpr program() = default;

    /*!
     * \brief A program read from `source`.
     * \param source The text.
     * \param stop   A stop flag polled every 1024 statements, or nullptr.
     * \throws parse_error On a syntax error.
     * \throws std::runtime_error When `stop` is raised (as a stopped grounding).
     */
    constexpr explicit program(std::string_view source,
                               stop_flag        stop = nullptr)
    {
      consult(source, stop);
    }

    /*!
     * \brief Adds the statements of `source`.
     * \param source The text.
     * \param stop   A stop flag polled every 1024 statements, or nullptr.
     * \throws parse_error On a syntax error, or a construct this reader does not know.
     * \throws std::runtime_error When `stop` is raised (the statements read before it are kept).
     */
    constexpr void consult(std::string_view source,
                           stop_flag        stop = nullptr);

    /*!
     * \brief Sets the constant `name` to `value`, overriding any `#const` of the program (as `clingo -c`).
     * \throws parse_error When `value` is not a ground term.
     */
    constexpr void define(std::string_view name,
                          std::string_view value);

    //! \brief The rules, but for the facts of plain values (see `facts()`).
    [[nodiscard]] constexpr const std::vector<rule_syntax>& rules() const noexcept
    {
      return rules_;
    }

    //! \brief The facts whose arguments are all plain values (constants, integers, strings), in reading order.
    [[nodiscard]] constexpr const std::vector<fact_syntax>& facts() const noexcept
    {
      return facts_;
    }

    //! \brief The arguments of `facts()`, one after the other (a constant may still name a `#const`).
    [[nodiscard]] constexpr const std::vector<symbol>& fact_arguments() const noexcept
    {
      return fact_arguments_;
    }

    //! \brief The objective terms of `#minimize`, `#maximize` and weak constraints.
    [[nodiscard]] constexpr const std::vector<minimize_syntax>& objective() const noexcept
    {
      return objective_;
    }

    //! \brief The predicates.
    [[nodiscard]] constexpr const std::vector<predicate>& predicates() const noexcept
    {
      return predicates_;
    }

    //! \brief The term arena the rules point into.
    [[nodiscard]] constexpr const std::vector<term_node>& terms() const noexcept
    {
      return terms_;
    }

    //! \brief The ground terms met so far.
    [[nodiscard]] constexpr const symbol_store& symbols() const noexcept
    {
      return symbols_;
    }

    //! \brief The ground terms, to add more (the grounder does).
    [[nodiscard]] constexpr symbol_store& symbols() noexcept
    {
      return symbols_;
    }

    //! \brief The `#const` definitions (with `define` overrides), as (name, value).
    [[nodiscard]] constexpr const std::vector<std::pair<std::string, symbol>>& constants() const noexcept
    {
      return constants_;
    }

    //! \brief Whether `#show` statements choose what an answer shows (otherwise every atom is shown).
    [[nodiscard]] constexpr bool show_selected() const noexcept
    {
      return show_selected_;
    }

    //! \brief The predicates `#show p/n.` names.
    [[nodiscard]] constexpr const std::vector<std::uint32_t>& shown() const noexcept
    {
      return shown_;
    }

    //! \brief The index of the predicate `name/arity` (classically negated when `negated`), added if new.
    constexpr std::uint32_t predicate_index(std::string_view name,
                                            std::uint32_t    arity,
                                            bool             negated)
    {
      for (std::size_t k {0}; k < predicates_.size(); ++k) {
        const predicate& p {predicates_[k]};
        if (p.arity == arity && p.negated == negated && p.name == name) {
          return static_cast<std::uint32_t>(k);
        }
      }
      predicates_.push_back({.name = std::string {name}, .arity = arity, .negated = negated});
      return static_cast<std::uint32_t>(predicates_.size() - 1);
    }

  private:

    friend class reader;

    std::vector<rule_syntax>                    rules_;
    std::vector<fact_syntax>                    facts_;
    std::vector<symbol>                         fact_arguments_;
    std::vector<minimize_syntax>                objective_;
    std::vector<predicate>                      predicates_;
    std::vector<term_node>                      terms_;
    symbol_store                                symbols_;
    std::vector<std::pair<std::string, symbol>> constants_;
    std::vector<std::string>                    defined_; //!< Constants set by `define`, which `#const` keeps.
    std::vector<std::uint32_t>                  shown_;
    bool                                        show_selected_ {false};
  };

  namespace detail {

    //! \brief Token kinds.
    enum class token_kind : std::uint8_t
    {
      end,
      identifier,  // a, foo_bar, _a
      variable,    // X, _X
      anonymous,   // _
      number,      // 42
      string,      // "text"
      directive,   // #show, #const, ...
      punctuation, // ( ) , ; . : :- | { } [ ] @ .. and operators
    };

    //! \brief A token and where it starts.
    struct token
    {
      token_kind       kind   {token_kind::end};
      std::string_view text;
      std::size_t      line   {1};
      std::size_t      column {1};
    };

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

    [[nodiscard]] constexpr bool is_word(char c) noexcept
    {
      return is_lower(c) || is_upper(c) || is_digit(c) || c == '_' || c == '\'';
    }

    //! \brief Splits a source into tokens, skipping blanks and comments.
    class lexer
    {
    public:

      constexpr explicit lexer(std::string_view source) : source_ {source}
      {}

      //! \brief The next token (an `end` token at the end, again and again).
      constexpr token next()
      {
        skip();
        token t {.kind = token_kind::end, .text = {}, .line = line_, .column = column()};
        if (at_ >= source_.size()) {
          return t;
        }
        const std::size_t start {at_};
        const char        c     {source_[at_]};
        if (is_lower(c) || c == '_' || is_upper(c)) {
          std::size_t k {at_};
          while (k < source_.size() && source_[k] == '_') {
            ++k;
          }
          if (k == source_.size() || !is_word(source_[k])) {
            t.kind = k - at_ == 1 ? token_kind::anonymous : token_kind::variable;
            if (k - at_ > 1) {
              fail("'" + std::string {source_.substr(at_, k - at_)} + "' is not a name", t);
            }
          }
          else {
            t.kind = is_upper(source_[k]) ? token_kind::variable : token_kind::identifier;
            if (is_digit(source_[k]) || source_[k] == '\'') {
              fail("a name starts with a letter", t);
            }
          }
          while (k < source_.size() && is_word(source_[k])) {
            ++k;
          }
          at_ = k;
        }
        else if (is_digit(c)) {
          t.kind = token_kind::number;
          while (at_ < source_.size() && is_digit(source_[at_])) {
            ++at_;
          }
        }
        else if (c == '"') {
          t.kind = token_kind::string;
          ++at_;
          while (at_ < source_.size() && source_[at_] != '"') {
            if (source_[at_] == '\n') {
              fail("unterminated string", t);
            }
            at_ += source_[at_] == '\\' ? std::size_t {2} : std::size_t {1};
          }
          if (at_ >= source_.size()) {
            fail("unterminated string", t);
          }
          ++at_;
        }
        else if (c == '#') {
          t.kind = token_kind::directive;
          ++at_;
          while (at_ < source_.size() && is_word(source_[at_])) {
            ++at_;
          }
          if (at_ < source_.size() && source_[at_] == '+') { // #sum+
            ++at_;
          }
        }
        else {
          t.kind = token_kind::punctuation;
          constexpr std::string_view two[] {":-", ":~", "..", "**", "!=", "<>", "<=", ">=", "=="};
          bool                       found {false};
          for (const std::string_view p : two) {
            if (source_.substr(at_, 2) == p) {
              at_   += 2;
              found  = true;
              break;
            }
          }
          if (!found) {
            if (std::string_view {"(),;.:|{}[]@+-*/\\<>=!"}.find(c) == std::string_view::npos) {
              fail("unexpected character " + quoted_character(c), t);
            }
            ++at_;
          }
        }
        t.text = source_.substr(start, at_ - start);
        return t;
      }

      //! \brief Throws a `parse_error` at `t`.
      [[noreturn]] static void fail(const std::string& message,
                                    const token&       t)
      {
        throw parse_error(message, t.line, t.column);
      }

    private:

      [[nodiscard]] constexpr std::size_t column() const noexcept
      {
        return at_ - line_start_ + 1;
      }

      constexpr void skip()
      {
        while (at_ < source_.size()) {
          const char c {source_[at_]};
          if (c == '\n') {
            ++at_;
            ++line_;
            line_start_ = at_;
          }
          else if (c == ' ' || c == '\t' || c == '\r') {
            ++at_;
          }
          else if (c == '%' && at_ + 1 < source_.size() && source_[at_ + 1] == '*') {
            const token here {.kind = token_kind::end, .text = {}, .line = line_, .column = column()};
            at_ += 2;
            while (at_ + 1 < source_.size() && (source_[at_] != '*' || source_[at_ + 1] != '%')) {
              if (source_[at_] == '\n') {
                ++line_;
                line_start_ = at_ + 1;
              }
              ++at_;
            }
            if (at_ + 1 >= source_.size()) {
              fail("unterminated comment", here);
            }
            at_ += 2;
          }
          else if (c == '%') {
            while (at_ < source_.size() && source_[at_] != '\n') {
              ++at_;
            }
          }
          else {
            return;
          }
        }
      }

      std::string_view source_;
      std::size_t      at_         {0};
      std::size_t      line_       {1};
      std::size_t      line_start_ {0};
    };
  } // namespace detail

  /*!
   * \brief Reads statements into a `program` (recursive descent for statements; terms by precedence climbing with
   *        explicit stacks of operators and of open parentheses, arguments and `|...|`, so a term's nesting depth
   *        costs no call stack).
   */
  class reader
  {
  public:

    //! \brief A reader adding to `p` the statements of `source`.
    constexpr reader(program&         p,
                     std::string_view source) : program_ {p}, lexer_ {source}
    {
      advance();
    }

    //! \brief Reads every statement.
    constexpr void read_all(stop_flag stop)
    {
      for (std::uint64_t statements {0}; current_.kind != detail::token_kind::end; ++statements) {
        if ((statements & 1023U) == 1023U && stop_requested(stop)) {
          throw run_error("logical::asp: parsing stopped");
        }
        statement();
      }
    }

    //! \brief Reads one ground term and the end of input (for `program::define`).
    constexpr symbol read_ground_term()
    {
      begin_rule();
      const std::uint32_t root {term()};
      if (current_.kind != detail::token_kind::end) {
        fail("expected the end of the value");
      }
      return ground_value(root);
    }

  private:

    using kind = detail::token_kind;

    // A body or head literal before pools are expanded: alternatives of argument lists.
    struct pooled_atom
    {
      std::uint32_t                           predicate {0};
      std::vector<std::vector<std::uint32_t>> alternatives;
    };
    struct pooled_literal
    {
      literal_syntax literal;
      pooled_atom    atom;
    };

    constexpr void advance()
    {
      current_ = lexer_.next();
    }

    [[nodiscard]] constexpr bool is(std::string_view punctuation) const noexcept
    {
      return current_.kind == kind::punctuation && current_.text == punctuation;
    }

    constexpr void expect(std::string_view punctuation)
    {
      if (!is(punctuation)) {
        fail("expected '" + std::string {punctuation} + "'");
      }
      advance();
    }

    [[noreturn]] void fail(const std::string& message) const
    {
      detail::lexer::fail(message + (current_.kind == kind::end ? " at the end" : ", found '" + std::string {current_.text} + "'"), current_);
    }

    constexpr void begin_rule()
    {
      names_.clear();
      line_            = current_.line;
      statement_terms_ = program_.terms_.size();
    }

    constexpr void statement()
    {
      begin_rule();
      if (current_.kind == kind::directive) {
        directive();
        return;
      }
      if (is(":~")) {
        advance();
        const std::vector<pooled_literal> body {body_literals()};
        expect(".");
        expect("[");
        minimize_syntax m;
        weight_tuple(m);
        expect("]");
        m.condition = plain(body);
        add_objective(std::move(m));
        return;
      }
      head_syntax head;
      if (is(":-")) {
        advance();
      }
      else {
        head = head_part();
        if (is(".")) {
          advance();
          if (!add_fact(head)) {
            add_rules(head, {});
          }
          return;
        }
        expect(":-");
      }
      const std::vector<pooled_literal> body {body_literals()};
      expect(".");
      add_rules(head, body);
    }

    // A rule head: atoms (a disjunction), or a choice.
    struct head_syntax
    {
      std::vector<pooled_atom>           atoms;
      bool                               choice {false};
      std::vector<choice_element_syntax> choices;
      std::vector<guard_syntax>          guards;
    };

    [[nodiscard]] static constexpr comparison flipped(comparison op) noexcept
    {
      switch (op) {
        case comparison::less:
          return comparison::greater;
        case comparison::less_equal:
          return comparison::greater_equal;
        case comparison::greater:
          return comparison::less;
        case comparison::greater_equal:
          return comparison::less_equal;
        default:
          return op;
      }
    }

    constexpr head_syntax head_part()
    {
      head_syntax head;
      if (is("{")) {
        choice(head);
        return head;
      }
      for (;;) {
        const std::uint32_t root {term()};
        comparison          op   {};
        if (head.atoms.empty() && is("{")) {
          head.guards.push_back({.op = comparison::greater_equal, .term = root});
          choice(head);
          return head;
        }
        if (head.atoms.empty() && comparison_operator(op)) {
          if (!is("{")) {
            fail("expected '{' after a choice rule's lower bound");
          }
          head.guards.push_back({.op = flipped(op), .term = root});
          choice(head);
          return head;
        }
        if (is(":")) {
          fail("conditional literals in disjunctive heads are not supported yet");
        }
        head.atoms.push_back(to_atom(root));
        if (!is(";") && !is("|")) {
          return head;
        }
        advance();
      }
    }

    // `{ a : C ; b } u` (the lower bound, if any, already read).
    constexpr void choice(head_syntax& head)
    {
      head.choice = true;
      expect("{");
      while (!is("}")) {
        const pooled_atom                 a {to_atom(term())};
        std::vector<literal_syntax>       condition;
        if (is(":")) {
          advance();
          condition = simple_literals();
        }
        for (const std::vector<std::uint32_t>& args : a.alternatives) {
          head.choices.push_back({.atom = {.predicate = a.predicate, .arguments = args}, .condition = condition});
        }
        if (is(";")) {
          advance();
        }
        else if (!is("}")) {
          fail("expected ';' or '}'");
        }
      }
      advance();
      comparison op {};
      if (comparison_operator(op)) {
        head.guards.push_back({.op = op, .term = term()});
      }
      else if (!is(":-") && !is(".")) {
        head.guards.push_back({.op = comparison::less_equal, .term = term()});
      }
    }

    // Literals separated by ',' (atoms, possibly negated, and comparisons): a condition.
    constexpr std::vector<literal_syntax> simple_literals()
    {
      std::vector<literal_syntax> out {single(body_literal(false))};
      while (is(",")) {
        advance();
        out.push_back(single(body_literal(false)));
      }
      return out;
    }

    constexpr std::vector<pooled_literal> body_literals()
    {
      std::vector<pooled_literal> body {body_literal(true)};
      while (is(",") || is(";")) {
        advance();
        body.push_back(body_literal(true));
      }
      return body;
    }

    [[nodiscard]] constexpr bool aggregate_start() const
    {
      if (is("{")) {
        return true;
      }
      if (current_.kind != kind::directive) {
        return false;
      }
      const std::string_view t {current_.text};
      return t == "#count" || t == "#sum" || t == "#sum+" || t == "#min" || t == "#max";
    }

    // A body literal; `full` allows aggregates and conditional literals.
    constexpr pooled_literal body_literal(bool full)
    {
      pooled_literal l;
      if (current_.kind == kind::identifier && current_.text == "not") {
        advance();
        l.literal.sign = literal_sign::negative;
        if (current_.kind == kind::identifier && current_.text == "not") {
          advance();
          l.literal.sign = literal_sign::double_negative;
        }
      }
      if (aggregate_start()) {
        if (!full) {
          fail("an aggregate is not allowed here");
        }
        aggregate(l.literal, {});
        return l;
      }
      const std::uint32_t left {term()};
      comparison          op   {};
      if (aggregate_start()) {
        // `l #agg{...}`, `l {...}`: a lower bound without an operator.
        if (!full) {
          fail("an aggregate is not allowed here");
        }
        aggregate(l.literal, {{.op = comparison::greater_equal, .term = left}});
        return l;
      }
      if (comparison_operator(op)) {
        if (aggregate_start()) {
          if (!full) {
            fail("an aggregate is not allowed here");
          }
          aggregate(l.literal, {{.op = flipped(op), .term = left}});
          return l;
        }
        if (l.literal.sign != literal_sign::positive) {
          fail("'not' applies to atoms and aggregates only");
        }
        l.literal.kind  = literal_kind::comparison;
        l.literal.op    = op;
        l.literal.left  = left;
        l.literal.right = term();
        if (pool_root_ != no_symbol) {
          fail("a pool is allowed only in the arguments of an atom");
        }
        return l;
      }
      l.atom = to_atom(left);
      if (full && is(":")) {
        advance();
        l.literal.kind      = literal_kind::conditional;
        l.literal.atom      = only(l.atom);
        l.literal.condition = simple_literals();
      }
      return l;
    }

    // An aggregate `#f{ ... } op u` with the bounds read before it.
    constexpr void aggregate(literal_syntax&           l,
                             std::vector<guard_syntax> guards)
    {
      l.kind = literal_kind::aggregate;
      aggregate_syntax& a   {l.aggregate};
      const bool        set {is("{")};
      if (!set) {
        const std::string_view f {current_.text};
        if (f == "#count") {
          a.function = aggregate_function::count;
        }
        else if (f == "#sum") {
          a.function = aggregate_function::sum;
        }
        else if (f == "#sum+") {
          a.function = aggregate_function::sum_plus;
        }
        else if (f == "#min") {
          a.function = aggregate_function::min;
        }
        else {
          a.function = aggregate_function::max;
        }
        advance();
      }
      expect("{");
      while (!is("}")) {
        aggregate_element_syntax e;
        if (set) {
          // `{ L : C }`: the literal is the tuple and the first conjunct of the condition.
          e.literal_tuple = true;
          e.condition.push_back(single(body_literal(false)));
          if (e.condition.front().kind != literal_kind::atom) {
            fail("expected a literal");
          }
        }
        else if (!is(":")) {
          for (;;) {
            e.terms.push_back(term());
            if (pool_root_ != no_symbol) {
              fail("a pool is allowed only in the arguments of an atom");
            }
            if (!is(",")) {
              break;
            }
            advance();
          }
        }
        if (is(":")) {
          advance();
          for (literal_syntax& c : simple_literals()) {
            e.condition.push_back(std::move(c));
          }
        }
        a.elements.push_back(std::move(e));
        if (is(";")) {
          advance();
        }
        else if (!is("}")) {
          fail("expected ';' or '}'");
        }
      }
      advance();
      comparison op {};
      if (comparison_operator(op)) {
        guards.push_back({.op = op, .term = term()});
      }
      else if (!is(",") && !is(";") && !is(".")) {
        guards.push_back({.op = comparison::less_equal, .term = term()}); // `#agg{...} u`
      }
      a.guards = std::move(guards);
    }

    // `w@p, t1, ..., tn` of a weak constraint or objective element.
    constexpr void weight_tuple(minimize_syntax& m)
    {
      m.weight = term();
      if (is("@")) {
        advance();
        m.priority = term();
      }
      while (is(",")) {
        advance();
        m.terms.push_back(term());
      }
      if (pool_root_ != no_symbol) {
        fail("a pool is allowed only in the arguments of an atom");
      }
    }

    constexpr void add_objective(minimize_syntax m)
    {
      m.variables = static_cast<std::uint32_t>(names_.size());
      m.names     = names_;
      m.line      = line_;
      program_.objective_.push_back(std::move(m));
      pools_.clear();
    }

    // The atom of a literal without pools.
    [[nodiscard]] constexpr atom_syntax only(const pooled_atom& a) const
    {
      if (a.alternatives.size() != 1) {
        fail("a pool is not allowed here");
      }
      return {.predicate = a.predicate, .arguments = a.alternatives.front()};
    }

    [[nodiscard]] constexpr literal_syntax single(const pooled_literal& l) const
    {
      literal_syntax out {l.literal};
      if (out.kind == literal_kind::atom) {
        out.atom = only(l.atom);
      }
      return out;
    }

    [[nodiscard]] constexpr std::vector<literal_syntax> plain(const std::vector<pooled_literal>& body) const
    {
      std::vector<literal_syntax> out;
      out.reserve(body.size());
      for (const pooled_literal& l : body) {
        out.push_back(single(l));
      }
      return out;
    }

    constexpr bool comparison_operator(comparison& op)
    {
      if (current_.kind != kind::punctuation) {
        return false;
      }
      const std::string_view t {current_.text};
      if (t == "=" || t == "==") {
        op = comparison::equal;
      }
      else if (t == "!=" || t == "<>") {
        op = comparison::not_equal;
      }
      else if (t == "<") {
        op = comparison::less;
      }
      else if (t == "<=") {
        op = comparison::less_equal;
      }
      else if (t == ">") {
        op = comparison::greater;
      }
      else if (t == ">=") {
        op = comparison::greater_equal;
      }
      else {
        return false;
      }
      advance();
      return true;
    }

    // Turns a parsed term into an atom: a constant, a function term, or either under unary minus.
    constexpr pooled_atom to_atom(std::uint32_t root)
    {
      std::vector<term_node>& terms   {program_.terms_};
      bool                    negated {false};
      std::uint32_t           node    {root};
      if (terms[node].op == term_op::negate) {
        negated = true;
        node    = node - 1;
      }
      const term_node& t        {terms[node]};
      const bool       named    {t.op == term_op::function && !program_.symbols_.name(t.value).empty()};
      const bool       constant {t.op == term_op::value && program_.symbols_.kind(t.value) == symbol_kind::constant
                                 && !program_.symbols_.name(t.value).empty()};
      if (!named && !constant) {
        fail("expected an atom");
      }
      if (pool_root_ != no_symbol && pool_root_ != node) {
        fail("a pool is allowed only in the arguments of an atom");
      }
      pooled_atom a;
      if (constant) {
        a.predicate = program_.predicate_index(program_.symbols_.name(t.value), 0, negated);
        a.alternatives.emplace_back();
        return a;
      }
      // The pools of this function's argument list, recorded when it was read.
      const std::vector<std::vector<std::uint32_t>> alternatives {argument_alternatives(node)};
      a.predicate = program_.predicate_index(program_.symbols_.name(t.value), static_cast<std::uint32_t>(alternatives.front().size()), negated);
      for (const std::vector<std::uint32_t>& args : alternatives) {
        if (args.size() != alternatives.front().size()) {
          fail("the alternatives of a pool must have the same number of arguments");
        }
      }
      a.alternatives = alternatives;
      pool_root_     = no_symbol;
      return a;
    }

    [[nodiscard]] constexpr std::vector<std::vector<std::uint32_t>> argument_alternatives(std::uint32_t node) const
    {
      for (const auto& [root, alternatives] : pools_) {
        if (root == node) {
          return alternatives;
        }
      }
      return {children(node)};
    }

    // The argument roots of node `n`, first to last.
    [[nodiscard]] constexpr std::vector<std::uint32_t> children(std::uint32_t n) const
    {
      const std::vector<term_node>& terms {program_.terms_};
      std::vector<std::uint32_t>    out(terms[n].arity);
      std::uint32_t                 child {n};
      for (std::uint32_t k {terms[n].arity}; k > 0; --k) {
        child      = child - 1;
        out[k - 1] = child;
        child      = child - terms[child].size + 1;
      }
      return out;
    }

    // Keeps a fact of plain values (one atom, no pool, no variable) apart, its term nodes dropped; false otherwise.
    constexpr bool add_fact(const head_syntax& parts)
    {
      if (pool_root_ != no_symbol || parts.choice || parts.atoms.size() != 1 || parts.atoms.front().alternatives.size() != 1
          || !names_.empty()) {
        return false;
      }
      std::vector<term_node>&           terms {program_.terms_};
      const std::vector<std::uint32_t>& args  {parts.atoms.front().alternatives.front()};
      for (const std::uint32_t a : args) {
        if (terms[a].op != term_op::value) {
          return false;
        }
      }
      program_.facts_.push_back({.predicate = parts.atoms.front().predicate,
                                 .first     = detail::offset(program_.fact_arguments_.size(), "logical::asp: too many fact arguments")});
      for (const std::uint32_t a : args) {
        program_.fact_arguments_.push_back(terms[a].value);
      }
      terms.resize(statement_terms_); // the statement's nodes: none is referred to any more
      pools_.clear();
      return true;
    }

    constexpr void add_rules(const head_syntax&                 parts,
                             const std::vector<pooled_literal>& body)
    {
      if (pool_root_ != no_symbol) {
        fail("a pool is allowed only in the arguments of an atom");
      }
      // One rule per combination of alternatives: a head pool gives one rule per head alternative only when the
      // head is a single atom (a fact or normal rule); in a disjunction each alternative is one more disjunct.
      const std::vector<pooled_atom>& head {parts.atoms};
      rule_syntax                     base;
      base.line      = line_;
      base.variables = static_cast<std::uint32_t>(names_.size());
      base.names     = names_;
      base.choice    = parts.choice;
      base.choices   = parts.choices;
      base.guards    = parts.guards;
      for (const pooled_atom& a : head) {
        if (head.size() > 1) {
          for (const std::vector<std::uint32_t>& args : a.alternatives) {
            base.head.push_back({.predicate = a.predicate, .arguments = args});
          }
        }
      }
      std::vector<rule_syntax> rules {base};
      if (head.size() == 1) {
        std::vector<rule_syntax> expanded;
        for (const std::vector<std::uint32_t>& args : head.front().alternatives) {
          rule_syntax r {base};
          r.head.push_back({.predicate = head.front().predicate, .arguments = args});
          expanded.push_back(std::move(r));
        }
        rules = std::move(expanded);
      }
      for (const pooled_literal& l : body) {
        std::vector<rule_syntax> expanded;
        for (const rule_syntax& r : rules) {
          if (l.literal.kind != literal_kind::atom) {
            expanded.push_back(r);
            expanded.back().body.push_back(l.literal);
            continue;
          }
          for (const std::vector<std::uint32_t>& args : l.atom.alternatives) {
            expanded.push_back(r);
            literal_syntax copy {l.literal};
            copy.atom = {.predicate = l.atom.predicate, .arguments = args};
            expanded.back().body.push_back(std::move(copy));
          }
        }
        rules = std::move(expanded);
      }
      for (rule_syntax& r : rules) {
        program_.rules_.push_back(std::move(r));
      }
      pools_.clear();
    }

    constexpr void directive()
    {
      const std::string_view name {current_.text};
      if (name == "#show") {
        advance();
        program_.show_selected_ = true;
        if (is(".")) {
          advance();
          return;
        }
        bool negated {false};
        if (is("-")) {
          negated = true;
          advance();
        }
        if (current_.kind != kind::identifier) {
          fail("expected a predicate name/arity ('#show t : body.' is not supported yet)");
        }
        const std::string_view predicate_name {current_.text};
        advance();
        if (!is("/")) {
          fail("expected '/' ('#show t : body.' is not supported yet)");
        }
        advance();
        const std::int64_t arity {number()};
        expect(".");
        program_.shown_.push_back(program_.predicate_index(predicate_name, static_cast<std::uint32_t>(arity), negated));
        return;
      }
      if (name == "#const") {
        advance();
        if (current_.kind != kind::identifier) {
          fail("expected a constant name");
        }
        const std::string constant_name {current_.text};
        advance();
        expect("=");
        const std::uint32_t root  {term()};
        const symbol        value {ground_value(root)};
        expect(".");
        for (const std::string& d : program_.defined_) {
          if (d == constant_name) {
            return;
          }
        }
        set_constant(constant_name, value);
        return;
      }
      if (name == "#minimize" || name == "#minimise" || name == "#maximize" || name == "#maximise") {
        const bool maximize {name.starts_with("#max")};
        advance();
        expect("{");
        while (!is("}")) {
          minimize_syntax m;
          m.maximize = maximize;
          weight_tuple(m);
          if (is(":")) {
            advance();
            m.condition = simple_literals();
          }
          add_objective(std::move(m));
          if (is(";")) {
            advance();
          }
          else if (!is("}")) {
            fail("expected ';' or '}'");
          }
        }
        advance();
        expect(".");
        return;
      }
      fail("unsupported directive");
    }

    constexpr std::int64_t number()
    {
      if (current_.kind != kind::number) {
        fail("expected an integer");
      }
      std::int64_t value {0};
      for (const char c : current_.text) {
        if (value > (std::numeric_limits<std::int64_t>::max() - (c - '0')) / 10) {
          fail("integer too large");
        }
        value = (value * 10) + (c - '0');
      }
      advance();
      return value;
    }

  public:

    //! \brief Sets constant `name` to `value` (replacing an earlier definition).
    constexpr void set_constant(const std::string& name,
                                symbol             value)
    {
      for (auto& [n, v] : program_.constants_) {
        if (n == name) {
          v = value;
          return;
        }
      }
      program_.constants_.emplace_back(name, value);
    }

  private:

    // The value of a term that is a constant, an integer (a leading minus folded in) or a string.
    constexpr symbol ground_value(std::uint32_t root)
    {
      const term_node& t {program_.terms_[root]};
      if (t.op != term_op::value) {
        fail("expected a constant, integer, or string");
      }
      return t.value;
    }

    // -- Terms ---------------------------------------------------------------------------------------------------

    // Binary operators: precedence (higher binds tighter) and right associativity.
    struct binary
    {
      term_op op;
      int     precedence;
    };

    [[nodiscard]] constexpr bool binary_operator(binary& b) const noexcept
    {
      if (current_.kind != kind::punctuation) {
        return false;
      }
      const std::string_view t {current_.text};
      if (t == "..") {
        b = {.op = term_op::interval, .precedence = 1};
      }
      else if (t == "+") {
        b = {.op = term_op::add, .precedence = 2};
      }
      else if (t == "-") {
        b = {.op = term_op::subtract, .precedence = 2};
      }
      else if (t == "*") {
        b = {.op = term_op::multiply, .precedence = 3};
      }
      else if (t == "/") {
        b = {.op = term_op::divide, .precedence = 3};
      }
      else if (t == "\\") {
        b = {.op = term_op::remainder, .precedence = 3};
      }
      else if (t == "**") {
        b = {.op = term_op::power, .precedence = 4};
      }
      else {
        return false;
      }
      return true;
    }

    // Pushes an operator node over the last `arity` terms of the arena.
    constexpr std::uint32_t push_operator(term_op       op,
                                          std::uint32_t arity)
    {
      std::vector<term_node>& terms {program_.terms_};
      term_node               n {.op = op, .size = 1, .arity = arity};
      std::uint32_t           child     {static_cast<std::uint32_t>(terms.size())};
      bool                    variables {false};
      for (std::uint32_t k {0}; k < arity; ++k) {
        child         = child - 1;
        if (child == pool_root_) {
          fail("a pool is allowed only in the arguments of an atom");
        }
        const term_node& c {terms[child]};
        n.size       += c.size;
        n.ground      = n.ground && c.ground;
        n.multiple    = n.multiple || c.multiple;
        n.arithmetic  = n.arithmetic || c.arithmetic;
        variables     = variables || !c.ground;
        child         = child - c.size + 1;
      }
      if (op == term_op::interval) {
        n.multiple = true;
      }
      if (op != term_op::function && op != term_op::interval && variables) {
        n.arithmetic = true;
      }
      terms.push_back(n);
      return static_cast<std::uint32_t>(terms.size() - 1);
    }

    // The context a term is read in: the whole term, the arguments of a function or tuple, or `|...|`.
    enum class context : std::uint8_t
    {
      whole,
      group,
      bars,
    };

    // An open context: its binary operators awaiting their right operand and the unary minuses before the operand
    // being read; for arguments, the function's name and the terms of each alternative read so far.
    struct frame
    {
      context                                 kind           {context::whole};
      std::vector<binary>                     pending;
      std::size_t                             minus          {0};
      symbol                                  name           {no_symbol};
      std::vector<std::vector<std::uint32_t>> alternatives   {{}};
      std::uint32_t                           first          {0};
      bool                                    trailing_comma {false};
    };

    /*!
     * A term, by precedence climbing. Parentheses, arguments and `|...|` open frames on an explicit stack rather
     * than calling back into this function, so nesting depth costs no call stack (a thread's 1 MiB suffices).
     */
    constexpr std::uint32_t term()
    {
      std::vector<frame> frames(1);
      std::uint32_t      root    {0};
      bool               operand {true}; // an operand is to be read; else one was just read into `root`
      bool               done    {false};
      while (!done) {
        frame& f {frames.back()};
        if (operand) {
          while (is("-")) {
            advance();
            ++f.minus;
          }
          const detail::token t {current_};
          if (t.kind == kind::identifier) {
            advance();
          }
          const bool group {t.kind == kind::punctuation ? t.text == "(" : t.kind == kind::identifier && is("(")};
          if (group) {
            expect("(");
            frames.push_back({.kind           = context::group,
                              .pending        = {},
                              .minus          = 0,
                              .name           = program_.symbols_.constant(t.kind == kind::identifier ? t.text : ""),
                              .alternatives   = {{}},
                              .first          = static_cast<std::uint32_t>(program_.terms_.size()),
                              .trailing_comma = false});
            if (is(")")) {
              root    = close_group(frames); // `f()`, `()`
              operand = false;
            }
            continue;
          }
          if (t.kind == kind::punctuation && t.text == "|") {
            advance();
            frames.push_back({.kind = context::bars, .pending = {}, .minus = 0, .name = no_symbol, .alternatives = {{}}, .first = 0, .trailing_comma = false});
            continue;
          }
          root    = leaf(t);
          operand = false;
          continue;
        }
        // An operand is complete: its unary minuses, then a binary operator or the end of this context's term.
        root    = negated(root, f.minus);
        f.minus = 0;
        binary b {};
        if (binary_operator(b)) {
          advance();
          // Reduce while the stacked operator binds at least as tightly (power is right associative).
          while (!f.pending.empty() && (f.pending.back().precedence > b.precedence || (f.pending.back().precedence == b.precedence && b.op != term_op::power))) {
            static_cast<void>(push_operator(f.pending.back().op, 2));
            f.pending.pop_back();
          }
          f.pending.push_back(b);
          operand = true;
          continue;
        }
        while (!f.pending.empty()) {
          root = push_operator(f.pending.back().op, 2);
          f.pending.pop_back();
        }
        if (f.kind == context::whole) {
          done = true;
        }
        else if (f.kind == context::bars) {
          expect("|");
          root = push_operator(term_op::absolute, 1);
          frames.pop_back();
        }
        else {
          operand = separator(f, root);
          if (!operand) {
            root = close_group(frames);
          }
        }
      }
      return root;
    }

    // `root` under `minus` unary minuses; a minus before an integer is part of it.
    constexpr std::uint32_t negated(std::uint32_t root,
                                    std::size_t   minus)
    {
      for (; minus > 0; --minus) {
        std::vector<term_node>& terms {program_.terms_};
        if (terms[root].op == term_op::value && program_.symbols_.kind(terms[root].value) == symbol_kind::number) {
          // A literal is at most 2^63 - 1, so its negation never overflows.
          terms[root].value = program_.symbols_.number(-program_.symbols_.value(terms[root].value));
          continue;
        }
        root = push_operator(term_op::negate, 1);
      }
      return root;
    }

    constexpr std::uint32_t push_value(symbol s)
    {
      program_.terms_.push_back({.op = term_op::value, .size = 1, .arity = 0, .value = s});
      return static_cast<std::uint32_t>(program_.terms_.size() - 1);
    }

    constexpr std::uint32_t variable(std::string_view name)
    {
      std::uint32_t index {static_cast<std::uint32_t>(names_.size())};
      if (name != "_") {
        for (std::size_t k {0}; k < names_.size(); ++k) {
          if (names_[k] == name) {
            index = static_cast<std::uint32_t>(k);
          }
        }
      }
      if (index == names_.size()) {
        names_.emplace_back(name);
      }
      program_.terms_.push_back({.op = term_op::variable, .size = 1, .arity = 0, .value = no_symbol, .variable = index, .ground = false});
      return static_cast<std::uint32_t>(program_.terms_.size() - 1);
    }

    // A term without operands of its own: an integer, string, variable, constant, `#inf` or `#sup` (an identifier
    // already read).
    constexpr std::uint32_t leaf(const detail::token& t)
    {
      switch (t.kind) {
        case kind::number:
          return push_value(program_.symbols_.number(number()));
        case kind::string:
          advance();
          return push_value(program_.symbols_.string(unescape(t)));
        case kind::variable:
        case kind::anonymous:
          advance();
          return variable(t.text);
        case kind::identifier:
          return push_value(program_.symbols_.constant(t.text));
        case kind::directive:
          if (t.text == "#inf" || t.text == "#sup") {
            advance();
            return push_value(program_.symbols_.extreme(t.text == "#sup"));
          }
          break;
        default:
          break;
      }
      fail("expected a term");
    }

    // After an argument `root`: whether another follows (`,` or `;`), or the arguments end at `)`.
    constexpr bool separator(frame&        f,
                             std::uint32_t root)
    {
      f.alternatives.back().push_back(root);
      f.trailing_comma = false;
      if (is(",")) {
        advance();
        f.trailing_comma = true;
        if (is(")") && !program_.symbols_.name(f.name).empty()) {
          fail("expected a term"); // as gringo: a trailing comma only in a tuple, `(t,)`
        }
        return !is(")");
      }
      if (is(";")) {
        advance();
        f.alternatives.emplace_back();
        return !is(")");
      }
      if (!is(")")) {
        fail("expected ',', ';' or ')'");
      }
      return false;
    }

    // Closes the arguments of the last frame at `)`: a function term, a tuple, a parenthesised term or a pool.
    constexpr std::uint32_t close_group(std::vector<frame>& frames)
    {
      advance();
      const frame                                    f            {std::move(frames.back())};
      const std::vector<std::vector<std::uint32_t>>& alternatives {f.alternatives};
      const bool                                     tuple        {program_.symbols_.name(f.name).empty()};
      frames.pop_back();
      if (alternatives.size() > 1) {
        // A pool: the function node below spans every alternative's terms; to_atom expands it.
        if (tuple) {
          fail("a pool is allowed only in the arguments of an atom");
        }
        std::vector<term_node>& terms {program_.terms_};
        term_node               n {.op = term_op::function, .size = 1, .arity = 0, .value = f.name};
        for (auto k {f.first}; k < terms.size(); ++k) {
          n.ground   = n.ground && terms[k].ground;
          n.multiple = n.multiple || terms[k].multiple;
        }
        n.size  = static_cast<std::uint32_t>(terms.size() - f.first + 1);
        n.arity = static_cast<std::uint32_t>(alternatives.front().size());
        terms.push_back(n);
        const auto root {static_cast<std::uint32_t>(terms.size() - 1)};
        pools_.emplace_back(root, alternatives);
        pool_root_ = root;
        return root;
      }
      const auto arity {static_cast<std::uint32_t>(alternatives.front().size())};
      if (tuple && arity == 1 && !f.trailing_comma) {
        // `(t)` is t itself, parenthesised.
        return alternatives.front().front();
      }
      if (arity == 0 && !tuple) {
        fail("expected an argument");
      }
      if (arity == 0) {
        return push_value(f.name);
      }
      const std::uint32_t root {push_operator(term_op::function, arity)};
      program_.terms_[root].value = f.name;
      return root;
    }

    [[nodiscard]] constexpr std::string unescape(const detail::token& t) const
    {
      std::string out;
      for (std::size_t k {1}; k + 1 < t.text.size(); ++k) {
        char c {t.text[k]};
        if (c == '\\') {
          ++k;
          c = t.text[k];
          if (c == 'n') {
            c = '\n';
          }
          else if (c != '\\' && c != '"') {
            detail::lexer::fail("unknown escape in a string", t);
          }
        }
        out += c;
      }
      return out;
    }

    program&                                                                       program_;
    detail::lexer                                                                  lexer_;
    detail::token                                                                  current_;
    std::vector<std::string>                                                       names_;
    std::size_t                                                                    line_            {1};
    std::size_t                                                                    statement_terms_ {0}; // term nodes before the statement
    std::vector<std::pair<std::uint32_t, std::vector<std::vector<std::uint32_t>>>> pools_;
    symbol                                                                         pool_root_       {no_symbol};
  };

  constexpr void program::consult(std::string_view source,
                                  stop_flag        stop)
  {
    reader r {*this, source};
    r.read_all(stop);
  }

  constexpr void program::define(std::string_view name,
                                 std::string_view value)
  {
    reader       r {*this, value};
    const symbol v {r.read_ground_term()};
    r.set_constant(std::string {name}, v);
    for (const std::string& d : defined_) {
      if (d == name) {
        return;
      }
    }
    defined_.emplace_back(name);
  }
} // namespace logical::asp

#endif // LOGICAL_ASP_SYNTAX_HPP

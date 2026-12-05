/*!
 * \file sld.hpp
 * \brief A Prolog interpreter: SLD resolution with Prolog's search rule (depth first, goals left to right, clauses
 *        in order), the control constructs `,`, `;`, `->`, `!`, `\+`, `call/1`, `true`, `fail`, unification `=` and
 *        `\=`, identity `==` and `\==`, integer arithmetic `is` with `+ - * // mod rem abs min max sign` and the
 *        comparisons `< =< > >= =:= =\=`, and the type tests `var nonvar atom integer atomic compound callable`.
 *
 *        Its one key idea: the proof state is data, not native recursion. A goal list is a linked list of frames in
 *        an arena; a choicepoint records the sizes of the trail, of the term store and of that arena, so
 *        backtracking undoes bindings and drops every term and frame built since, in constant time per binding.
 *        Each frame carries its cut barrier, the height of the choicepoint stack its `!` cuts back to. A clause is
 *        renamed apart by copying its contiguous block of cells with relocated references. Every search is bounded:
 *        a budget of inferences ends it with the status `inference_limit` (an unknown outcome), never an endless
 *        loop, and an evaluation error ends it with the status `error`, as an uncaught exception ends a Prolog query.
 *
 *        The occurs check is on by default (sound unification; set it off for ISO Prolog's behaviour, where
 *        unification can build cyclic terms, written with `...` where a cycle closes). There is no garbage
 *        collection: the memory used grows with the inferences made since the oldest live choicepoint.
 */
#ifndef LOGICAL_LOGIC_SLD_HPP
#define LOGICAL_LOGIC_SLD_HPP

#include "parser.hpp"
#include "term.hpp"
#include "unify.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../core/stop.hpp"

namespace logical::logic {

  using ::logical::stop_flag;
  using ::logical::stop_poll_interval;
  using ::logical::stop_requested;

  //! \brief How an SLD search ended (or stands).
  enum class sld_status : std::uint8_t
  {
    running,         //!< More answers may be asked for.
    exhausted,       //!< The search space is exhausted: every answer has been produced.
    solution_limit,  //!< Stopped after the number of answers asked for; others may exist.
    inference_limit, //!< The inference budget ran out: whether more answers exist is unknown.
    error,           //!< A run-time error ended the query (see the message), as an uncaught Prolog exception.
    paused           //!< The work allowed to one call of `sld_engine::next` ran out; the next call resumes it.
  };

  //! \brief The limits and options of an SLD search.
  struct sld_options
  {
    std::size_t max_inferences {10'000'000};                              //!< Goals called before the search stops with `inference_limit`.
    std::size_t max_solutions  {std::numeric_limits<std::size_t>::max()}; //!< Answers produced at most.
    bool        occurs_check   {true};                                    //!< Whether unification refuses to bind a variable to a term containing it.
    //! \brief The nodes one unification, comparison or evaluation may visit before the query stops with an error
    //!        (reached only by cyclic terms, built without the occurs check, or by huge ones).
    std::size_t max_term_work {std::size_t {1} << 26U};
    //! \brief Whether each answer also carries its values as terms (`sld_answer::structured`), besides their text.
    bool structured           {false};
  };

  //! \brief A query variable and its value in an answer.
  struct sld_binding
  {
    std::string variable; //!< The variable's name.
    std::string value;    //!< Its value in canonical syntax; free variables written `_0`, `_1`, … across the answer.

    [[nodiscard]] friend constexpr bool operator==(const sld_binding&,
                                                   const sld_binding&) = default;
  };

  //! \brief One answer: the values of the query's named variables (those not starting with `_`), in order of first
  //!        occurrence in the query.
  struct sld_answer
  {
    //! \brief An answer's values as terms of a small store of their own, free variables shared across the answer
    //!        and named `_0`, `_1`, … as in the text; a cycle (possible without the occurs check) closes on the atom
    //!        `...`.
    struct terms
    {
      term_store           store;  //!< The values' cells, and nothing else.
      std::vector<term_id> values; //!< Per binding, in the order of `bindings`, its value in `store`.
    };

    std::vector<sld_binding> bindings;   //!< The values, as text.
    std::optional<terms>     structured; //!< The values as terms, when `sld_options::structured` asked for them.

    //! \brief The answer as `X = a, Y = [b]`, or `true` when the query has no named variable.
    [[nodiscard]] constexpr std::string to_string() const
    {
      if (bindings.empty()) {
        return "true";
      }
      std::string out;
      for (const sld_binding& b : bindings) {
        if (!out.empty()) {
          out += ", ";
        }
        out += b.variable;
        out += " = ";
        out += b.value;
      }
      return out;
    }

    //! \brief Whether the two answers bind the same variables to the same values (their text, canonical, decides).
    [[nodiscard]] friend constexpr bool operator==(const sld_answer& a,
                                                   const sld_answer& b)
    {
      return a.bindings == b.bindings;
    }
  };

  //! \brief The outcome of a query run to its end.
  struct sld_result
  {
    sld_status              status     {sld_status::exhausted}; //!< Why the search stopped.
    std::vector<sld_answer> answers;                            //!< The answers, in Prolog's order, with repetitions.
    std::size_t             inferences {0};                     //!< The goals called.
    std::string             message;                            //!< The error, when `status` is `error`.
  };

  //! \brief A query stored in a program: its goal and its named variables.
  struct sld_query
  {
    term_id                                      goal {no_id}; //!< The goal.
    std::vector<std::pair<std::string, term_id>> variables;    //!< Its named variables, in order of first occurrence.
  };

  class sld_engine;

  namespace detail {

    //! \brief What a goal's principal functor means to the engine.
    enum class builtin : std::uint8_t
    {
      none, conjunction, disjunction, if_then, cut, negation, call, succeed, fail, unify, not_unify, identical,
      not_identical, is, less, greater, less_equal, greater_equal, equal, not_equal, is_var, is_nonvar, is_atom,
      is_integer, is_atomic, is_compound, is_callable
    };

    //! \brief The evaluable functors of `is` and the comparisons.
    enum class arith : std::uint8_t
    {
      none, add, subtract, multiply, int_divide, mod, rem, abs, min, max, sign
    };

    struct builtin_entry
    {
      std::string_view name;
      std::uint8_t     arity;
      builtin          predicate;
      arith            function;
      std::uint8_t     function_arity; //!< 1 or 2 for an evaluable; with `-` and `+` both (see `arith_arity_both`).
    };

    //! \brief The names the engine gives a meaning to; a program interns them first, in this order.
    inline constexpr std::array<builtin_entry, 37> builtin_table {{
      {.name = ",", .arity = 2, .predicate = builtin::conjunction, .function = arith::none, .function_arity = 0},
      {.name = ";", .arity = 2, .predicate = builtin::disjunction, .function = arith::none, .function_arity = 0},
      {.name = "->", .arity = 2, .predicate = builtin::if_then, .function = arith::none, .function_arity = 0},
      {.name = "!", .arity = 0, .predicate = builtin::cut, .function = arith::none, .function_arity = 0},
      {.name = "\\+", .arity = 1, .predicate = builtin::negation, .function = arith::none, .function_arity = 0},
      {.name = "not", .arity = 1, .predicate = builtin::negation, .function = arith::none, .function_arity = 0},
      {.name = "call", .arity = 1, .predicate = builtin::call, .function = arith::none, .function_arity = 0},
      {.name = "true", .arity = 0, .predicate = builtin::succeed, .function = arith::none, .function_arity = 0},
      {.name = "fail", .arity = 0, .predicate = builtin::fail, .function = arith::none, .function_arity = 0},
      {.name = "false", .arity = 0, .predicate = builtin::fail, .function = arith::none, .function_arity = 0},
      {.name = "=", .arity = 2, .predicate = builtin::unify, .function = arith::none, .function_arity = 0},
      {.name = "\\=", .arity = 2, .predicate = builtin::not_unify, .function = arith::none, .function_arity = 0},
      {.name = "==", .arity = 2, .predicate = builtin::identical, .function = arith::none, .function_arity = 0},
      {.name = "\\==", .arity = 2, .predicate = builtin::not_identical, .function = arith::none, .function_arity = 0},
      {.name = "is", .arity = 2, .predicate = builtin::is, .function = arith::none, .function_arity = 0},
      {.name = "<", .arity = 2, .predicate = builtin::less, .function = arith::none, .function_arity = 0},
      {.name = ">", .arity = 2, .predicate = builtin::greater, .function = arith::none, .function_arity = 0},
      {.name = "=<", .arity = 2, .predicate = builtin::less_equal, .function = arith::none, .function_arity = 0},
      {.name = ">=", .arity = 2, .predicate = builtin::greater_equal, .function = arith::none, .function_arity = 0},
      {.name = "=:=", .arity = 2, .predicate = builtin::equal, .function = arith::none, .function_arity = 0},
      {.name = "=\\=", .arity = 2, .predicate = builtin::not_equal, .function = arith::none, .function_arity = 0},
      {.name = "var", .arity = 1, .predicate = builtin::is_var, .function = arith::none, .function_arity = 0},
      {.name = "nonvar", .arity = 1, .predicate = builtin::is_nonvar, .function = arith::none, .function_arity = 0},
      {.name = "atom", .arity = 1, .predicate = builtin::is_atom, .function = arith::none, .function_arity = 0},
      {.name = "integer", .arity = 1, .predicate = builtin::is_integer, .function = arith::none, .function_arity = 0},
      {.name = "atomic", .arity = 1, .predicate = builtin::is_atomic, .function = arith::none, .function_arity = 0},
      {.name = "compound", .arity = 1, .predicate = builtin::is_compound, .function = arith::none, .function_arity = 0},
      {.name = "callable", .arity = 1, .predicate = builtin::is_callable, .function = arith::none, .function_arity = 0},
      {.name = "+", .arity = 0, .predicate = builtin::none, .function = arith::add, .function_arity = 2},
      {.name = "-", .arity = 0, .predicate = builtin::none, .function = arith::subtract, .function_arity = 2},
      {.name = "*", .arity = 0, .predicate = builtin::none, .function = arith::multiply, .function_arity = 2},
      {.name = "//", .arity = 0, .predicate = builtin::none, .function = arith::int_divide, .function_arity = 2},
      {.name = "mod", .arity = 0, .predicate = builtin::none, .function = arith::mod, .function_arity = 2},
      {.name = "rem", .arity = 0, .predicate = builtin::none, .function = arith::rem, .function_arity = 2},
      {.name = "abs", .arity = 0, .predicate = builtin::none, .function = arith::abs, .function_arity = 1},
      {.name = "min", .arity = 0, .predicate = builtin::none, .function = arith::min, .function_arity = 2},
      {.name = "max", .arity = 0, .predicate = builtin::none, .function = arith::max, .function_arity = 2},
    }};

    //! \brief The symbol of `sign`, interned right after the table (it does not fit the table's shape: unary only).
    inline constexpr std::string_view sign_name {"sign"};

    //! \brief The first symbol id of the table: a store interns `'.'` and `[]` before it.
    inline constexpr symbol_id first_builtin_symbol {2};

    //! \brief `a + b`, `a - b`, `a * b` on 64-bit integers, or nothing on overflow.
    [[nodiscard]] constexpr std::optional<std::int64_t> checked(arith        op,
                                                                std::int64_t a,
                                                                std::int64_t b) noexcept
    {
      constexpr std::int64_t high {std::numeric_limits<std::int64_t>::max()};
      constexpr std::int64_t low  {std::numeric_limits<std::int64_t>::min()};
      switch (op) {
        case arith::add:
          if ((b > 0 && a > high - b) || (b < 0 && a < low - b)) {
            return std::nullopt;
          }
          return a + b;
        case arith::subtract:
          if ((b < 0 && a > high + b) || (b > 0 && a < low + b)) {
            return std::nullopt;
          }
          return a - b;
        default: // multiply
          if (a == 0 || b == 0) {
            return std::int64_t {0};
          }
          if ((a == -1 && b == low) || (b == -1 && a == low)) {
            return std::nullopt;
          }
          {
            const std::int64_t product {static_cast<std::int64_t>(static_cast<std::uint64_t>(a)
                                                                  * static_cast<std::uint64_t>(b))};
            if (product / b != a) {
              return std::nullopt;
            }
            return product;
          }
      }
    }
  } // namespace detail

  /*!
   * \brief A Prolog program: clauses grouped by predicate in the order given, and the queries read with them.
   *
   *        Clauses are stored renamed into contiguous blocks of the program's term store, so that resolving with one
   *        copies the block. A program can be read from text (`consult`) or built term by term (`add_clause`).
   */
  class program
  {
  public:

    //! \brief An empty program.
    constexpr program()
    {
      for (const detail::builtin_entry& e : detail::builtin_table) {
        (void)store_.symbols().intern(e.name);
      }
      (void)store_.symbols().intern(detail::sign_name);
    }

    /*!
     * \brief A program read from `source`.
     * \throws parse_error On a syntax error.
     * \throws std::invalid_argument On a clause that is not one (see `add_clause`).
     */
    constexpr explicit program(std::string_view source) : program()
    {
      consult(source);
    }

    /*!
     * \brief Adds the clauses of `source` after those already present, and records its queries `?- G.`.
     * \throws parse_error On a syntax error.
     * \throws std::invalid_argument On a clause that is not one (see `add_clause`).
     */
    constexpr void consult(std::string_view source)
    {
      const std::vector<parsed_clause> clauses {parse_program(store_, source)};
      for (const parsed_clause& c : clauses) {
        if (c.query) {
          queries_.push_back({c.term, c.variables});
        }
        else {
          add_clause(c.term);
        }
      }
    }

    /*!
     * \brief Adds a clause after those of its predicate: a fact `H` or a rule `:-(H, B)`.
     * \param clause A term of `store()`.
     * \throws std::invalid_argument When the head is not an atom or a compound term, when it names a built-in
     *         predicate or control construct, when the body holds an integer where a goal is expected, or when the
     *         clause is a directive `:- G`.
     * \throws std::out_of_range When `clause` is not a term of `store()`.
     */
    constexpr void add_clause(term_id clause)
    {
      store_.check_term(clause);
      if (store_.is_compound(clause) && store_.arity(clause) == 1 && store_.name(clause) == ":-") {
        throw std::invalid_argument("logical::logic::program: directives are not supported");
      }
      const bool    is_rule {store_.is_compound(clause) && store_.arity(clause) == 2 && store_.name(clause) == ":-"};
      const term_id head    {is_rule ? store_.arg(clause, 0) : clause};
      if (!store_.is_atom(head) && !store_.is_compound(head)) {
        throw std::invalid_argument("logical::logic::program: a clause head must be an atom or a compound term");
      }
      const symbol_id    name  {store_.symbol(head)};
      const std::size_t  arity {store_.arity(head)};
      if (role(name, arity) != detail::builtin::none) {
        throw std::invalid_argument("logical::logic::program: cannot redefine the built-in "
                                    + std::string {store_.name(head)} + "/"
                                    + detail::integer_string(static_cast<std::int64_t>(arity)));
      }
      if (is_rule) {
        check_body(store_.arg(clause, 1));
      }
      // Rename the clause into a contiguous block: resolution copies that block by relocation.
      const term_store::mark begin {store_.top()};
      const term_id          copy  {store_.rename(clause)};
      const term_store::mark end   {store_.top()};
      stored_clause          sc;
      sc.begin = begin;
      sc.end   = end;
      sc.head  = is_rule ? store_.arg(copy, 0) : copy;
      sc.body  = is_rule ? store_.arg(copy, 1) : no_id;
      set_key(sc);
      mark_single_occurrences(sc);
      const std::size_t p {find_or_add_predicate(name, arity)};
      predicates_[p].clauses.push_back(static_cast<std::uint32_t>(clauses_.size()));
      clauses_.push_back(sc);
    }

    //! \brief The program's terms (clauses, queries and their symbols).
    [[nodiscard]] constexpr term_store& store() noexcept
    {
      return store_;
    }

    //! \brief The program's terms.
    [[nodiscard]] constexpr const term_store& store() const noexcept
    {
      return store_;
    }

    //! \brief The queries read by `consult`, in order.
    [[nodiscard]] constexpr const std::vector<sld_query>& queries() const noexcept
    {
      return queries_;
    }

    //! \brief The number of clauses.
    [[nodiscard]] constexpr std::size_t clause_count() const noexcept
    {
      return clauses_.size();
    }

    //! \brief The number of predicates (distinct name/arity pairs with a clause).
    [[nodiscard]] constexpr std::size_t predicate_count() const noexcept
    {
      return predicates_.size();
    }

    /*!
     * \brief Runs a query to its end.
     * \param goal The query, as text (`append(X, Y, [a])`; a leading `?-` and a final `.` are optional).
     * \param options Its limits.
     * \return Its answers and how it ended.
     * \throws parse_error When `goal` is not a term.
     */
    [[nodiscard]] constexpr sld_result solve(std::string_view   goal,
                                             const sld_options& options = {}) const;

    /*!
     * \brief Runs a query stored in the program to its end.
     * \param index Its position in `queries()`.
     * \param options Its limits.
     * \return Its answers and how it ended.
     * \throws std::out_of_range When there is no such query.
     */
    [[nodiscard]] constexpr sld_result solve(std::size_t        index,
                                             const sld_options& options = {}) const;

  private:

    friend class sld_engine;

    struct stored_clause
    {
      term_store::mark  begin;
      term_store::mark  end;
      term_id           head       {no_id};
      term_id           body       {no_id};               //!< `no_id` for a fact.
      term_kind         key_kind   {term_kind::variable}; //!< The kind of the head's first argument, if any.
      symbol_id         key_symbol {no_id};
      std::size_t       key_arity  {0};
      std::int64_t      key_value  {0};
      std::vector<bool> once; //!< Per cell of the block: a variable occurring once in the head.
    };
    struct predicate
    {
      symbol_id                  name           {no_id};
      std::size_t                arity          {0};
      std::uint32_t              next_same_name {no_id};
      std::vector<std::uint32_t> clauses;
    };

    [[nodiscard]] constexpr detail::builtin role(symbol_id   name,
                                                 std::size_t arity) const
    {
      const std::size_t index {static_cast<std::size_t>(name) - detail::first_builtin_symbol};
      if (name < detail::first_builtin_symbol || index >= detail::builtin_table.size()) {
        return detail::builtin::none;
      }
      const detail::builtin_entry& e {detail::builtin_table[index]};
      return e.arity == arity ? e.predicate : detail::builtin::none;
    }

    [[nodiscard]] constexpr detail::arith function(symbol_id   name,
                                                   std::size_t arity) const
    {
      if (name == detail::first_builtin_symbol + detail::builtin_table.size()) {
        return arity == 1 ? detail::arith::sign : detail::arith::none;
      }
      const std::size_t index {static_cast<std::size_t>(name) - detail::first_builtin_symbol};
      if (name < detail::first_builtin_symbol || index >= detail::builtin_table.size()) {
        return detail::arith::none;
      }
      const detail::builtin_entry& e {detail::builtin_table[index]};
      if (e.function == detail::arith::none) {
        return e.function;
      }
      if (e.function_arity == arity || (arity == 1 && (e.function == detail::arith::subtract
                                                       || e.function == detail::arith::add))) {
        return e.function;
      }
      return detail::arith::none;
    }

    [[nodiscard]] constexpr std::uint32_t find_predicate(symbol_id   name,
                                                         std::size_t arity) const
    {
      std::uint32_t p {name < first_by_name_.size() ? first_by_name_[name] : no_id};
      while (p != no_id && predicates_[p].arity != arity) {
        p = predicates_[p].next_same_name;
      }
      return p;
    }

    constexpr std::size_t find_or_add_predicate(symbol_id   name,
                                                std::size_t arity)
    {
      const std::uint32_t found {find_predicate(name, arity)};
      if (found != no_id) {
        return found;
      }
      if (first_by_name_.size() <= name) {
        first_by_name_.resize(static_cast<std::size_t>(name) + 1, no_id);
      }
      predicate p;
      p.name               = name;
      p.arity              = arity;
      p.next_same_name     = first_by_name_[name];
      first_by_name_[name] = static_cast<std::uint32_t>(predicates_.size());
      predicates_.push_back(std::move(p));
      return predicates_.size() - 1;
    }

    //! \brief Rejects an integer where the control constructs of a body expect a goal.
    constexpr void check_body(term_id body) const
    {
      std::vector<term_id> pending {body};
      while (!pending.empty()) {
        const term_id g {pending.back()};
        pending.pop_back();
        if (store_.is_integer(g)) {
          throw std::invalid_argument("logical::logic::program: an integer is not a goal");
        }
        if (store_.is_compound(g)) {
          const detail::builtin b {role(store_.symbol(g), store_.arity(g))};
          if (b == detail::builtin::conjunction || b == detail::builtin::disjunction
              || b == detail::builtin::if_then) {
            pending.push_back(store_.arg(g, 0));
            pending.push_back(store_.arg(g, 1));
          }
        }
      }
    }

    //! \brief Marks the head variables that occur once in the head: binding one during head unification needs no
    //!        occurs check, since no other part of the head can have put it into the goal.
    constexpr void mark_single_occurrences(stored_clause& c) const
    {
      std::vector<std::uint8_t> seen(c.end.cells - c.begin.cells, 0);
      std::vector<term_id>      pending {c.head};
      while (!pending.empty()) {
        const term_id t {pending.back()};
        pending.pop_back();
        if (store_.is_variable(t)) {
          std::uint8_t& n {seen[t - c.begin.cells]};
          n = static_cast<std::uint8_t>(n < 2 ? n + 1 : 2);
        }
        for (const term_id a : store_.args(t)) {
          pending.push_back(a);
        }
      }
      c.once.resize(seen.size());
      for (std::size_t k {0}; k < seen.size(); ++k) {
        c.once[k] = seen[k] == 1;
      }
    }

    constexpr void set_key(stored_clause& c) const
    {
      if (store_.arity(c.head) == 0) {
        return;
      }
      const term_id a {store_.arg(c.head, 0)};
      c.key_kind = store_.kind(a);
      if (c.key_kind == term_kind::integer) {
        c.key_value = store_.value(a);
      }
      else if (c.key_kind != term_kind::variable) {
        c.key_symbol = store_.symbol(a);
        c.key_arity  = store_.arity(a);
      }
    }

    term_store                 store_;
    std::vector<stored_clause> clauses_;
    std::vector<predicate>     predicates_;
    std::vector<std::uint32_t> first_by_name_;
    std::vector<sld_query>     queries_;
  };

  /*!
   * \brief An SLD search for the answers of one query, produced one at a time by `next()`.
   *
   *        The engine works on its own copy of the program's terms; the program must outlive it.
   */
  class sld_engine
  {
  public:

    /*!
     * \brief A search for the answers of `goal` against `prog`.
     * \param prog The program.
     * \param goal The query as text; a leading `?-` and a final `.` are optional.
     * \param options The limits.
     * \throws parse_error When `goal` is not a term.
     */
    constexpr sld_engine(const program&     prog,
                         std::string_view   goal,
                         const sld_options& options = {})
      : program_ {&prog}, store_ {prog.store_}, options_ {options}
    {
      const parsed_clause q {parse_term(store_, goal)};
      start(q.term, q.variables);
    }

    /*!
     * \brief A search for the answers of the query `prog.queries()[index]`.
     * \throws std::out_of_range When there is no such query.
     */
    constexpr sld_engine(const program&     prog,
                         std::size_t        index,
                         const sld_options& options = {})
      : program_ {&prog}, store_ {prog.store_}, options_ {options}
    {
      if (index >= prog.queries_.size()) {
        throw std::out_of_range("logical::logic::sld_engine: no such query");
      }
      start(prog.queries_[index].goal, prog.queries_[index].variables);
    }

    /*!
     * \brief The next answer, the search allowed at most `max_inferences` more inferences in this call: when they
     *        run out first, nothing is returned and `status()` is `paused`, and the next call resumes the search
     *        where it stopped (nothing is redone). The overall `sld_options::max_inferences` still applies.
     * \param max_inferences The inferences this call may make.
     * \param stop           A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \return The answer, or nothing when the search has ended or paused (then `status()` tells which).
     */
    constexpr std::optional<sld_answer> next(std::size_t max_inferences,
                                             stop_flag   stop = nullptr)
    {
      if (status_ == sld_status::paused) {
        status_ = sld_status::running;
      }
      if (status_ != sld_status::running) {
        return std::nullopt;
      }
      pause_at_ = max_inferences > std::numeric_limits<std::size_t>::max() - inferences_
                    ? std::numeric_limits<std::size_t>::max()
                    : inferences_ + max_inferences;
      if (answers_ >= options_.max_solutions) {
        status_ = sld_status::solution_limit;
        return std::nullopt;
      }
      if (answered_) {
        answered_ = false;
        const outcome o {backtrack()};
        if (o != outcome::ok) {
          if (o == outcome::failed) {
            status_ = sld_status::exhausted;
          }
          return std::nullopt;
        }
      }
      if (!run(stop)) {
        return std::nullopt;
      }
      answered_ = true;
      ++answers_;
      return answer();
    }

    //! \brief The next answer; alias for `next(unlimited)`.
    constexpr std::optional<sld_answer> next()
    {
      return next(std::numeric_limits<std::size_t>::max());
    }

    //! \brief `running` while answers may remain, `paused` when a call's work ran out, then why the search ended.
    [[nodiscard]] constexpr sld_status status() const noexcept
    {
      return status_;
    }

    //! \brief The goals called so far.
    [[nodiscard]] constexpr std::size_t inferences() const noexcept
    {
      return inferences_;
    }

    //! \brief The error, when `status()` is `error`.
    [[nodiscard]] constexpr const std::string& message() const noexcept
    {
      return message_;
    }

  private:

    struct frame
    {
      term_id       goal       {no_id};
      std::uint32_t next       {no_id};
      std::uint32_t barrier    {0}; //!< The choicepoint height `!` cuts back to; for a cut marker, its target.
      bool          cut_marker {false};
    };
    struct choicepoint
    {
      bool             retry_clauses {false}; //!< A predicate's remaining clauses, or else an alternative goal list.
      term_id          goal          {no_id};
      std::uint32_t    continuation  {no_id};
      std::uint32_t    predicate     {no_id};
      std::uint32_t    next_clause   {0};
      std::uint32_t    barrier       {0};
      std::size_t      trail         {0};
      term_store::mark heap;
      std::size_t      frames        {0};
    };
    struct arithmetic_item
    {
      term_id       term;
      detail::arith op;
    };

    enum class outcome : std::uint8_t { ok, failed, error };

    constexpr void start(term_id                                             goal,
                         const std::vector<std::pair<std::string, term_id>>& variables)
    {
      for (const auto& [name, id] : variables) {
        if (name.front() != '_') {
          query_vars_.emplace_back(name, id);
        }
      }
      fail_goal_ = store_.atom("fail");
      goals_     = push_frame(goal, no_id, 0);
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr std::uint32_t push_frame(term_id       goal,
                                              std::uint32_t next,
                                              std::uint32_t barrier)
    {
      // A completed frame can be overwritten only beyond the extent the youngest choicepoint will restore.
      if (reusable_frame_ != no_id
          && (choicepoints_.empty() || reusable_frame_ >= choicepoints_.back().frames)) {
        const std::uint32_t reused {reusable_frame_};
        reusable_frame_ = no_id;
        frames_[reused] = {.goal = goal, .next = next, .barrier = barrier, .cut_marker = false};
        return reused;
      }
      frames_.push_back({goal, next, barrier, false});
      return static_cast<std::uint32_t>(frames_.size() - 1);
    }

    constexpr std::uint32_t push_cut_marker(std::uint32_t target,
                                            std::uint32_t next)
    {
      frames_.push_back({no_id, next, target, true});
      return static_cast<std::uint32_t>(frames_.size() - 1);
    }

    [[nodiscard]] constexpr std::uint32_t height() const noexcept
    {
      return static_cast<std::uint32_t>(choicepoints_.size());
    }

    constexpr void push_alternative(std::uint32_t continuation)
    {
      choicepoint cp;
      cp.continuation = continuation;
      cp.trail        = binds_.trail_size();
      cp.heap         = store_.top();
      cp.frames       = frames_.size();
      choicepoints_.push_back(cp);
    }

    constexpr void cut(std::uint32_t barrier)
    {
      if (choicepoints_.size() > barrier) {
        choicepoints_.resize(barrier);
      }
    }

    constexpr outcome raise(std::string message)
    {
      message_ = std::move(message);
      status_  = sld_status::error;
      return outcome::error;
    }

    [[nodiscard]] constexpr std::string indicator(term_id g) const
    {
      std::string out;
      detail::append_atom(out, store_.name(g));
      out += '/';
      detail::append_integer(out, static_cast<std::int64_t>(store_.arity(g)));
      return out;
    }

    //! \brief The main loop: true at an answer, false when the search ends (status set).
    constexpr bool run(stop_flag stop)
    {
      const std::size_t inferences_at_start {inferences_};
      while (true) {
        if (goals_ == no_id) {
          return true;
        }
        const std::uint32_t current {goals_};
        const frame         f       {frames_[current]};
        if (f.cut_marker) {
          goals_ = f.next;
          cut(f.barrier);
          continue;
        }
        if (inferences_ >= options_.max_inferences) {
          status_ = sld_status::inference_limit;
          return false;
        }
        if (inferences_ >= pause_at_) {
          status_ = sld_status::paused; // the goal stays first, to be called when the search resumes
          return false;
        }
        if (((inferences_ - inferences_at_start) & 0xFFU) == 0) {
          if (stop_requested(stop)) {
            status_ = sld_status::paused;
            return false;
          }
        }
        goals_ = f.next;
        ++inferences_;
        reusable_frame_ = current;
        const outcome o {step(f)};
        reusable_frame_ = no_id;
        if (o == outcome::error) {
          return false;
        }
        if (o == outcome::failed) {
          const outcome b {backtrack()};
          if (b != outcome::ok) {
            if (b == outcome::failed) {
              status_ = sld_status::exhausted;
            }
            return false;
          }
        }
      }
    }

    //! \brief Resumes the youngest choicepoint: `ok`, or `failed` when none is left, or `error`.
    constexpr outcome backtrack()
    {
      while (!choicepoints_.empty()) {
        const choicepoint cp {choicepoints_.back()};
        binds_.undo(cp.trail);
        store_.truncate(cp.heap);
        frames_.resize(cp.frames);
        if (!cp.retry_clauses) {
          choicepoints_.pop_back();
          goals_ = cp.continuation;
          return outcome::ok;
        }
        const outcome o {call_clauses(cp.goal, cp.continuation, cp.predicate, cp.next_clause, true)};
        if (o != outcome::failed) {
          return o;
        }
      }
      return outcome::failed;
    }

    //! \brief Whether clause `c` may match a goal whose first argument (dereferenced) is `first`.
    [[nodiscard]] constexpr bool may_match(const program::stored_clause& c,
                                           term_id                       first) const
    {
      if (first == no_id || c.key_kind == term_kind::variable) {
        return true;
      }
      const auto&     cell {detail::term_access::cell(store_, first)};
      const term_kind k    {cell.kind};
      if (k == term_kind::variable) {
        return true;
      }
      if (k != c.key_kind) {
        return false;
      }
      if (k == term_kind::integer) {
        return cell.value == c.key_value;
      }
      return cell.symbol == c.key_symbol && cell.arity == c.key_arity;
    }

    [[nodiscard]] constexpr std::uint32_t next_candidate(const program::predicate& p,
                                                         term_id                   first,
                                                         std::uint32_t             from) const
    {
      for (std::uint32_t k {from}; k < p.clauses.size(); ++k) {
        if (may_match(program_->clauses_[p.clauses[k]], first)) {
          return k;
        }
      }
      return no_id;
    }

    /*!
     * \brief Resolves `goal` with the clauses of predicate `pred` from position `from`. With `have_choicepoint`, the
     *        youngest choicepoint is this call's, its state already restored.
     */
    constexpr outcome call_clauses(term_id       goal,
                                   std::uint32_t continuation,
                                   std::uint32_t pred,
                                   std::uint32_t from,
                                   bool          have_choicepoint)
    {
      const program::predicate& p          {program_->predicates_[pred]};
      const auto                goal_args  {detail::term_access::args(store_, goal)};
      const term_id             first      {p.arity == 0 ? no_id : binds_.deref(goal_args[0])};
      const std::uint32_t       barrier    {have_choicepoint ? height() - 1 : height()};
      const std::size_t         trail_mark {binds_.trail_size()};
      const term_store::mark    heap_mark  {store_.top()};
      std::uint32_t             k          {next_candidate(p, first, from)};
      while (k != no_id) {
        const std::uint32_t after {next_candidate(p, first, k + 1)};
        if (after != no_id) {
          if (!have_choicepoint) {
            choicepoint cp;
            cp.retry_clauses = true;
            cp.goal          = goal;
            cp.continuation  = continuation;
            cp.predicate     = pred;
            cp.trail         = trail_mark;
            cp.heap          = heap_mark;
            cp.frames        = frames_.size();
            choicepoints_.push_back(cp);
            have_choicepoint = true;
          }
          choicepoints_.back().next_clause = after;
        }
        else if (have_choicepoint) {
          choicepoints_.pop_back();
          have_choicepoint = false;
        }
        const program::stored_clause& c      {program_->clauses_[p.clauses[k]]};
        const term_id                 offset {store_.relocate(c.begin, c.end)};
        std::size_t                   budget {options_.max_term_work};
        scratch_.once      = &c.once;
        scratch_.once_base = static_cast<term_id>(c.begin.cells) + offset;
        const auto o {detail::unify_terms(store_, binds_, goal, c.head + offset, options_.occurs_check, scratch_,
                                          budget)};
        scratch_.once = nullptr;
        if (o == detail::unify_outcome::unified) {
          if (c.body != no_id) {
            goals_ = push_frame(c.body + offset, continuation, barrier);
          }
          else {
            goals_ = continuation;
          }
          return outcome::ok;
        }
        if (o == detail::unify_outcome::too_large) {
          return raise("resource error: term too large or cyclic");
        }
        binds_.undo(trail_mark);
        store_.truncate(heap_mark);
        k = after;
      }
      return outcome::failed;
    }

    //! \brief Unifies `a` and `b` (true/false), or raises a resource error.
    constexpr outcome unify(term_id a,
                            term_id b)
    {
      std::size_t budget {options_.max_term_work};
      const auto  o      {detail::unify_terms(store_, binds_, a, b, options_.occurs_check, scratch_, budget)};
      if (o == detail::unify_outcome::too_large) {
        return raise("resource error: term too large or cyclic");
      }
      return o == detail::unify_outcome::unified ? outcome::ok : outcome::failed;
    }

    //! \brief Whether `a` and `b` are identical under the bindings: 1 yes, 0 no, -1 too large.
    [[nodiscard]] constexpr int identical(term_id a,
                                          term_id b) const
    {
      std::size_t                              budget  {options_.max_term_work};
      std::vector<std::pair<term_id, term_id>> pending {{a, b}};
      while (!pending.empty()) {
        const term_id x {binds_.deref(pending.back().first)};
        const term_id y {binds_.deref(pending.back().second)};
        pending.pop_back();
        if (budget-- == 0) {
          return -1;
        }
        if (x == y) {
          continue;
        }
        const auto&     cx {detail::term_access::cell(store_, x)};
        const auto&     cy {detail::term_access::cell(store_, y)};
        const term_kind k  {cx.kind};
        if (k != cy.kind || k == term_kind::variable) {
          return 0;
        }
        if (k == term_kind::integer) {
          if (cx.value != cy.value) {
            return 0;
          }
          continue;
        }
        if (cx.symbol != cy.symbol || cx.arity != cy.arity) {
          return 0;
        }
        const auto xs {detail::term_access::args(store_, x)};
        const auto ys {detail::term_access::args(store_, y)};
        for (std::size_t i {0}; i < xs.size(); ++i) {
          pending.emplace_back(xs[i], ys[i]);
        }
      }
      return 1;
    }

    //! \brief Evaluates the arithmetic expression `t` into `value`, or raises an error.
    constexpr outcome evaluate(term_id       t,
                               std::int64_t& value)
    {
      const term_id top      {binds_.deref(t)};
      const auto&   top_cell {detail::term_access::cell(store_, top)};
      if (top_cell.kind == term_kind::integer) {
        value = top_cell.value;
        return outcome::ok;
      }
      if (top_cell.kind == term_kind::compound) {
        const detail::arith op {program_->function(top_cell.symbol, top_cell.arity)};
        if (op != detail::arith::none) {
          const auto    args   {detail::term_access::args(store_, top)};
          const term_id first  {binds_.deref(args[0])};
          const auto&   a_cell {detail::term_access::cell(store_, first)};
          if (a_cell.kind == term_kind::integer) {
            if (args.size() == 1) {
              const std::int64_t a {a_cell.value};
              if (op == detail::arith::add) {
                value = a;
              }
              else if (op == detail::arith::subtract || op == detail::arith::abs) {
                if (a == std::numeric_limits<std::int64_t>::min()) {
                  return raise("evaluation error: integer overflow");
                }
                value = (op == detail::arith::abs && a >= 0) ? a : -a;
              }
              else {
                value = static_cast<std::int64_t>(a > 0) - static_cast<std::int64_t>(a < 0);
              }
              return outcome::ok;
            }
            const term_id second {binds_.deref(args[1])};
            const auto&   b_cell {detail::term_access::cell(store_, second)};
            if (b_cell.kind == term_kind::integer) {
              const std::int64_t a {a_cell.value};
              const std::int64_t b {b_cell.value};
              switch (op) {
                case detail::arith::add:
                case detail::arith::subtract:
                case detail::arith::multiply: {
                    const std::optional<std::int64_t> r {detail::checked(op, a, b)};
                    if (!r) {
                      return raise("evaluation error: integer overflow");
                    }
                    value = *r;
                    return outcome::ok;
                  }
                case detail::arith::int_divide:
                case detail::arith::mod:
                case detail::arith::rem:
                  if (b == 0) {
                    return raise("evaluation error: zero divisor");
                  }
                  if (b == -1) {
                    if (op == detail::arith::int_divide) {
                      if (a == std::numeric_limits<std::int64_t>::min()) {
                        return raise("evaluation error: integer overflow");
                      }
                      value = -a;
                    }
                    else {
                      value = 0;
                    }
                    return outcome::ok;
                  }
                  if (op == detail::arith::int_divide) {
                    value = a / b;
                  }
                  else {
                    const std::int64_t r {a % b};
                    value = (op == detail::arith::mod && r != 0 && ((r < 0) != (b < 0))) ? r + b : r;
                  }
                  return outcome::ok;
                case detail::arith::min:
                  value = a < b ? a : b;
                  return outcome::ok;
                default:
                  value = a < b ? b : a;
                  return outcome::ok;
              }
            }
          }
        }
      }
      std::size_t budget {options_.max_term_work};
      arithmetic_pending_.clear();
      arithmetic_values_.clear();
      arithmetic_pending_.push_back({t, detail::arith::none});
      while (!arithmetic_pending_.empty()) {
        const arithmetic_item it {arithmetic_pending_.back()};
        arithmetic_pending_.pop_back();
        if (it.op != detail::arith::none) {
          const std::size_t  n {detail::term_access::cell(store_, it.term).arity};
          const std::int64_t b {arithmetic_values_.back()};
          if (n == 1) {
            arithmetic_values_.back() = 0;
            std::int64_t& out {arithmetic_values_.back()};
            switch (it.op) {
              case detail::arith::add:
                out = b;
                break;
              case detail::arith::subtract:
              case detail::arith::abs:
                if (b == std::numeric_limits<std::int64_t>::min()) {
                  return raise("evaluation error: integer overflow");
                }
                out = (it.op == detail::arith::abs && b >= 0) ? b : -b;
                break;
              default: // sign
                out = static_cast<std::int64_t>(b > 0) - static_cast<std::int64_t>(b < 0);
                break;
            }
            continue;
          }
          arithmetic_values_.pop_back();
          const std::int64_t a   {arithmetic_values_.back()};
          std::int64_t&      out {arithmetic_values_.back()};
          switch (it.op) {
            case detail::arith::add:
            case detail::arith::subtract:
            case detail::arith::multiply: {
                const std::optional<std::int64_t> r {detail::checked(it.op, a, b)};
                if (!r) {
                  return raise("evaluation error: integer overflow");
                }
                out = *r;
                break;
              }
            case detail::arith::int_divide:
            case detail::arith::mod:
            case detail::arith::rem:
              if (b == 0) {
                return raise("evaluation error: zero divisor");
              }
              if (b == -1) {
                if (it.op == detail::arith::int_divide) {
                  if (a == std::numeric_limits<std::int64_t>::min()) {
                    return raise("evaluation error: integer overflow");
                  }
                  out = -a;
                }
                else {
                  out = 0;
                }
                break;
              }
              if (it.op == detail::arith::int_divide) {
                out = a / b;
              }
              else {
                const std::int64_t r {a % b};
                out = (it.op == detail::arith::mod && r != 0 && ((r < 0) != (b < 0))) ? r + b : r;
              }
              break;
            case detail::arith::min:
              out = a < b ? a : b;
              break;
            default: // max
              out = a < b ? b : a;
              break;
          }
          continue;
        }
        if (budget-- == 0) {
          return raise("resource error: term too large or cyclic");
        }
        const term_id x    {binds_.deref(it.term)};
        const auto&   cell {detail::term_access::cell(store_, x)};
        switch (cell.kind) {
          case term_kind::integer:
            arithmetic_values_.push_back(cell.value);
            break;
          case term_kind::variable:
            return raise("instantiation error: unbound variable in arithmetic");
          case term_kind::atom:
            return raise("type error: evaluable expected, found " + indicator(x));
          default: { // compound
              const detail::arith op {program_->function(cell.symbol, cell.arity)};
              if (op == detail::arith::none) {
                return raise("type error: evaluable expected, found " + indicator(x));
              }
              arithmetic_pending_.push_back({x, op});
              const auto xs {detail::term_access::args(store_, x)};
              for (std::size_t k {xs.size()}; k > 0; --k) {
                arithmetic_pending_.push_back({xs[k - 1], detail::arith::none});
              }
              break;
            }
        }
      }
      value = arithmetic_values_.back();
      return outcome::ok;
    }

    //! \brief Evaluates both sides of a comparison and applies it.
    constexpr outcome compare(detail::builtin b,
                              term_id         x,
                              term_id         y)
    {
      std::int64_t u {0};
      std::int64_t v {0};
      if (evaluate(x, u) == outcome::error || evaluate(y, v) == outcome::error) {
        return outcome::error;
      }
      bool holds {false};
      switch (b) {
        case detail::builtin::less:
          holds = u < v;
          break;
        case detail::builtin::greater:
          holds = u > v;
          break;
        case detail::builtin::less_equal:
          holds = u <= v;
          break;
        case detail::builtin::greater_equal:
          holds = u >= v;
          break;
        case detail::builtin::equal:
          holds = u == v;
          break;
        default: // not_equal
          holds = u != v;
          break;
      }
      return holds ? outcome::ok : outcome::failed;
    }

    //! \brief `(c -> t ; e)` with the continuation `rest` and the cut barrier `barrier` of the construct.
    constexpr void if_then_else(term_id       c,
                                term_id       t,
                                term_id       e,
                                std::uint32_t rest,
                                std::uint32_t barrier)
    {
      const std::uint32_t h         {height()};
      push_alternative(push_frame(e, rest, barrier));
      const std::uint32_t then_part {push_frame(t, rest, barrier)};
      goals_ = push_frame(c, push_cut_marker(h, then_part), h + 1);
    }

    //! \brief Calls the goal of frame `f`; the continuation is already in `goals_`.
    constexpr outcome step(const frame& f)
    {
      const term_id   g    {binds_.deref(f.goal)};
      const auto&     cell {detail::term_access::cell(store_, g)};
      const term_kind k    {cell.kind};
      if (k == term_kind::variable) {
        return raise("instantiation error: unbound goal");
      }
      if (k == term_kind::integer) {
        return raise("type error: callable expected, found " + store_.to_string(g));
      }
      if (detail::term_access::cell(store_, f.goal).kind == term_kind::variable) {
        // A goal reached through a variable is called as call(G) is: a cut in it is local to it (ISO 7.6.2).
        goals_ = push_frame(g, goals_, height());
        return outcome::ok;
      }
      const std::size_t arity {cell.arity};
      const auto        args  {detail::term_access::args(store_, g)};
      auto              arg   = [&](std::size_t i) { return args[i]; };
      switch (program_->role(cell.symbol, arity)) {
        case detail::builtin::none: {
            const std::uint32_t p {program_->find_predicate(cell.symbol, arity)};
            if (p == no_id) {
              return raise("existence error: unknown procedure " + indicator(g));
            }
            return call_clauses(g, goals_, p, 0, false);
          }
        case detail::builtin::conjunction:
          goals_ = push_frame(arg(0), push_frame(arg(1), goals_, f.barrier), f.barrier);
          return outcome::ok;
        case detail::builtin::disjunction: {
            const term_id left      {binds_.deref(arg(0))};
            const auto&   left_cell {detail::term_access::cell(store_, left)};
            if (left_cell.kind == term_kind::compound
                && program_->role(left_cell.symbol, left_cell.arity)
                == detail::builtin::if_then) {
              const auto left_args {detail::term_access::args(store_, left)};
              if_then_else(left_args[0], left_args[1], arg(1), goals_, f.barrier);
              return outcome::ok;
            }
            push_alternative(push_frame(arg(1), goals_, f.barrier));
            goals_ = push_frame(left, goals_, f.barrier);
            return outcome::ok;
          }
        case detail::builtin::if_then:
          if_then_else(arg(0), arg(1), fail_goal_, goals_, f.barrier);
          return outcome::ok;
        case detail::builtin::cut:
          cut(f.barrier);
          return outcome::ok;
        case detail::builtin::negation: {
            const std::uint32_t h {height()};
            push_alternative(goals_);
            goals_ = push_frame(arg(0), push_cut_marker(h, push_frame(fail_goal_, no_id, 0)), h + 1);
            return outcome::ok;
          }
        case detail::builtin::call:
          goals_ = push_frame(arg(0), goals_, height());
          return outcome::ok;
        case detail::builtin::succeed:
          return outcome::ok;
        case detail::builtin::fail:
          return outcome::failed;
        case detail::builtin::unify:
          return unify(arg(0), arg(1));
        case detail::builtin::not_unify: {
            const std::size_t mark {binds_.trail_size()};
            const outcome     o    {unify(arg(0), arg(1))};
            binds_.undo(mark);
            if (o == outcome::error) {
              return o;
            }
            return o == outcome::ok ? outcome::failed : outcome::ok;
          }
        case detail::builtin::identical:
        case detail::builtin::not_identical: {
            const int same {identical(arg(0), arg(1))};
            if (same < 0) {
              return raise("resource error: term too large or cyclic");
            }
            const bool want {program_->role(cell.symbol, arity) == detail::builtin::identical};
            return (same == 1) == want ? outcome::ok : outcome::failed;
          }
        case detail::builtin::is: {
            std::int64_t value {0};
            if (evaluate(arg(1), value) == outcome::error) {
              return outcome::error;
            }
            return unify(arg(0), store_.integer(value));
          }
        case detail::builtin::less:
        case detail::builtin::greater:
        case detail::builtin::less_equal:
        case detail::builtin::greater_equal:
        case detail::builtin::equal:
        case detail::builtin::not_equal:
          return compare(program_->role(cell.symbol, arity), arg(0), arg(1));
        default:
          const term_kind argument_kind {detail::term_access::cell(store_, binds_.deref(arg(0))).kind};
          return type_test(program_->role(cell.symbol, arity), argument_kind);
      }
    }

    [[nodiscard]] static constexpr outcome type_test(detail::builtin b,
                                                     term_kind       k) noexcept
    {
      bool holds {false};
      switch (b) {
        case detail::builtin::is_var:
          holds = k == term_kind::variable;
          break;
        case detail::builtin::is_nonvar:
          holds = k != term_kind::variable;
          break;
        case detail::builtin::is_atom:
          holds = k == term_kind::atom;
          break;
        case detail::builtin::is_integer:
          holds = k == term_kind::integer;
          break;
        case detail::builtin::is_atomic:
          holds = k == term_kind::atom || k == term_kind::integer;
          break;
        case detail::builtin::is_compound:
          holds = k == term_kind::compound;
          break;
        default: // is_callable
          holds = k == term_kind::atom || k == term_kind::compound;
          break;
      }
      return holds ? outcome::ok : outcome::failed;
    }

    [[nodiscard]] constexpr sld_answer answer() const
    {
      sld_answer           out;
      std::vector<term_id> naming;
      for (const auto& [name, id] : query_vars_) {
        out.bindings.push_back(
          {name, detail::write_term(store_, id, &binds_, &naming)});
      }
      if (options_.structured) {
        out.structured.emplace();
        std::vector<std::pair<term_id, term_id>> variables;
        for (const auto& [name, id] : query_vars_) {
          out.structured->values.push_back(copy_out(id, out.structured->store, variables));
        }
      }
      return out;
    }

    /*!
     * \brief A copy of `t` as bound, into `into`: each free variable copied once (in `variables`, from the engine's
     *        to the copy's), named `_0`, `_1`, … by first occurrence; a cycle closes on the atom `...`.
     */
    [[nodiscard]] constexpr term_id copy_out(term_id                                   t,
                                             term_store&                               into,
                                             std::vector<std::pair<term_id, term_id>>& variables) const
    {
      struct item
      {
        term_id t;
        bool    expanded;
      };
      std::vector<item>    pending {{t, false}};
      std::vector<term_id> results;
      std::vector<bool>    open;
      while (!pending.empty()) {
        const item it {pending.back()};
        pending.pop_back();
        if (it.expanded) {
          open[it.t] = false;
          const std::size_t n     {store_.arity(it.t)};
          const std::size_t first {results.size() - n};
          const term_id     c     {into.compound(store_.name(it.t), std::span<const term_id> {results}.subspan(first))};
          results.resize(first);
          results.push_back(c);
          continue;
        }
        const term_id x {binds_.deref(it.t)};
        switch (store_.kind(x)) {
          case term_kind::atom:
            results.push_back(into.atom(store_.name(x)));
            break;
          case term_kind::integer:
            results.push_back(into.integer(store_.value(x)));
            break;
          case term_kind::variable: {
              term_id copy {no_id};
              for (const auto& [from, to] : variables) {
                copy = from == x ? to : copy;
              }
              if (copy == no_id) {
                copy = into.variable("_" + detail::integer_string(static_cast<std::int64_t>(variables.size())));
                variables.emplace_back(x, copy);
              }
              results.push_back(copy);
            }
            break;
          default: { // compound
              if (open.size() <= x) {
                open.resize(static_cast<std::size_t>(x) + 1, false);
              }
              if (open[x]) {
                results.push_back(into.atom("..."));
                break;
              }
              open[x] = true;
              pending.push_back({x, true});
              const auto xs {store_.args(x)};
              for (std::size_t k {xs.size()}; k > 0; --k) {
                pending.push_back({xs[k - 1], false});
              }
              break;
            }
        }
      }
      return results.back();
    }

    const program*                               program_;
    term_store                                   store_;
    sld_options                                  options_;
    bindings                                     binds_;
    detail::unify_scratch                        scratch_;
    std::vector<arithmetic_item>                 arithmetic_pending_;
    std::vector<std::int64_t>                    arithmetic_values_;
    std::vector<frame>                           frames_;
    std::vector<choicepoint>                     choicepoints_;
    std::vector<std::pair<std::string, term_id>> query_vars_;
    term_id                                      fail_goal_      {no_id};
    std::uint32_t                                goals_          {no_id};
    std::uint32_t                                reusable_frame_ {no_id};
    sld_status                                   status_         {sld_status::running};
    std::size_t                                  pause_at_       {std::numeric_limits<std::size_t>::max()}; //!< This call's limit.
    std::size_t                                  inferences_     {0};
    std::size_t                                  answers_        {0};
    bool                                         answered_       {false};
    std::string                                  message_;
  };

  namespace detail {

    [[nodiscard]] constexpr sld_result drain(sld_engine& engine)
    {
      sld_result result;
      while (std::optional<sld_answer> a {engine.next()}) {
        result.answers.push_back(std::move(*a));
      }
      result.status     = engine.status();
      result.inferences = engine.inferences();
      result.message    = engine.message();
      return result;
    }
  } // namespace detail

  constexpr sld_result program::solve(std::string_view   goal,
                                      const sld_options& options) const
  {
    sld_engine engine {*this, goal, options};
    return detail::drain(engine);
  }

  constexpr sld_result program::solve(std::size_t        index,
                                      const sld_options& options) const
  {
    sld_engine engine {*this, index, options};
    return detail::drain(engine);
  }
} // namespace logical::logic

#endif // LOGICAL_LOGIC_SLD_HPP

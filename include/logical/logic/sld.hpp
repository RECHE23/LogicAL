/*!
 * \file sld.hpp
 * \brief A Prolog interpreter: SLD resolution with Prolog's search rule (depth first, goals left to right, clauses
 *        in order), the control constructs `,`, `;`, `->`, `!`, `\+`, `call/1`, `true`, `fail`, unification `=` and
 *        `\=`, identity `==` and `\==`, integer arithmetic `is` with `+ - * // mod rem abs min max sign` and the
 *        comparisons `< =< > >= =:= =\=`, and the type tests `var nonvar atom integer atomic compound callable`.
 *
 *        Its one key idea: clauses are compiled when added into a flat WAM-style instruction stream over a tagged
 *        64-bit word heap, with best-argument indexing, ground-term sharing, register coalescing, lazy shallow
 *        backtracking, inline integer arithmetic, conditional trailing, environment trimming, and last-call
 *        optimisation. The entire proof state is explicit data, never native recursion, so deep derivations cost
 *        heap rather than call stack and run in a C++20 constant expression. Every search is bounded: a budget of
 *        inferences ends it with `inference_limit`, and an evaluation error ends it with `error`, as an uncaught
 *        exception ends a Prolog query.
 *
 *        The occurs check is on by default (sound unification; set it off for ISO Prolog's behaviour, where
 *        unification can build cyclic terms, written with `...` where a cycle closes). There is no garbage
 *        collection: the heap grows with the allocations made since the oldest live choicepoint.
 */
#ifndef LOGICAL_LOGIC_SLD_HPP
#define LOGICAL_LOGIC_SLD_HPP

#include "parser.hpp"
#include "term.hpp"
#include "unify.hpp"

#include <algorithm>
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

#include "../core/id_table.hpp"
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

  class program;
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
      std::uint8_t     function_arity; //!< 1 or 2 for an evaluable; with `-` and `+` both.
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

    //! \brief The symbol of `sign`, interned right after the table.
    inline constexpr std::string_view sign_name {"sign"};

    //! \brief The first symbol id of the table: a store interns `'.'` and `[]` before it.
    inline constexpr symbol_id first_builtin_symbol {2};

    //! \brief Symbol id of `fail` (index 8 in `builtin_table`).
    inline constexpr symbol_id fail_symbol {first_builtin_symbol + 8U};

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

    //! \brief Built-in predicate role of `(name, arity)`.
    [[nodiscard]] constexpr builtin builtin_role(symbol_id   name,
                                                 std::size_t arity) noexcept
    {
      const std::size_t index {static_cast<std::size_t>(name) - first_builtin_symbol};
      if (name < first_builtin_symbol || index >= builtin_table.size()) {
        return builtin::none;
      }
      const builtin_entry& e {builtin_table[index]};
      return e.arity == arity ? e.predicate : builtin::none;
    }

    //! \brief Arithmetic function role of `(name, arity)`.
    [[nodiscard]] constexpr arith arith_function(symbol_id   name,
                                                 std::size_t arity) noexcept
    {
      if (name == first_builtin_symbol + builtin_table.size()) {
        return arity == 1 ? arith::sign : arith::none;
      }
      const std::size_t index {static_cast<std::size_t>(name) - first_builtin_symbol};
      if (name < first_builtin_symbol || index >= builtin_table.size()) {
        return arith::none;
      }
      const builtin_entry& e {builtin_table[index]};
      if (e.function == arith::none) {
        return e.function;
      }
      if (e.function_arity == arity || (arity == 1 && (e.function == arith::subtract
                                                       || e.function == arith::add))) {
        return e.function;
      }
      return arith::none;
    }

    //! \brief Tagged 64-bit runtime term word (low 3 bits are the tag).
    using word = std::uint64_t;

    inline constexpr word word_tag_mask         {7ULL};
    inline constexpr word tag_ref               {0ULL}; //!< Heap reference; unbound iff `heap[idx] == w`.
    inline constexpr word tag_int               {1ULL}; //!< Unboxed 61-bit signed integer.
    inline constexpr word tag_bigint            {2ULL}; //!< Boxed 64-bit signed integer stored at `heap[idx]`.
    inline constexpr word tag_atom              {3ULL}; //!< Interned atom (`symbol_id = w >> 3`).
    inline constexpr word tag_list              {4ULL}; //!< List `[H|T]` at `heap[idx]`, `heap[idx + 1]`.
    inline constexpr word tag_str               {5ULL}; //!< Compound `f(A1..An)` with functor header at `heap[idx]`.
    inline constexpr word no_word               {~word {0}};

    inline constexpr std::int64_t small_int_min {-static_cast<std::int64_t>(std::uint64_t {1} << 60U)};
    inline constexpr std::int64_t small_int_max {static_cast<std::int64_t>(std::uint64_t {1} << 60U) - 1};

    [[nodiscard]] constexpr word word_tag(word w) noexcept
    {
      return w & word_tag_mask;
    }

    [[nodiscard]] constexpr std::uint32_t word_payload(word w) noexcept
    {
      return static_cast<std::uint32_t>(w >> 3U);
    }

    [[nodiscard]] constexpr word make_ref(std::uint32_t idx) noexcept
    {
      return static_cast<word>(idx) << 3U;
    }

    [[nodiscard]] constexpr word make_atom(symbol_id sym) noexcept
    {
      return (static_cast<word>(sym) << 3U) | tag_atom;
    }

    [[nodiscard]] constexpr word make_list(std::uint32_t addr) noexcept
    {
      return (static_cast<word>(addr) << 3U) | tag_list;
    }

    [[nodiscard]] constexpr word make_str(std::uint32_t addr) noexcept
    {
      return (static_cast<word>(addr) << 3U) | tag_str;
    }

    [[nodiscard]] constexpr word make_bigint_ref(std::uint32_t addr) noexcept
    {
      return (static_cast<word>(addr) << 3U) | tag_bigint;
    }

    [[nodiscard]] constexpr bool fits_small_int(std::int64_t v) noexcept
    {
      return v >= small_int_min && v <= small_int_max;
    }

    [[nodiscard]] constexpr word make_small_int(std::int64_t v) noexcept
    {
      return (static_cast<word>(v) << 3U) | tag_int;
    }

    [[nodiscard]] constexpr std::int64_t decode_small_int(word w) noexcept
    {
      const word     u        {w >> 3U};
      constexpr word sign_bit {word {1} << 60U};
      return static_cast<std::int64_t>((u ^ sign_bit) - sign_bit);
    }

    [[nodiscard]] constexpr word make_functor(symbol_id     sym,
                                              std::uint32_t arity) noexcept
    {
      return (static_cast<word>(arity) << 32U) | static_cast<word>(sym);
    }

    [[nodiscard]] constexpr symbol_id functor_symbol(word f) noexcept
    {
      return static_cast<symbol_id>(f & 0xFFFFFFFFULL);
    }

    [[nodiscard]] constexpr std::uint32_t functor_arity(word f) noexcept
    {
      return static_cast<std::uint32_t>(f >> 32U);
    }

    inline constexpr word word_nil  {make_atom(term_store::nil_symbol)};
    inline constexpr word word_fail {make_atom(fail_symbol)};

    //! \brief WAM-style bytecode opcodes (head ops, inline subarg descriptors, and body ops).
    enum class opcode : std::uint8_t
    {
      // Head-only instructions (executed in the dedicated head loop before the body):
      get_const,    //!< Match `x[a]` with `consts[b]`.
      get_list,     //!< Match/build `[H|T]` on `x[a]`, consuming `aux` inline `sub_*` descriptors.
      get_str,      //!< Match/build functor `consts[b]` on `x[a]`, consuming `aux` inline `sub_*` descriptors.
      move,         //!< Copy `x[b]` into `x[a]`.
      unify_vars,   //!< Unify `x[a]` and `x[b]`.
      // Inline sub-argument descriptors (consumed by `get_list`, `get_str`, `put_list`, `put_str`; never dispatched):
      sub_var,      //!< Unseen variable (`slot = a`).
      sub_val,      //!< Seen variable (`slot = a`).
      sub_const,    //!< Ground constant (`const_idx = b`).
      sub_void,     //!< `a` consecutive anonymous voids.
      // Non-ticking body instructions (must stay strictly before `tick`):
      put_var,      //!< Allocate a fresh heap variable into `x[a]` and `x[b]`.
      put_const,    //!< Store `consts[b]` into `x[a]`.
      put_list,     //!< Allocate `[H|T]` into `x[a]`, consuming `aux` inline `sub_*` descriptors.
      put_str,      //!< Allocate compound `consts[b]` into `x[a]`, consuming `aux` inline `sub_*` descriptors.
      push_cont,    //!< Save `a` permanent variables onto `env_stack_` and push continuation `b`.
      proceed,      //!< Return to `cur_cont_` (or report an answer when none).
      save_ite,     //!< Commit shallow choicepoint if active, then pack `(cut_barrier_ << 32) | height()` into `x[a]`.
      commit_ite,   //!< Cut to low 32 bits of `x[a]` and restore `cut_barrier_` from high 32 bits.
      jump,         //!< Unconditional jump to `b`.
      a_push_var,   //!< Push arithmetic value of `x[a]` onto `arith_vals_`.
      a_push_const, //!< Push integer constant `consts[b]` onto `arith_vals_`.
      a_op,         //!< Apply arithmetic op `aux` of arity `a` to top of `arith_vals_`.
      a_is,         //!< Pop value and bind/unify `x[a]` (`aux == 1` when `x[a]` is first occurrence).
      a_cmp,        //!< Pop two values and test comparison `aux`.
      // Inference-counting body instructions (`op >= tick` checks budget once at the top of the VM loop):
      tick,         //!< Charge one inference (conjunction, `true`, or start of general arithmetic).
      exec,         //!< Charge one inference and call predicate `b`.
      cut,          //!< Charge one inference and cut choicepoints (and shallow candidates) to `cut_barrier_`.
      push_alt,     //!< Charge one inference and push an alternative at `b` saving `a` vars (`aux`: local cut).
      fail,         //!< Charge one inference and backtrack.
      call_dyn,     //!< Charge one inference and run dynamic goal `x[a]` (`aux`: 0=var, 1=call/1, 2=preserve cut).
      builtin_op,   //!< Charge one inference and run built-in `aux` on `x[a]` (and `x[b]`).
      a_cmp_vars,   //!< Charge one inference and compare `x[a]` with `x[b]` under comparison `aux`.
      a_cmp_vimm,   //!< Charge one inference and compare `x[a]` with `consts[b]` under comparison `aux`.
      a_is_add_imm  //!< Charge one inference and compute `x[a] is x[b >> 16] + int16_t(b & 0xFFFF)` (`aux`: first).
    };

    //! \brief One 8-byte VM instruction.
    struct instr
    {
      opcode        op  {opcode::proceed};
      std::uint8_t  aux {0};
      std::uint16_t a   {0};
      std::uint32_t b   {0};
    };

    //! \brief Indexing key of one head argument of a clause.
    struct arg_key
    {
      //! \brief 0=var, 1=atom, 2=int, 3=str, 4=list, 5=guard var, 6=guard int, 7=guard atom, 8=guard atomic, 9=guard compound.
      std::uint8_t kind {0};
      word         key  {0}; //!< Atom word, raw int64 bits, or functor word.
    };

    //! \brief One open-addressing hash slot in a predicate's index.
    struct index_slot
    {
      word          key    {0};
      std::uint8_t  kind   {0}; //!< 0=empty, 1=atom, 2=int, 3=str.
      std::uint32_t offset {0};
      std::uint32_t count  {0};
    };

    //! \brief One compiled clause.
    struct compiled_clause
    {
      std::uint32_t        head_pc   {0};     //!< First instruction of head (`== head_end` if no head ops).
      std::uint32_t        body_pc   {no_id}; //!< First instruction of body, or `no_id` for a fact.
      std::uint32_t        head_end  {0};     //!< Exclusive end of head instructions.
      std::uint32_t        tail_pred {no_id}; //!< Predicate id when body (after optional neck cut) is solely `exec`.
      std::uint16_t        var_base  {0};
      std::uint16_t        num_vars  {0};
      std::uint8_t         neck_kind {0};     //!< 0=normal, 1=cut-fact (`H :- !.`), 2=neck-cut (`H :- !, B`).
      std::vector<arg_key> head_keys;
    };

    //! \brief One argument's hash + fast-path index inside a predicate.
    struct arg_index
    {
      std::uint32_t           arg             {0};
      std::uint32_t           list_offset     {0};
      std::uint32_t           list_count      {0};
      std::uint32_t           nil_offset      {0};
      std::uint32_t           nil_count       {0};
      std::uint32_t           atom_var_offset {0};
      std::uint32_t           atom_var_count  {0};
      std::uint32_t           int_var_offset  {0};
      std::uint32_t           int_var_count   {0};
      std::uint32_t           str_var_offset  {0};
      std::uint32_t           str_var_count   {0};
      std::vector<index_slot> table;
    };

    //! \brief A predicate and its primary + fallback argument indices.
    struct predicate
    {
      symbol_id                  name           {no_id};
      std::uint32_t              arity          {0};
      std::uint32_t              next_same_name {no_id};
      std::vector<std::uint32_t> clauses;
      std::vector<std::uint32_t> index_clauses;
      arg_index                  primary        {};
      std::vector<arg_index>     secondary;
      bool                       indexed        {false};
    };

    //! \brief Growable POD stack with O(1) inline `size()` and `shrink()`.
    template <typename T>
    struct fast_stack
    {
      std::vector<T> buf;
      std::uint32_t  len {0};
      std::uint32_t  cap {0};

      [[nodiscard]] constexpr std::uint32_t size() const noexcept
      {
        return len;
      }

      [[nodiscard]] constexpr bool          empty() const noexcept
      {
        return len == 0;
      }

      [[nodiscard]] constexpr T&            operator[](std::size_t i) noexcept
      {
        return buf[i];
      }

      [[nodiscard]] constexpr const T&      operator[](std::size_t i) const noexcept
      {
        return buf[i];
      }

      [[nodiscard]] constexpr T&            back() noexcept
      {
        return buf[len - 1U];
      }

      [[nodiscard]] constexpr const T&      back() const noexcept
      {
        return buf[len - 1U];
      }

      constexpr void                        pop_back() noexcept
      {
        --len;
      }

      constexpr void                        shrink(std::uint32_t n) noexcept
      {
        len = n;
      }

      constexpr void grow(std::uint32_t min_cap)
      {
        const std::uint32_t doubled {cap * 2U};
        const std::uint32_t next    {doubled > min_cap ? doubled : min_cap};
        buf.resize(next);
        cap = next;
      }

#if defined(__GNUC__) || defined(__clang__)
      [[gnu::always_inline]]
#endif
      inline constexpr void push_back(const T& v)
      {
        if (len == cap) {
          grow(len + 1U);
        }
        buf[len] = v;
        ++len;
      }
    };

    //! \brief Multiplicative mix for open-addressing index probes.
    [[nodiscard]] constexpr std::size_t mix_key(word         key,
                                                std::uint8_t kind) noexcept
    {
      word h {key ^ (static_cast<word>(kind) * 0x9E3779B97F4A7C15ULL)};
      h ^= h >> 30U;
      h *= 0xBF58476D1CE4E5B9ULL;
      h ^= h >> 27U;
      return static_cast<std::size_t>(h);
    }

    //! \brief Whether clause key `k` can match a non-var argument of category `cat` (`1=atom, 2=int, 3=str, 4=list`).
    [[nodiscard]] constexpr bool key_matches_fallback(arg_key      k,
                                                      std::uint8_t cat) noexcept
    {
      if (k.kind == 0) {
        return true;
      }
      if (cat == 1U) {
        return k.kind == 7U || k.kind == 8U;
      }
      if (cat == 2U) {
        return k.kind == 6U || k.kind == 8U;
      }
      return k.kind == 9U; // str or list
    }

    //! \brief Whether clause key `k` can match concrete key `(cat, key)`.
    [[nodiscard]] constexpr bool key_matches_concrete(arg_key      k,
                                                      std::uint8_t cat,
                                                      word         key) noexcept
    {
      return key_matches_fallback(k, cat) || (k.kind == cat && k.key == key);
    }

    //! \brief Populates `idx` for argument position `arg` of predicate `p`.
    constexpr void build_arg_index(predicate&                          p,
                                   arg_index&                          idx,
                                   std::uint32_t                       arg,
                                   const std::vector<compiled_clause>& all_clauses)
    {
      idx     = arg_index {};
      idx.arg = arg;

      auto emit_concrete = [&](std::uint8_t cat, word key, std::uint32_t& out_offset, std::uint32_t& out_count) {
                             out_offset = static_cast<std::uint32_t>(p.index_clauses.size());
                             for (const std::uint32_t cid : p.clauses) {
                               if (key_matches_concrete(all_clauses[cid].head_keys[arg], cat, key)) {
                                 p.index_clauses.push_back(cid);
                               }
                             }
                             out_count = static_cast<std::uint32_t>(p.index_clauses.size()) - out_offset;
                           };
      auto emit_fallback = [&](std::uint8_t cat, std::uint32_t& out_offset, std::uint32_t& out_count) {
                             out_offset = static_cast<std::uint32_t>(p.index_clauses.size());
                             for (const std::uint32_t cid : p.clauses) {
                               if (key_matches_fallback(all_clauses[cid].head_keys[arg], cat)) {
                                 p.index_clauses.push_back(cid);
                               }
                             }
                             out_count = static_cast<std::uint32_t>(p.index_clauses.size()) - out_offset;
                           };

      emit_fallback(1U, idx.atom_var_offset, idx.atom_var_count);
      emit_fallback(2U, idx.int_var_offset, idx.int_var_count);
      emit_fallback(3U, idx.str_var_offset, idx.str_var_count);
      emit_concrete(4U, 0, idx.list_offset, idx.list_count);
      emit_concrete(1U, word_nil, idx.nil_offset, idx.nil_count);

      // The distinct concrete keys in order of appearance, and the clauses of each, in order.
      logical::detail::id_table               filed;
      std::vector<arg_key>                    table_keys;
      std::vector<std::vector<std::uint32_t>> holders;
      for (const std::uint32_t cid : p.clauses) {
        const arg_key k {all_clauses[cid].head_keys[arg]};
        if (k.kind == 0 || k.kind >= 4U || (k.kind == 1U && k.key == word_nil)) {
          continue;
        }
        const std::uint64_t hash  {mix_key(k.key, k.kind)};
        std::uint32_t       group {filed.find(hash, [&](std::uint32_t g) { return table_keys[g].kind == k.kind && table_keys[g].key == k.key; })};
        if (group == logical::detail::no_id) {
          group = static_cast<std::uint32_t>(table_keys.size());
          filed.insert(hash, group);
          table_keys.push_back(k);
          holders.emplace_back();
        }
        holders[group].push_back(cid);
      }

      if (table_keys.empty()) {
        return;
      }
      std::size_t cap {4};
      while (cap < table_keys.size() * 2U) {
        cap *= 2U;
      }
      idx.table.assign(cap, index_slot {});
      const std::size_t mask                                           {cap - 1U};
      // A key's clauses are its own and those any key of its category matches, both in the program's order.
      const std::array<std::pair<std::uint32_t, std::uint32_t>, 3> any {{{idx.atom_var_offset, idx.atom_var_count},
        {idx.int_var_offset, idx.int_var_count},
        {idx.str_var_offset, idx.str_var_count}}};
      for (std::size_t g {0}; g < table_keys.size(); ++g) {
        const arg_key& k            {table_keys[g]};
        const auto     off          {static_cast<std::uint32_t>(p.index_clauses.size())};
        const auto [from, count]    {any[k.kind - 1U]};
        std::uint32_t  taken        {0};
        for (const std::uint32_t cid : holders[g]) {
          for (; taken < count && p.index_clauses[from + taken] < cid; ++taken) {
            const std::uint32_t before {p.index_clauses[from + taken]}; // read before the vector grows
            p.index_clauses.push_back(before);
          }
          p.index_clauses.push_back(cid);
        }
        for (; taken < count; ++taken) {
          const std::uint32_t after {p.index_clauses[from + taken]};
          p.index_clauses.push_back(after);
        }
        std::size_t slot {mix_key(k.key, k.kind) & mask};
        while (idx.table[slot].kind != 0) {
          slot = (slot + 1U) & mask;
        }
        idx.table[slot] = {.key = k.key, .kind = k.kind, .offset = off, .count = static_cast<std::uint32_t>(p.index_clauses.size()) - off};
      }
    }

    //! \brief Builds `p`'s primary (first discriminating argument) and fallback argument indices.
    constexpr void rebuild_predicate_index(predicate&                          p,
                                           const std::vector<compiled_clause>& all_clauses)
    {
      p.index_clauses = p.clauses;
      p.primary       = arg_index {};
      p.secondary.clear();
      p.indexed = false;
      if (p.arity == 0) {
        return;
      }

      const auto                 n_clauses     {static_cast<std::uint32_t>(p.clauses.size())};
      std::uint32_t              first_non_var {no_id};
      std::vector<std::uint32_t> split_args;
      std::vector<arg_key>       concrete_keys;

      for (std::uint32_t arg {0}; arg < p.arity; ++arg) {
        concrete_keys.clear();
        bool any_non_var {false};
        for (const std::uint32_t cid : p.clauses) {
          const arg_key k {all_clauses[cid].head_keys[arg]};
          if (k.kind == 0) {
            continue;
          }
          any_non_var = true;
          if (k.kind > 4U) {
            continue;
          }
          bool matched {false};
          for (const arg_key& ek : concrete_keys) {
            if (ek.kind == k.kind && ek.key == k.key) {
              matched = true;
              break;
            }
          }
          if (!matched && concrete_keys.size() < 2U) { // two settle it: neither's clauses match the other
            concrete_keys.push_back(k);
          }
        }
        if (!any_non_var) {
          continue;
        }
        if (first_non_var == no_id) {
          first_non_var = arg;
        }
        bool splits {false};
        for (const arg_key& ck : concrete_keys) {
          std::uint32_t cnt {0};
          for (const std::uint32_t cid : p.clauses) {
            if (key_matches_concrete(all_clauses[cid].head_keys[arg], ck.kind, ck.key)) {
              ++cnt;
            }
          }
          if (cnt < n_clauses) {
            splits = true;
            break;
          }
        }
        if (!splits) {
          for (std::uint8_t cat {1U}; cat <= 3U; ++cat) {
            std::uint32_t cnt {0};
            for (const std::uint32_t cid : p.clauses) {
              if (key_matches_fallback(all_clauses[cid].head_keys[arg], cat)) {
                ++cnt;
              }
            }
            if (cnt > 0 && cnt < n_clauses) {
              splits = true;
              break;
            }
          }
        }
        if (splits) {
          split_args.push_back(arg);
        }
      }

      if (first_non_var == no_id) {
        return;
      }
      const std::uint32_t primary_arg {split_args.empty() ? first_non_var : split_args[0]};
      build_arg_index(p, p.primary, primary_arg, all_clauses);
      p.indexed = true;
      for (const std::uint32_t arg : split_args) {
        if (arg != primary_arg) {
          arg_index alt {};
          build_arg_index(p, alt, arg, all_clauses);
          p.secondary.push_back(std::move(alt));
        }
      }
    }

    //! \brief Iterative groundness check using a persistent memo table indexed by `term_id`.
    constexpr bool check_ground(const term_store&          store,
                                term_id                    root,
                                std::vector<std::uint8_t>& cache)
    {
      if (cache.size() < store.size()) {
        cache.resize(store.size(), 0);
      }
      if (cache[root] != 0) {
        return cache[root] == 1;
      }
      struct item
      {
        term_id t;
        bool    expanded;
      };
      std::vector<item> stack {{root, false}};
      while (!stack.empty()) {
        const item it {stack.back()};
        stack.pop_back();
        if (cache[it.t] != 0) {
          continue;
        }
        const auto& c {term_access::cell(store, it.t)};
        if (c.kind == term_kind::variable) {
          cache[it.t] = 2;
          continue;
        }
        if (c.kind != term_kind::compound) {
          cache[it.t] = 1;
          continue;
        }
        if (it.expanded) {
          bool g {true};
          for (const term_id a : term_access::args(store, it.t)) {
            if (cache[a] != 1) {
              g = false;
              break;
            }
          }
          cache[it.t] = g ? std::uint8_t {1} : std::uint8_t {2};
          continue;
        }
        stack.push_back({it.t, true});
        for (const term_id a : term_access::args(store, it.t)) {
          if (cache[a] == 0) {
            stack.push_back({a, false});
          }
        }
      }
      return cache[root] == 1;
    }

    //! \brief Encodes a ground `term_id` iteratively into `const_heap`, returning its tagged `word`.
    [[nodiscard]] constexpr word encode_ground_term(const term_store&  store,
                                                    term_id            root,
                                                    std::vector<word>& const_heap)
    {
      struct item
      {
        term_id t;
        bool    expanded;
      };
      std::vector<item> stack {{root, false}};
      std::vector<word> results;
      while (!stack.empty()) {
        const item it {stack.back()};
        stack.pop_back();
        const auto& c {term_access::cell(store, it.t)};
        if (it.expanded) {
          const std::size_t n     {c.arity};
          const std::size_t first {results.size() - n};
          if (c.symbol == term_store::dot_symbol && n == 2) {
            const auto addr {static_cast<std::uint32_t>(const_heap.size())};
            const_heap.push_back(results[first]);
            const_heap.push_back(results[first + 1U]);
            results.resize(first);
            results.push_back(make_list(addr));
          }
          else {
            const auto addr {static_cast<std::uint32_t>(const_heap.size())};
            const_heap.push_back(make_functor(c.symbol, c.arity));
            for (std::size_t k {0}; k < n; ++k) {
              const_heap.push_back(results[first + k]);
            }
            results.resize(first);
            results.push_back(make_str(addr));
          }
          continue;
        }
        if (c.kind == term_kind::atom) {
          results.push_back(make_atom(c.symbol));
        }
        else if (c.kind == term_kind::integer) {
          if (fits_small_int(c.value)) {
            results.push_back(make_small_int(c.value));
          }
          else {
            const auto addr {static_cast<std::uint32_t>(const_heap.size())};
            const_heap.push_back(static_cast<word>(c.value));
            results.push_back(make_bigint_ref(addr));
          }
        }
        else {
          stack.push_back({it.t, true});
          const auto args {term_access::args(store, it.t)};
          for (std::size_t k {args.size()}; k > 0; --k) {
            stack.push_back({args[k - 1U], false});
          }
        }
      }
      return results.back();
    }

    //! \brief Computes the indexing key of one head argument term.
    [[nodiscard]] constexpr arg_key compute_arg_key(const term_store& store,
                                                    term_id           a) noexcept
    {
      const auto& c {term_access::cell(store, a)};
      switch (c.kind) {
        case term_kind::variable:
          return {.kind = 0, .key = 0};
        case term_kind::atom:
          return {.kind = 1, .key = make_atom(c.symbol)};
        case term_kind::integer:
          return {.kind = 2, .key = static_cast<word>(c.value)};
        default: // compound
          if (c.symbol == term_store::dot_symbol && c.arity == 2) {
            return {.kind = 4, .key = 0};
          }
          return {.kind = 3, .key = make_functor(c.symbol, c.arity)};
      }
    }

    //! \brief Looks up predicate `name/arity` in `predicates`, returning `no_id` if absent.
    [[nodiscard]] constexpr std::uint32_t find_predicate(const std::vector<predicate>&     predicates,
                                                         const std::vector<std::uint32_t>& first_by_name,
                                                         symbol_id                         name,
                                                         std::uint32_t                     arity) noexcept
    {
      std::uint32_t p {name < first_by_name.size() ? first_by_name[name] : no_id};
      while (p != no_id && predicates[p].arity != arity) {
        p = predicates[p].next_same_name;
      }
      return p;
    }

    //! \brief Finds or inserts predicate `name/arity` in `predicates`.
    constexpr std::uint32_t find_or_add_predicate(std::vector<predicate>&     predicates,
                                                  std::vector<std::uint32_t>& first_by_name,
                                                  symbol_id                   name,
                                                  std::uint32_t               arity)
    {
      const std::uint32_t found {find_predicate(predicates, first_by_name, name, arity)};
      if (found != no_id) {
        return found;
      }
      if (first_by_name.size() <= name) {
        first_by_name.resize(static_cast<std::size_t>(name) + 1U, no_id);
      }
      predicate p;
      p.name              = name;
      p.arity             = arity;
      p.next_same_name    = first_by_name[name];
      first_by_name[name] = static_cast<std::uint32_t>(predicates.size());
      predicates.push_back(std::move(p));
      return static_cast<std::uint32_t>(predicates.size() - 1U);
    }

    //! \brief Iterative compiler from a `term_store` clause or query into flat VM bytecode.
    struct clause_compiler
    {
      constexpr clause_compiler(const term_store&                 st,
                                const std::vector<predicate>&     preds,
                                const std::vector<std::uint32_t>& first_map,
                                std::vector<predicate>*           mut_preds,
                                std::vector<std::uint32_t>*       mut_first_map,
                                std::vector<instr>&               out_code,
                                std::vector<word>&                out_consts,
                                std::vector<word>&                out_const_heap,
                                std::vector<std::uint8_t>&        gcache,
                                std::vector<std::uint32_t>&       vmap) noexcept
        : store {st},
          predicates {preds},
          first_by_name {first_map},
          mut_predicates {mut_preds},
          mut_first {mut_first_map},
          code {out_code},
          consts {out_consts},
          const_heap {out_const_heap},
          ground_cache {gcache},
          var_map {vmap}
      {}

      const term_store&                 store;
      const std::vector<predicate>&     predicates;
      const std::vector<std::uint32_t>& first_by_name;
      std::vector<predicate>*           mut_predicates;
      std::vector<std::uint32_t>*       mut_first;
      std::vector<instr>&               code;
      std::vector<word>&                consts;
      std::vector<word>&                const_heap;
      std::vector<std::uint8_t>&        ground_cache;
      std::vector<std::uint32_t>&       var_map;

      std::vector<term_id>       touched_vars;
      std::vector<std::uint32_t> occ;
      std::vector<std::uint32_t> rem_occ;
      std::vector<std::uint16_t> slot_of;
      std::vector<std::uint8_t>  seen;
      std::vector<std::uint16_t> free_temps;
      std::uint16_t              next_temp {0};
      std::uint16_t              var_base  {0};
      std::vector<std::uint16_t> ite_slots;
      std::size_t                next_ite  {0};
      std::vector<std::uint16_t> save_inside;
      std::vector<std::uint16_t> save_after;

      constexpr std::uint32_t lookup_pred(symbol_id     sym,
                                          std::uint32_t arity)
      {
        if (mut_predicates != nullptr) {
          return find_or_add_predicate(*mut_predicates, *mut_first, sym, arity);
        }
        return find_predicate(predicates, first_by_name, sym, arity);
      }

      constexpr std::uint32_t intern_const(word w)
      {
        const auto id {static_cast<std::uint32_t>(consts.size())};
        consts.push_back(w);
        return id;
      }

      constexpr std::uint32_t intern_ground(term_id t)
      {
        return intern_const(encode_ground_term(store, t, const_heap));
      }

      constexpr std::uint32_t intern_functor(symbol_id     sym,
                                             std::uint32_t arity)
      {
        return intern_const(make_functor(sym, arity));
      }

      constexpr std::uint32_t emit(opcode        op,
                                   std::uint8_t  aux = 0,
                                   std::uint16_t a   = 0,
                                   std::uint32_t b   = 0)
      {
        const auto pc {static_cast<std::uint32_t>(code.size())};
        code.push_back({.op = op, .aux = aux, .a = a, .b = b});
        return pc;
      }

      constexpr std::uint16_t alloc_temp()
      {
        if (!free_temps.empty()) {
          const std::uint16_t t {free_temps.back()};
          free_temps.pop_back();
          return t;
        }
        return next_temp++;
      }

      constexpr void free_temp(std::uint16_t t)
      {
        free_temps.push_back(t);
      }

      constexpr bool is_ground(term_id t)
      {
        return check_ground(store, t, ground_cache);
      }

      constexpr std::uint32_t var_index(term_id v)
      {
        if (var_map[v] == no_id) {
          const auto idx {static_cast<std::uint32_t>(touched_vars.size())};
          var_map[v] = idx;
          touched_vars.push_back(v);
          occ.push_back(0);
        }
        return var_map[v];
      }

      constexpr void count_vars(term_id root)
      {
        std::vector<term_id> stack {root};
        while (!stack.empty()) {
          const term_id t {stack.back()};
          stack.pop_back();
          const auto& c   {term_access::cell(store, t)};
          if (c.kind == term_kind::variable) {
            ++occ[var_index(t)];
            continue;
          }
          for (const term_id a : term_access::args(store, t)) {
            stack.push_back(a);
          }
        }
      }

      constexpr void mark_vars_in(term_id                     root,
                                  std::vector<std::uint32_t>& counts) const
      {
        std::vector<term_id> stack {root};
        while (!stack.empty()) {
          const term_id t {stack.back()};
          stack.pop_back();
          const auto& c   {term_access::cell(store, t)};
          if (c.kind == term_kind::variable) {
            ++counts[var_map[t]];
            continue;
          }
          for (const term_id a : term_access::args(store, t)) {
            stack.push_back(a);
          }
        }
      }

      //! \brief Iterative head-pattern compilation (emits only head ops + inline `sub_*` descriptors).
      constexpr void compile_head(term_id head)
      {
        const auto args {term_access::args(store, head)};
        struct task
        {
          term_id       t;
          std::uint16_t slot;
          bool          is_temp;
        };
        std::vector<task> queue;
        queue.reserve(args.size());
        for (std::size_t i {0}; i < args.size(); ++i) {
          queue.push_back({args[i], static_cast<std::uint16_t>(i), false});
        }
        std::size_t cursor {0};
        while (cursor < queue.size()) {
          const task  it {queue[cursor++]};
          const auto& c  {term_access::cell(store, it.t)};
          if (c.kind == term_kind::variable) {
            const std::uint32_t vi {var_map[it.t]};
            --rem_occ[vi];
            if (occ[vi] > 1) {
              if (seen[vi] == 0) {
                seen[vi] = 1;
                if (slot_of[vi] != it.slot) {
                  emit(opcode::move, 0, slot_of[vi], it.slot);
                }
              }
              else {
                emit(opcode::unify_vars, 0, it.slot, slot_of[vi]);
              }
            }
            continue;
          }
          if (is_ground(it.t)) {
            emit(opcode::get_const, 0, it.slot, intern_ground(it.t));
            continue;
          }
          if (c.symbol == term_store::dot_symbol && c.arity == 2) {
            emit(opcode::get_list, 0, it.slot);
          }
          else {
            emit(opcode::get_str, 0, it.slot, intern_functor(c.symbol, c.arity));
          }
          if (it.is_temp) {
            free_temp(it.slot);
          }
          for (const term_id a : term_access::args(store, it.t)) {
            const auto& ac {term_access::cell(store, a)};
            if (ac.kind == term_kind::variable) {
              const std::uint32_t vi {var_map[a]};
              --rem_occ[vi];
              if (occ[vi] == 1) {
                emit(opcode::sub_void);
              }
              else if (seen[vi] == 0) {
                seen[vi] = 1;
                emit(opcode::sub_var, 0, slot_of[vi]);
              }
              else {
                emit(opcode::sub_val, 0, slot_of[vi]);
              }
              continue;
            }
            if (is_ground(a)) {
              emit(opcode::sub_const, 0, 0, intern_ground(a));
              continue;
            }
            const std::uint16_t tmp {alloc_temp()};
            emit(opcode::sub_var, 0, tmp);
            queue.push_back({a, tmp, true});
          }
        }
      }

      //! \brief Iterative body-term construction into `dst` (returns the slot holding the term, or `dst`).
      constexpr std::uint16_t compile_put(term_id       root,
                                          std::uint16_t dst,
                                          bool          allow_direct_slot)
      {
        const auto& rc {term_access::cell(store, root)};
        if (rc.kind == term_kind::variable) {
          const std::uint32_t vi {var_map[root]};
          --rem_occ[vi];
          if (occ[vi] == 1) {
            emit(opcode::put_var, 0, dst, dst);
            return dst;
          }
          const std::uint16_t vs {slot_of[vi]};
          if (seen[vi] == 0) {
            seen[vi] = 1;
            const std::uint16_t dst2 {allow_direct_slot ? vs : dst};
            emit(opcode::put_var, 0, vs, dst2);
            return dst2;
          }
          if (allow_direct_slot) {
            return vs;
          }
          if (dst != vs) {
            emit(opcode::move, 0, dst, vs);
          }
          return dst;
        }
        if (is_ground(root)) {
          emit(opcode::put_const, 0, dst, intern_ground(root));
          return dst;
        }

        struct item
        {
          term_id       t;
          std::uint16_t target;
          bool          expanded;
          std::size_t   child_base;
        };
        std::vector<std::uint16_t> child_slots;
        std::vector<item>          stack {{root, dst, false, 0}};
        while (!stack.empty()) {
          const item  it  {stack.back()};
          stack.pop_back();
          const auto& c   {term_access::cell(store, it.t)};
          const auto  sub {term_access::args(store, it.t)};
          if (!it.expanded) {
            const std::size_t base {child_slots.size()};
            child_slots.resize(base + sub.size(), 0);
            stack.push_back({it.t, it.target, true, base});
            for (std::size_t k {sub.size()}; k > 0; --k) {
              const term_id a {sub[k - 1U]};
              if (term_access::cell(store, a).kind == term_kind::compound && !is_ground(a)) {
                const std::uint16_t tmp {alloc_temp()};
                child_slots[base + k - 1U] = tmp;
                stack.push_back({a, tmp, false, 0});
              }
            }
            continue;
          }
          if (c.symbol == term_store::dot_symbol && c.arity == 2) {
            emit(opcode::put_list, 0, it.target);
          }
          else {
            emit(opcode::put_str, 0, it.target, intern_functor(c.symbol, c.arity));
          }
          for (std::size_t k {0}; k < sub.size(); ++k) {
            const term_id a  {sub[k]};
            const auto&   ac {term_access::cell(store, a)};
            if (ac.kind == term_kind::variable) {
              const std::uint32_t vi {var_map[a]};
              --rem_occ[vi];
              if (occ[vi] == 1) {
                emit(opcode::sub_void);
              }
              else if (seen[vi] == 0) {
                seen[vi] = 1;
                emit(opcode::sub_var, 0, slot_of[vi]);
              }
              else {
                emit(opcode::sub_val, 0, slot_of[vi]);
              }
              continue;
            }
            if (is_ground(a)) {
              emit(opcode::sub_const, 0, 0, intern_ground(a));
              continue;
            }
            const std::uint16_t cs {child_slots[it.child_base + k]};
            emit(opcode::sub_val, 0, cs);
            free_temp(cs);
          }
          child_slots.resize(it.child_base);
        }
        return dst;
      }

      //! \brief Iterative arithmetic expression compilation onto `arith_vals_`.
      constexpr void compile_arith(term_id root)
      {
        struct item
        {
          term_id      t;
          arith        op;
          std::uint8_t arity;
        };
        std::vector<item> stack {{root, arith::none, 0}};
        while (!stack.empty()) {
          const item it {stack.back()};
          stack.pop_back();
          if (it.op != arith::none) {
            emit(opcode::a_op, static_cast<std::uint8_t>(it.op), it.arity);
            continue;
          }
          const auto& c {term_access::cell(store, it.t)};
          if (c.kind == term_kind::integer) {
            emit(opcode::a_push_const, 0, 0, intern_ground(it.t));
            continue;
          }
          if (c.kind == term_kind::variable) {
            const std::uint32_t vi {var_map[it.t]};
            --rem_occ[vi];
            if (occ[vi] == 1) {
              const std::uint16_t tmp {alloc_temp()};
              emit(opcode::put_var, 0, tmp, tmp);
              emit(opcode::a_push_var, 0, tmp);
              free_temp(tmp);
            }
            else {
              if (seen[vi] == 0) {
                seen[vi] = 1;
                emit(opcode::put_var, 0, slot_of[vi], slot_of[vi]);
              }
              emit(opcode::a_push_var, 0, slot_of[vi]);
            }
            continue;
          }
          if (c.kind == term_kind::compound) {
            const arith op {arith_function(c.symbol, c.arity)};
            if (op != arith::none) {
              stack.push_back({it.t, op, static_cast<std::uint8_t>(c.arity)});
              const auto args {term_access::args(store, it.t)};
              for (std::size_t k {args.size()}; k > 0; --k) {
                stack.push_back({args[k - 1U], arith::none, 0});
              }
              continue;
            }
          }
          const std::uint16_t tmp {alloc_temp()};
          const std::uint16_t s   {compile_put(it.t, tmp, true)};
          emit(opcode::a_push_var, 0, s);
          free_temp(tmp);
        }
      }

      //! \brief Pre-initialises variables shared across branch `left` / `right` or live after the branch.
      constexpr void preinit_branch_vars(term_id left,
                                         term_id right)
      {
        const std::size_t nv {touched_vars.size()};
        if (nv == 0) {
          return;
        }
        std::vector<std::uint32_t> occ_l(nv, 0);
        std::vector<std::uint32_t> occ_r(nv, 0);
        mark_vars_in(left, occ_l);
        if (right != no_id) {
          mark_vars_in(right, occ_r);
        }
        for (std::size_t vi {0}; vi < nv; ++vi) {
          if (occ[vi] <= 1 || seen[vi] != 0) {
            continue;
          }
          const std::uint32_t both {occ_l[vi] + occ_r[vi]};
          if ((occ_l[vi] > 0 && occ_r[vi] > 0) || (both > 0 && both < rem_occ[vi])) {
            seen[vi] = 1;
            emit(opcode::put_var, 0, slot_of[vi], slot_of[vi]);
          }
        }
      }

      //! \brief Compiles a clause or query body iteratively.
      constexpr void compile_body(term_id body)
      {
        enum class tk : std::uint8_t
        {
          goal, patch_jump, disj_right, ite_then, ite_else, not_after, restore_seen
        };
        struct task
        {
          tk            kind     {tk::goal};
          term_id       g        {no_id};
          term_id       g2       {no_id};
          bool          is_tail  {false};
          bool          in_br    {false};
          std::uint32_t conj_idx {0};
          std::uint32_t pc1      {0};
          std::uint16_t slot     {0};
        };

        std::vector<task>                      stack;
        std::vector<std::vector<std::uint8_t>> saved_seen;
        stack.push_back({.kind = tk::goal, .g = body, .is_tail = true, .in_br = false, .conj_idx = 0});
        std::uint32_t cur_conj {0};

        while (!stack.empty()) {
          const task it {stack.back()};
          stack.pop_back();

          if (it.kind == tk::patch_jump) {
            code[it.pc1].b = static_cast<std::uint32_t>(code.size());
            continue;
          }
          if (it.kind == tk::restore_seen) {
            seen = std::move(saved_seen.back());
            saved_seen.pop_back();
            continue;
          }
          if (it.kind == tk::disj_right) {
            if (!it.is_tail) {
              const std::uint32_t jpc {emit(opcode::jump, 0, 0, 0)};
              stack.push_back({.kind = tk::patch_jump, .pc1 = jpc});
            }
            stack.push_back({.kind     = tk::restore_seen});
            code[it.pc1].b             = static_cast<std::uint32_t>(code.size());
            seen                       = saved_seen.back();
            stack.push_back({.kind     = tk::goal,
                             .g        = it.g,
                             .is_tail  = it.is_tail,
                             .in_br    = true,
                             .conj_idx = it.conj_idx});
            continue;
          }
          if (it.kind == tk::ite_then) {
            emit(opcode::commit_ite, 0, it.slot);
            stack.push_back({.kind     = tk::ite_else,
                             .g        = it.g2,
                             .is_tail  = it.is_tail,
                             .in_br    = true,
                             .conj_idx = it.conj_idx,
                             .pc1      = it.pc1});
            stack.push_back({.kind     = tk::goal,
                             .g        = it.g,
                             .is_tail  = it.is_tail,
                             .in_br    = true,
                             .conj_idx = it.conj_idx});
            continue;
          }
          if (it.kind == tk::ite_else) {
            if (!it.is_tail) {
              const std::uint32_t jpc {emit(opcode::jump, 0, 0, 0)};
              stack.push_back({.kind = tk::patch_jump, .pc1 = jpc});
            }
            stack.push_back({.kind = tk::restore_seen});
            code[it.pc1].b         = static_cast<std::uint32_t>(code.size());
            seen                   = saved_seen.back();
            if (it.g != no_id) {
              stack.push_back({.kind     = tk::goal,
                               .g        = it.g,
                               .is_tail  = it.is_tail,
                               .in_br    = true,
                               .conj_idx = it.conj_idx});
            }
            else {
              emit(opcode::fail);
            }
            continue;
          }
          if (it.kind == tk::not_after) {
            emit(opcode::commit_ite, 0, it.slot);
            emit(opcode::fail);
            code[it.pc1].b = static_cast<std::uint32_t>(code.size());
            seen           = std::move(saved_seen.back());
            saved_seen.pop_back();
            if (it.is_tail) {
              emit(opcode::proceed);
            }
            continue;
          }

          const term_id g {it.g};
          const auto&   c {term_access::cell(store, g)};

          if (c.kind == term_kind::compound && builtin_role(c.symbol, c.arity) == builtin::conjunction) {
            emit(opcode::tick, 1);
            const auto args {term_access::args(store, g)};
            stack.push_back({.kind     = tk::goal,
                             .g        = args[1],
                             .is_tail  = it.is_tail,
                             .in_br    = it.in_br,
                             .conj_idx = it.conj_idx});
            stack.push_back({.kind     = tk::goal,
                             .g        = args[0],
                             .is_tail  = false,
                             .in_br    = it.in_br,
                             .conj_idx = it.conj_idx});
            continue;
          }

          const std::uint32_t cj        {it.in_br ? it.conj_idx : cur_conj++};
          const std::uint16_t nsave_in  {cj < save_inside.size() ? save_inside[cj] : std::uint16_t {0}};
          std::uint16_t       nsave_aft {nsave_in};
          if (!it.in_br) {
            nsave_aft = cj < save_after.size() ? save_after[cj] : std::uint16_t {0};
          }

          if (c.kind == term_kind::variable || c.kind == term_kind::integer) {
            (void)compile_put(g, 0, false);
            if (!it.is_tail) {
              emit(opcode::push_cont, 0, nsave_aft, static_cast<std::uint32_t>(code.size()) + 2U);
            }
            emit(opcode::call_dyn, 0, 0);
            continue;
          }

          const auto    args {term_access::args(store, g)};
          const builtin role {builtin_role(c.symbol, c.arity)};

          if (role == builtin::none) {
            const std::uint32_t pid {lookup_pred(c.symbol, c.arity)};
            if (pid == no_id) {
              (void)compile_put(g, 0, false);
              if (!it.is_tail) {
                emit(opcode::push_cont, 0, nsave_aft, static_cast<std::uint32_t>(code.size()) + 2U);
              }
              emit(opcode::call_dyn, 2, 0);
              continue;
            }
            for (std::size_t k {0}; k < args.size(); ++k) {
              (void)compile_put(args[k], static_cast<std::uint16_t>(k), false);
            }
            if (!it.is_tail) {
              emit(opcode::push_cont, 0, nsave_aft, static_cast<std::uint32_t>(code.size()) + 2U);
            }
            emit(opcode::exec, 0, 0, pid);
            continue;
          }

          switch (role) {
            case builtin::disjunction: {
                const auto& lc {term_access::cell(store, args[0])};
                if (lc.kind == term_kind::variable) {
                  (void)compile_put(g, 0, false);
                  if (!it.is_tail) {
                    emit(opcode::push_cont, 0, nsave_aft, static_cast<std::uint32_t>(code.size()) + 2U);
                  }
                  emit(opcode::call_dyn, 2, 0);
                  break;
                }
                if (lc.kind == term_kind::compound && builtin_role(lc.symbol, lc.arity) == builtin::if_then) {
                  const auto          la    {term_access::args(store, args[0])};
                  const std::uint16_t islot {ite_slots[next_ite++]};
                  preinit_branch_vars(args[0], args[1]);
                  emit(opcode::save_ite, 0, islot);
                  const std::uint32_t alt_pc {emit(opcode::push_alt, 1, nsave_in, 0)};
                  saved_seen.push_back(seen);
                  stack.push_back({.kind     = tk::ite_then,
                                   .g        = la[1],
                                   .g2       = args[1],
                                   .is_tail  = it.is_tail,
                                   .in_br    = true,
                                   .conj_idx = cj,
                                   .pc1      = alt_pc,
                                   .slot     = islot});
                  stack.push_back({.kind     = tk::goal,
                                   .g        = la[0],
                                   .is_tail  = false,
                                   .in_br    = true,
                                   .conj_idx = cj});
                  break;
                }
                preinit_branch_vars(args[0], args[1]);
                const std::uint32_t alt_pc {emit(opcode::push_alt, 0, nsave_in, 0)};
                saved_seen.push_back(seen);
                stack.push_back({.kind     = tk::disj_right,
                                 .g        = args[1],
                                 .is_tail  = it.is_tail,
                                 .in_br    = true,
                                 .conj_idx = cj,
                                 .pc1      = alt_pc});
                stack.push_back({.kind     = tk::goal,
                                 .g        = args[0],
                                 .is_tail  = it.is_tail,
                                 .in_br    = true,
                                 .conj_idx = cj});
                break;
              }
            case builtin::if_then: {
                const std::uint16_t islot {ite_slots[next_ite++]};
                preinit_branch_vars(g, no_id);
                emit(opcode::save_ite, 0, islot);
                const std::uint32_t alt_pc {emit(opcode::push_alt, 1, nsave_in, 0)};
                saved_seen.push_back(seen);
                stack.push_back({.kind     = tk::ite_then,
                                 .g        = args[1],
                                 .g2       = no_id,
                                 .is_tail  = it.is_tail,
                                 .in_br    = true,
                                 .conj_idx = cj,
                                 .pc1      = alt_pc,
                                 .slot     = islot});
                stack.push_back({.kind     = tk::goal,
                                 .g        = args[0],
                                 .is_tail  = false,
                                 .in_br    = true,
                                 .conj_idx = cj});
                break;
              }
            case builtin::negation: {
                const std::uint16_t islot {ite_slots[next_ite++]};
                preinit_branch_vars(args[0], no_id);
                emit(opcode::save_ite, 0, islot);
                const std::uint32_t alt_pc {emit(opcode::push_alt, 1, nsave_in, 0)};
                saved_seen.push_back(seen);
                stack.push_back({.kind     = tk::not_after,
                                 .is_tail  = it.is_tail,
                                 .in_br    = true,
                                 .conj_idx = cj,
                                 .pc1      = alt_pc,
                                 .slot     = islot});
                stack.push_back({.kind     = tk::goal,
                                 .g        = args[0],
                                 .is_tail  = false,
                                 .in_br    = true,
                                 .conj_idx = cj});
                break;
              }
            case builtin::cut:
              emit(opcode::cut);
              if (it.is_tail) {
                emit(opcode::proceed);
              }
              break;
            case builtin::succeed:
              emit(opcode::tick, 1);
              if (it.is_tail) {
                emit(opcode::proceed);
              }
              break;
            case builtin::fail:
              emit(opcode::fail);
              break;
            case builtin::call: {
                (void)compile_put(args[0], 0, false);
                if (!it.is_tail) {
                  emit(opcode::push_cont, 0, nsave_aft, static_cast<std::uint32_t>(code.size()) + 2U);
                }
                emit(opcode::call_dyn, 1, 0);
                break;
              }
            case builtin::is: {
                // Fast single-instruction path for `Dst is Src + Imm16` / `Dst is Src - Imm16`.
                const auto& rc {term_access::cell(store, args[1])};
                const auto& lc {term_access::cell(store, args[0])};
                if (rc.kind == term_kind::compound && rc.arity == 2
                    && (arith_function(rc.symbol, 2) == arith::add || arith_function(rc.symbol, 2) == arith::subtract)
                    && lc.kind == term_kind::variable) {
                  const auto  rargs {term_access::args(store, args[1])};
                  const auto& a0    {term_access::cell(store, rargs[0])};
                  const auto& a1    {term_access::cell(store, rargs[1])};
                  if (a0.kind == term_kind::variable && a1.kind == term_kind::integer
                      && a1.value >= -32767 && a1.value <= 32767) {
                    const std::uint32_t svi {var_map[rargs[0]]};
                    if (occ[svi] > 1 && seen[svi] != 0) {
                      const std::int16_t imm {static_cast<std::int16_t>(
                                                arith_function(rc.symbol, 2) == arith::add ? a1.value : -a1.value)};
                      --rem_occ[svi];
                      const std::uint32_t lvi {var_map[args[0]]};
                      --rem_occ[lvi];
                      std::uint16_t dslot     {0};
                      std::uint8_t  first     {0};
                      if (occ[lvi] == 1) {
                        dslot = alloc_temp();
                        first = 1;
                        free_temp(dslot);
                      }
                      else if (seen[lvi] == 0) {
                        seen[lvi] = 1;
                        dslot     = slot_of[lvi];
                        first     = 1;
                      }
                      else {
                        dslot = slot_of[lvi];
                      }
                      const std::uint32_t packed {
                        (static_cast<std::uint32_t>(slot_of[svi]) << 16U)
                        | static_cast<std::uint32_t>(static_cast<std::uint16_t>(imm))};
                      emit(opcode::a_is_add_imm, first, dslot, packed);
                      if (it.is_tail) {
                        emit(opcode::proceed);
                      }
                      break;
                    }
                  }
                }
                emit(opcode::tick, 1);
                compile_arith(args[1]);
                if (lc.kind == term_kind::variable) {
                  const std::uint32_t vi {var_map[args[0]]};
                  --rem_occ[vi];
                  if (occ[vi] == 1) {
                    const std::uint16_t tmp {alloc_temp()};
                    emit(opcode::a_is, 1, tmp);
                    free_temp(tmp);
                  }
                  else if (seen[vi] == 0) {
                    seen[vi] = 1;
                    emit(opcode::a_is, 1, slot_of[vi]);
                  }
                  else {
                    emit(opcode::a_is, 0, slot_of[vi]);
                  }
                }
                else {
                  const std::uint16_t tmp {alloc_temp()};
                  const std::uint16_t ls  {compile_put(args[0], tmp, true)};
                  emit(opcode::a_is, 0, ls);
                  free_temp(tmp);
                }
                if (it.is_tail) {
                  emit(opcode::proceed);
                }
                break;
              }
            case builtin::less:
            case builtin::greater:
            case builtin::less_equal:
            case builtin::greater_equal:
            case builtin::equal:
            case builtin::not_equal: {
                const auto& c0 {term_access::cell(store, args[0])};
                const auto& c1 {term_access::cell(store, args[1])};
                if (c0.kind == term_kind::variable && c1.kind == term_kind::variable) {
                  const std::uint32_t v0 {var_map[args[0]]};
                  const std::uint32_t v1 {var_map[args[1]]};
                  if (occ[v0] > 1 && seen[v0] != 0 && occ[v1] > 1 && seen[v1] != 0) {
                    --rem_occ[v0];
                    --rem_occ[v1];
                    emit(opcode::a_cmp_vars, static_cast<std::uint8_t>(role), slot_of[v0], slot_of[v1]);
                    if (it.is_tail) {
                      emit(opcode::proceed);
                    }
                    break;
                  }
                }
                if (c0.kind == term_kind::variable && c1.kind == term_kind::integer) {
                  const std::uint32_t v0 {var_map[args[0]]};
                  if (occ[v0] > 1 && seen[v0] != 0) {
                    --rem_occ[v0];
                    emit(opcode::a_cmp_vimm, static_cast<std::uint8_t>(role), slot_of[v0], intern_ground(args[1]));
                    if (it.is_tail) {
                      emit(opcode::proceed);
                    }
                    break;
                  }
                }
                emit(opcode::tick, 1);
                compile_arith(args[0]);
                compile_arith(args[1]);
                emit(opcode::a_cmp, static_cast<std::uint8_t>(role));
                if (it.is_tail) {
                  emit(opcode::proceed);
                }
                break;
              }
            case builtin::unify:
            case builtin::not_unify:
            case builtin::identical:
            case builtin::not_identical: {
                const std::uint16_t t0 {alloc_temp()};
                const std::uint16_t t1 {alloc_temp()};
                const std::uint16_t s0 {compile_put(args[0], t0, true)};
                const std::uint16_t s1 {compile_put(args[1], t1, true)};
                emit(opcode::builtin_op, static_cast<std::uint8_t>(role), s0, s1);
                free_temp(t1);
                free_temp(t0);
                if (it.is_tail) {
                  emit(opcode::proceed);
                }
                break;
              }
            default: { // unary type tests
                const std::uint16_t t0 {alloc_temp()};
                const std::uint16_t s0 {compile_put(args[0], t0, true)};
                emit(opcode::builtin_op, static_cast<std::uint8_t>(role), s0, 0);
                free_temp(t0);
                if (it.is_tail) {
                  emit(opcode::proceed);
                }
                break;
              }
          }
        }
      }

      //! \brief Compiles `head` (or `no_id` for a query) and `body` (or `no_id` for a fact).
      constexpr compiled_clause run(term_id                     head,
                                    term_id                     body,
                                    const std::vector<term_id>& preinit_vars)
      {
        if (var_map.size() < store.size()) {
          var_map.resize(store.size(), no_id);
        }
        const auto entry_pc {static_cast<std::uint32_t>(code.size())};

        for (const term_id v : preinit_vars) {
          occ[var_index(v)] += 2U;
        }
        if (head != no_id) {
          count_vars(head);
        }
        if (body != no_id) {
          count_vars(body);
        }
        rem_occ = occ;
        const std::size_t nv {touched_vars.size()};

        std::vector<term_id> conjuncts;
        if (body != no_id) {
          std::vector<term_id> work {body};
          while (!work.empty()) {
            const term_id g {work.back()};
            work.pop_back();
            const auto& c   {term_access::cell(store, g)};
            if (c.kind == term_kind::compound && builtin_role(c.symbol, c.arity) == builtin::conjunction) {
              const auto args {term_access::args(store, g)};
              work.push_back(args[1]);
              work.push_back(args[0]);
            }
            else {
              conjuncts.push_back(g);
            }
          }
        }

        const std::uint32_t        head_arity {head != no_id ? term_access::cell(store, head).arity : std::uint32_t {0}};
        std::uint32_t              max_arity  {head_arity};
        std::vector<std::uint32_t> ite_conj_idx;
        std::vector<bool>          is_branch(conjuncts.size(), false);
        std::vector<bool>          has_save(conjuncts.size(), false);
        bool                       any_save {false};

        for (std::size_t j {0}; j < conjuncts.size(); ++j) {
          std::vector<term_id> walk {conjuncts[j]};
          while (!walk.empty()) {
            const term_id g {walk.back()};
            walk.pop_back();
            const auto& c   {term_access::cell(store, g)};
            if (c.kind == term_kind::variable || c.kind == term_kind::integer) {
              max_arity = max_arity < 1U ? 1U : max_arity;
              if (j + 1U < conjuncts.size()) {
                has_save[j] = true;
                any_save    = true;
              }
              continue;
            }
            const builtin r {builtin_role(c.symbol, c.arity)};
            if (r == builtin::none) {
              max_arity = std::max(max_arity, c.arity);
              if (lookup_pred(c.symbol, c.arity) == no_id && max_arity < 1U) {
                max_arity = 1U;
              }
              if (j + 1U < conjuncts.size()) {
                has_save[j] = true;
                any_save    = true;
              }
              continue;
            }
            const auto args {term_access::args(store, g)};
            if (r == builtin::conjunction) {
              walk.push_back(args[1]);
              walk.push_back(args[0]);
            }
            else if (r == builtin::disjunction) {
              is_branch[j] = true;
              has_save[j]  = true;
              any_save     = true;
              const auto& lc {term_access::cell(store, args[0])};
              if (lc.kind == term_kind::variable) {
                max_arity = max_arity < 1U ? 1U : max_arity;
              }
              else if (lc.kind == term_kind::compound && builtin_role(lc.symbol, lc.arity) == builtin::if_then) {
                ite_conj_idx.push_back(static_cast<std::uint32_t>(j));
                const auto la {term_access::args(store, args[0])};
                walk.push_back(args[1]);
                walk.push_back(la[1]);
                walk.push_back(la[0]);
              }
              else {
                walk.push_back(args[1]);
                walk.push_back(args[0]);
              }
            }
            else if (r == builtin::if_then) {
              is_branch[j] = true;
              has_save[j]  = true;
              any_save     = true;
              ite_conj_idx.push_back(static_cast<std::uint32_t>(j));
              walk.push_back(args[1]);
              walk.push_back(args[0]);
            }
            else if (r == builtin::negation) {
              is_branch[j] = true;
              has_save[j]  = true;
              any_save     = true;
              ite_conj_idx.push_back(static_cast<std::uint32_t>(j));
              walk.push_back(args[0]);
            }
            else if (r == builtin::call) {
              max_arity = max_arity < 1U ? 1U : max_arity;
              if (j + 1U < conjuncts.size()) {
                has_save[j] = true;
                any_save    = true;
              }
            }
          }
        }

        var_base = static_cast<std::uint16_t>(max_arity);
        slot_of.assign(nv, 0);
        seen.assign(nv, 0);
        ite_slots.assign(ite_conj_idx.size(), 0);

        if (!any_save) {
          std::vector<bool> assigned(nv, false);

          if (head != no_id && head_arity > 0) {
            term_id tail_call {no_id};
            if (!conjuncts.empty()) {
              const term_id last_g {conjuncts.back()};
              const auto&   lc     {term_access::cell(store, last_g)};
              if ((lc.kind == term_kind::atom || lc.kind == term_kind::compound)
                  && builtin_role(lc.symbol, lc.arity) == builtin::none) {
                tail_call = last_g;
              }
            }
            const auto hargs {term_access::args(store, head)};
            // Compute first head-arg index where each variable occurs.
            std::vector<std::uint32_t> first_harg(nv, no_id);
            std::vector<std::uint32_t> tmp_c(nv, 0);
            for (std::uint32_t r {0}; r < head_arity; ++r) {
              std::ranges::fill(tmp_c, std::uint32_t {0});
              mark_vars_in(hargs[r], tmp_c);
              for (std::size_t vi {0}; vi < nv; ++vi) {
                if (tmp_c[vi] > 0 && first_harg[vi] == no_id) {
                  first_harg[vi] = r;
                }
              }
            }

            // Compute tail-call safety for coalescing `vi` into argument slot `r`.
            auto can_coalesce = [&](std::size_t vi, std::uint32_t r) -> bool {
                                  if (assigned[vi] || occ[vi] <= 1 || first_harg[vi] != r) {
                                    return false;
                                  }
                                  if (tail_call == no_id) {
                                    // Only safe when the body does not end with a dynamic call overwriting `x_[0]`.
                                    if (r == 0 && !conjuncts.empty()) {
                                      const auto& lc {term_access::cell(store, conjuncts.back())};
                                      if (lc.kind == term_kind::variable || builtin_role(lc.symbol, lc.arity) == builtin::call) {
                                        return false;
                                      }
                                    }
                                    return true;
                                  }
                                  const auto targs {term_access::args(store, tail_call)};
                                  for (std::size_t k {0}; k < targs.size(); ++k) {
                                    std::ranges::fill(tmp_c, std::uint32_t {0});
                                    mark_vars_in(targs[k], tmp_c);
                                    if (tmp_c[vi] == 0) {
                                      continue;
                                    }
                                    if (k > r) {
                                      return false;
                                    }
                                    if (k == r && targs[k] != touched_vars[vi]) {
                                      return false;
                                    }
                                  }
                                  return true;
                                };

            // Pass A: keep plain head variables in place.
            for (std::uint32_t r {0}; r < head_arity; ++r) {
              if (term_access::cell(store, hargs[r]).kind == term_kind::variable) {
                const std::uint32_t vi {var_map[hargs[r]]};
                if (can_coalesce(vi, r)) {
                  slot_of[vi]  = static_cast<std::uint16_t>(r);
                  assigned[vi] = true;
                }
              }
            }
            // Pass B: coalesce a variable extracted from compound head arg `r` directly into `x_[r]`
            // when it feeds tail-call arg `r`.
            if (tail_call != no_id) {
              const auto targs {term_access::args(store, tail_call)};
              for (std::uint32_t r {0}; r < head_arity && r < targs.size(); ++r) {
                if (term_access::cell(store, hargs[r]).kind != term_kind::compound) {
                  continue;
                }
                if (term_access::cell(store, targs[r]).kind == term_kind::variable) {
                  const std::uint32_t vi {var_map[targs[r]]};
                  if (can_coalesce(vi, r)) {
                    slot_of[vi]  = static_cast<std::uint16_t>(r);
                    assigned[vi] = true;
                  }
                }
              }
            }
          }

          std::uint16_t next {var_base};
          for (std::size_t vi {0}; vi < nv; ++vi) {
            if (occ[vi] > 1 && !assigned[vi]) {
              slot_of[vi] = next++;
            }
          }
          next_temp = next;
        }
        else {
          const auto                nc {static_cast<std::uint32_t>(conjuncts.size())};
          std::vector<std::int64_t> first_c(nv, -1);
          std::vector<std::int64_t> last_c(nv, -1);
          std::vector<bool>         in_head(nv, false);
          std::vector<bool>         in_br(nv, false);
          if (head != no_id) {
            std::vector<std::uint32_t> hc(nv, 0);
            mark_vars_in(head, hc);
            for (std::size_t vi {0}; vi < nv; ++vi) {
              in_head[vi] = hc[vi] > 0;
            }
          }
          for (const term_id v : preinit_vars) {
            in_head[var_map[v]] = true;
          }
          std::vector<std::uint32_t> cc(nv, 0);
          for (std::uint32_t j {0}; j < nc; ++j) {
            std::ranges::fill(cc, std::uint32_t {0});
            mark_vars_in(conjuncts[j], cc);
            for (std::size_t vi {0}; vi < nv; ++vi) {
              if (cc[vi] > 0) {
                if (first_c[vi] < 0 && !in_head[vi]) {
                  first_c[vi] = static_cast<std::int64_t>(j);
                }
                last_c[vi] = static_cast<std::int64_t>(j);
                if (is_branch[j]) {
                  in_br[vi] = true;
                }
              }
            }
          }

          struct perm_item
          {
            bool          is_ite;
            std::uint32_t idx;
            std::uint32_t last;
          };
          std::vector<perm_item> perms;
          std::vector<bool>      is_perm(nv, false);
          for (std::size_t vi {0}; vi < nv; ++vi) {
            if (occ[vi] <= 1 || last_c[vi] < 0) {
              continue;
            }
            bool crosses {in_br[vi]};
            if (!crosses) {
              const std::uint32_t start {first_c[vi] < 0 ? std::uint32_t {0} : static_cast<std::uint32_t>(first_c[vi])};
              const auto          end   {static_cast<std::uint32_t>(last_c[vi])};
              for (std::uint32_t k {start}; k < end; ++k) {
                if (has_save[k]) {
                  crosses = true;
                  break;
                }
              }
            }
            if (crosses) {
              is_perm[vi]              = true;
              perms.push_back({.is_ite = false, .idx = static_cast<std::uint32_t>(vi), .last = static_cast<std::uint32_t>(last_c[vi])});
            }
          }
          for (std::size_t k {0}; k < ite_conj_idx.size(); ++k) {
            perms.push_back({.is_ite = true, .idx = static_cast<std::uint32_t>(k), .last = ite_conj_idx[k]});
          }
          std::ranges::sort(perms, [](const perm_item& x, const perm_item& y) { return x.last > y.last; });

          std::uint16_t next {var_base};
          for (const perm_item& pi : perms) {
            if (pi.is_ite) {
              ite_slots[pi.idx] = next++;
            }
            else {
              slot_of[pi.idx] = next++;
            }
          }
          for (std::size_t vi {0}; vi < nv; ++vi) {
            if (occ[vi] > 1 && !is_perm[vi]) {
              slot_of[vi] = next++;
            }
          }
          next_temp = next;

          save_inside.assign(nc, 0);
          save_after.assign(nc, 0);
          for (std::uint32_t j {0}; j < nc; ++j) {
            std::uint16_t sin {0};
            std::uint16_t saf {0};
            for (const perm_item& pi : perms) {
              if (pi.last >= j) {
                ++sin;
              }
              if (pi.last > j) {
                ++saf;
              }
            }
            save_inside[j] = sin;
            save_after[j]  = saf;
          }
        }

        for (const term_id v : preinit_vars) {
          seen[var_map[v]] = 1;
        }

        compiled_clause out;
        out.head_pc  = entry_pc;
        out.var_base = var_base;
        if (head != no_id) {
          const auto hargs {term_access::args(store, head)};
          out.head_keys.reserve(hargs.size());
          for (const term_id a : hargs) {
            out.head_keys.push_back(compute_arg_key(store, a));
          }
          // Upgrade variable head-argument keys when the first body goal is a pure type test on that variable.
          if (!conjuncts.empty()) {
            const auto& fc {term_access::cell(store, conjuncts.front())};
            if (fc.kind == term_kind::compound && fc.arity == 1) {
              const builtin fr {builtin_role(fc.symbol, 1)};
              std::uint8_t  gk {0};
              if (fr == builtin::is_var) {
                gk = 5U;
              }
              else if (fr == builtin::is_integer) {
                gk = 6U;
              }
              else if (fr == builtin::is_atom) {
                gk = 7U;
              }
              else if (fr == builtin::is_atomic) {
                gk = 8U;
              }
              else if (fr == builtin::is_compound) {
                gk = 9U;
              }
              if (gk != 0) {
                const term_id gv {term_access::args(store, conjuncts.front())[0]};
                for (std::size_t r {0}; r < hargs.size(); ++r) {
                  if (out.head_keys[r].kind == 0 && hargs[r] == gv) {
                    out.head_keys[r].kind = gk;
                  }
                }
              }
            }
          }
          compile_head(head);
        }
        out.head_end = static_cast<std::uint32_t>(code.size());
        if (body != no_id) {
          out.body_pc = out.head_end;
          compile_body(body);
          const std::size_t body_len {code.size() - static_cast<std::size_t>(out.body_pc)};
          if (body_len == 1U && code[out.body_pc].op == opcode::exec) {
            out.tail_pred = code[out.body_pc].b;
          }
          else if (body_len == 2U && code[out.body_pc].op == opcode::cut) {
            out.neck_kind = 1U;
          }
          else if (body_len >= 3U && code[out.body_pc].op == opcode::tick
                   && code[out.body_pc + 1U].op == opcode::cut) {
            out.neck_kind = 2U;
            if (body_len == 3U && code[out.body_pc + 2U].op == opcode::exec) {
              out.tail_pred = code[out.body_pc + 2U].b;
            }
          }
        }
        else {
          out.body_pc = no_id;
        }
        out.num_vars = next_temp;

        for (const term_id v : touched_vars) {
          var_map[v] = no_id;
        }
        return out;
      }
    };
  } // namespace detail

  /*!
   * \brief A Prolog program: clauses grouped by predicate in the order given, and the queries read with them.
   *
   *        Clauses are compiled into flat WAM-style bytecode with best-argument indexing and shared ground terms. A
   *        program can be read from text (`consult`) or built term by term (`add_clause`).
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
      std::vector<std::uint32_t>       dirty;
      for (const parsed_clause& c : clauses) {
        if (c.query) {
          queries_.push_back({c.term, c.variables});
        }
        else {
          const std::uint32_t p {add_clause_impl(c.term, true)};
          dirty.push_back(p);
        }
      }
      std::ranges::sort(dirty);
      const auto again {std::ranges::unique(dirty)};
      dirty.erase(again.begin(), again.end());
      for (const std::uint32_t p : dirty) {
        detail::rebuild_predicate_index(predicates_[p], clauses_);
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
      (void)add_clause_impl(clause, false);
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
      return defined_predicates_;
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

    constexpr std::uint32_t add_clause_impl(term_id clause,
                                            bool    defer_index)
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
      const symbol_id   name  {store_.symbol(head)};
      const std::size_t arity {store_.arity(head)};
      if (detail::builtin_role(name, arity) != detail::builtin::none) {
        throw std::invalid_argument("logical::logic::program: cannot redefine the built-in "
                                    + std::string {store_.name(head)} + "/"
                                    + detail::integer_string(static_cast<std::int64_t>(arity)));
      }
      const term_id body {is_rule ? store_.arg(clause, 1) : no_id};
      if (is_rule) {
        check_body(body);
      }

      const std::uint32_t p {find_or_add_predicate(name, static_cast<std::uint32_t>(arity))};
      if (predicates_[p].clauses.empty()) {
        ++defined_predicates_;
      }

      detail::clause_compiler    compiler {store_,     predicates_,  first_by_name_, &predicates_, &first_by_name_,
                                           code_,      constants_,   const_heap_,    ground_cache_, var_map_};
      const std::vector<term_id> no_preinit;
      detail::compiled_clause    cc {compiler.run(head, body, no_preinit)};
      max_vars_ = std::max(max_vars_, cc.num_vars);
      if (arity > max_arity_) {
        max_arity_ = static_cast<std::uint16_t>(arity);
      }
      predicates_[p].clauses.push_back(static_cast<std::uint32_t>(clauses_.size()));
      clauses_.push_back(std::move(cc));
      if (!defer_index) {
        detail::rebuild_predicate_index(predicates_[p], clauses_);
      }
      return p;
    }

    [[nodiscard]] constexpr std::uint32_t find_predicate(symbol_id     name,
                                                         std::uint32_t arity) const noexcept
    {
      return detail::find_predicate(predicates_, first_by_name_, name, arity);
    }

    constexpr std::uint32_t find_or_add_predicate(symbol_id     name,
                                                  std::uint32_t arity)
    {
      return detail::find_or_add_predicate(predicates_, first_by_name_, name, arity);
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
          const detail::builtin b {detail::builtin_role(store_.symbol(g), store_.arity(g))};
          if (b == detail::builtin::conjunction || b == detail::builtin::disjunction
              || b == detail::builtin::if_then) {
            pending.push_back(store_.arg(g, 0));
            pending.push_back(store_.arg(g, 1));
          }
        }
      }
    }

    term_store                           store_;
    std::vector<detail::instr>           code_;
    std::vector<detail::word>            constants_;
    std::vector<detail::word>            const_heap_;
    std::vector<detail::compiled_clause> clauses_;
    std::vector<detail::predicate>       predicates_;
    std::vector<std::uint32_t>           first_by_name_;
    std::vector<std::uint8_t>            ground_cache_;
    std::vector<std::uint32_t>           var_map_;
    std::vector<sld_query>               queries_;
    std::size_t                          defined_predicates_ {0};
    std::uint16_t                        max_vars_           {0};
    std::uint16_t                        max_arity_          {0};
  };

  /*!
   * \brief An SLD search for the answers of one query, produced one at a time by `next()`.
   *
   *        The engine runs compiled bytecode from `prog` on its own heap and stacks; the program must outlive it.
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
      : program_ {&prog}, options_ {options}
    {
      term_store qstore;
      qstore.symbols() = prog.store_.symbols();
      const parsed_clause q         {parse_term(qstore, goal)};
      const std::size_t   base_syms {prog.store_.symbols().size()};
      for (std::size_t s {base_syms}; s < qstore.symbols().size(); ++s) {
        extra_symbols_.push_back(qstore.symbols().name(static_cast<symbol_id>(s)));
      }
      start(qstore, q.term, q.variables);
    }

    /*!
     * \brief A search for the answers of the query `prog.queries()[index]`.
     * \throws std::out_of_range When there is no such query.
     */
    constexpr sld_engine(const program&     prog,
                         std::size_t        index,
                         const sld_options& options = {})
      : program_ {&prog}, options_ {options}
    {
      if (index >= prog.queries_.size()) {
        throw std::out_of_range("logical::logic::sld_engine: no such query");
      }
      start(prog.store_, prog.queries_[index].goal, prog.queries_[index].variables);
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
        if (!backtrack()) {
          status_ = sld_status::exhausted;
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

    using word = detail::word;

    enum class unify_status : std::uint8_t { ok, failed, too_large };
    enum class outcome : std::uint8_t { ok, failed, error };

    struct cont_frame
    {
      std::uint32_t return_pc   {0};
      std::uint32_t prev_cont   {no_id};
      std::uint32_t env_base    {0};
      std::uint32_t cut_barrier {0};
      std::uint16_t env_size    {0};
      std::uint16_t var_base    {0};
      std::uint8_t  flags       {0}; //!< bit 0: in_query, bit 1: is_dyn_goal, bit 2: is_dyn_cut.
    };
    struct choicepoint
    {
      std::uint32_t alt_pc      {no_id}; //!< `no_id` for predicate retry; else alt PC (or 0 if dyn).
      std::uint32_t pred_id     {no_id};
      std::uint32_t cand_next   {0};
      std::uint32_t cand_end    {0};
      std::uint32_t args_base   {0};
      std::uint16_t args_count  {0};
      std::uint16_t var_base    {0};
      std::uint32_t cont        {no_id};
      std::uint32_t cut_barrier {0};
      std::uint32_t heap_top    {0};
      std::uint32_t trail_top   {0};
      std::uint32_t env_top     {0};
      std::uint32_t cont_top    {0};
      std::uint8_t  flags       {0}; //!< bit 0: in_query, bit 1: is_dyn_goal, bit 2: is_dyn_proceed.
    };
    struct arith_item
    {
      word          w  {0};
      detail::arith op {detail::arith::none};
      std::uint8_t  ar {0};
    };

    static constexpr std::uint8_t flag_in_query    {1U};
    static constexpr std::uint8_t flag_dyn_goal    {2U};
    static constexpr std::uint8_t flag_dyn_cut     {4U};
    static constexpr std::uint8_t flag_dyn_proceed {4U};

    constexpr void start(const term_store&                                   qstore,
                         term_id                                             goal,
                         const std::vector<std::pair<std::string, term_id>>& variables)
    {
      heap_.buf = program_->const_heap_;
      trail_.grow(256U);
      env_stack_.grow(256U);
      cont_stack_.grow(128U);
      cp_args_.grow(256U);
      choicepoints_.grow(64U);

      std::vector<term_id> preinit_ids;
      for (const auto& [name, id] : variables) {
        if (name.front() != '_') {
          preinit_ids.push_back(id);
        }
      }

      std::vector<std::uint8_t>     qground;
      std::vector<std::uint32_t>    qvarmap;
      detail::clause_compiler       compiler {qstore,      program_->predicates_, program_->first_by_name_,
                                              nullptr,     nullptr,               query_code_,
                                              query_consts_, heap_.buf,           qground,
                                              qvarmap};
      const detail::compiled_clause qc {compiler.run(no_id, goal, preinit_ids)};
      heap_.len = static_cast<std::uint32_t>(heap_.buf.size());
      heap_.cap = heap_.len;
      heap_.grow(heap_.len + 256U);

      const std::uint16_t needed {qc.num_vars > program_->max_vars_ ? qc.num_vars : program_->max_vars_};
      x_.assign(static_cast<std::size_t>(needed) + 1U, 0);
      shallow_args_.assign(static_cast<std::size_t>(program_->max_arity_) + 1U, 0);

      std::size_t qvi {0};
      for (const auto& [name, id] : variables) {
        if (name.front() != '_') {
          const auto addr {heap_.size()};
          const word ref  {detail::make_ref(addr)};
          heap_.push_back(ref);
          query_vars_.emplace_back(name, ref);
          x_[compiler.slot_of[qvi++]] = ref;
        }
      }

      pc_             = qc.body_pc;
      var_base_       = qc.var_base;
      in_query_       = true;
      cur_cont_       = no_id;
      cut_barrier_    = 0;
      hb_             = 0;
      shallow_        = false;
      pending_clause_ = no_id;
      dyn_goal_       = detail::no_word;
    }

    [[nodiscard]] constexpr std::string_view symbol_name(symbol_id sym) const
    {
      const std::size_t prog_syms {program_->store_.symbols().size()};
      if (sym < prog_syms) {
        return program_->store_.symbols().name(sym);
      }
      return extra_symbols_[sym - prog_syms];
    }

    [[nodiscard]] constexpr std::string indicator(symbol_id     sym,
                                                  std::uint32_t arity) const
    {
      std::string out;
      detail::append_atom(out, symbol_name(sym));
      out += '/';
      detail::append_integer(out, static_cast<std::int64_t>(arity));
      return out;
    }

    [[nodiscard]] constexpr std::uint32_t height() const noexcept
    {
      return choicepoints_.size();
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr word deref(word w) const noexcept
    {
      while (detail::word_tag(w) == detail::tag_ref) {
        const word nw {heap_[detail::word_payload(w)]};
        if (nw == w) {
          return w;
        }
        w = nw;
      }
      return w;
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void bind_ref(word var_word,
                                   word val)
    {
      const std::uint32_t addr {detail::word_payload(var_word)};
      heap_[addr] = val;
      if (addr < hb_) {
        trail_.push_back(addr);
      }
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void untrail(std::uint32_t to) noexcept
    {
      while (trail_.size() > to) {
        const std::uint32_t addr {trail_.back()};
        trail_.pop_back();
        heap_[addr] = detail::make_ref(addr);
      }
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void cut(std::uint32_t barrier) noexcept
    {
      if (choicepoints_.size() > barrier) {
        const std::uint32_t args_top {choicepoints_[barrier].args_base};
        choicepoints_.shrink(barrier);
        cp_args_.shrink(args_top);
      }
      shallow_ = false;
      hb_      = choicepoints_.empty() ? std::uint32_t {0} : choicepoints_.back().heap_top;
    }

    //! \brief Materialises the uncommitted shallow choicepoint onto `choicepoints_`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void commit_shallow()
    {
      const auto args_base {cp_args_.size()};
      for (std::uint16_t k {0}; k < shallow_arity_; ++k) {
        cp_args_.push_back(shallow_args_[k]);
      }
      choicepoints_.push_back({.alt_pc      = no_id,
                               .pred_id     = shallow_pred_,
                               .cand_next   = shallow_next_,
                               .cand_end    = shallow_end_,
                               .args_base   = args_base,
                               .args_count  = shallow_arity_,
                               .var_base    = 0,
                               .cont        = cur_cont_,
                               .cut_barrier = cut_barrier_,
                               .heap_top    = shallow_heap_,
                               .trail_top   = shallow_trail_,
                               .env_top     = env_stack_.size(),
                               .cont_top    = cont_stack_.size(),
                               .flags       = 0});
      shallow_                              = false;
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr word make_int_word(std::int64_t v)
    {
      if (detail::fits_small_int(v)) {
        return detail::make_small_int(v);
      }
      const auto addr {heap_.size()};
      heap_.push_back(static_cast<word>(v));
      return detail::make_bigint_ref(addr);
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr std::int64_t decode_int_any(word w) const noexcept
    {
      if (detail::word_tag(w) == detail::tag_int) {
        return detail::decode_small_int(w);
      }
      return static_cast<std::int64_t>(heap_[detail::word_payload(w)]);
    }

    constexpr outcome raise(std::string message)
    {
      message_ = std::move(message);
      status_  = sld_status::error;
      return outcome::error;
    }

    //! \brief Checks whether `target` (an unbound ref or a structure being written) is reachable from `root`.
    [[nodiscard]] constexpr unify_status reaches(word         target,
                                                 word         root,
                                                 std::size_t& budget)
    {
      occurs_walk_.clear();
      occurs_walk_.push_back(root);
      while (!occurs_walk_.empty()) {
        const word x {deref(occurs_walk_.back())};
        occurs_walk_.pop_back();
        if (budget == 0) {
          return unify_status::too_large;
        }
        --budget;
        if (x == target) {
          return unify_status::failed;
        }
        const word t {detail::word_tag(x)};
        if (t == detail::tag_list) {
          const std::uint32_t addr {detail::word_payload(x)};
          occurs_walk_.push_back(heap_[addr]);
          occurs_walk_.push_back(heap_[addr + 1U]);
        }
        else if (t == detail::tag_str) {
          const std::uint32_t addr {detail::word_payload(x)};
          const std::uint32_t ar   {detail::functor_arity(heap_[addr])};
          for (std::uint32_t k {0}; k < ar; ++k) {
            occurs_walk_.push_back(heap_[addr + 1U + k]);
          }
        }
      }
      return unify_status::ok;
    }

    //! \brief Binds the variable side of `(x, y)` (at least one is `tag_ref`), honoring occurs check and `budget`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr unify_status bind_checked(word         x,
                                                             word         tx,
                                                             word         y,
                                                             word         ty,
                                                             std::size_t& budget)
    {
      word var {x};
      word val {y};
      if (tx != detail::tag_ref || (ty == detail::tag_ref && y > x)) {
        var = y;
        val = x;
      }
      const word vt {detail::word_tag(val)};
      if (options_.occurs_check && (vt == detail::tag_list || vt == detail::tag_str)) {
        const unify_status o {reaches(var, val, budget)};
        if (o != unify_status::ok) {
          return o;
        }
      }
      bind_ref(var, val);
      return unify_status::ok;
    }

    //! \brief Unifies two runtime words, returning `ok`, `failed`, or `too_large`.
    [[nodiscard]] constexpr unify_status unify_words(word a,
                                                     word b)
    {
      word x {deref(a)};
      word y {deref(b)};
      if (x == y) {
        return unify_status::ok;
      }
      word        tx     {detail::word_tag(x)};
      word        ty     {detail::word_tag(y)};
      std::size_t budget {options_.max_term_work};
      if (tx == detail::tag_ref || ty == detail::tag_ref) {
        return bind_checked(x, tx, y, ty, budget);
      }
      if (tx != ty || tx == detail::tag_atom || tx == detail::tag_int) {
        return unify_status::failed;
      }
      if (tx == detail::tag_bigint) {
        return heap_[detail::word_payload(x)] == heap_[detail::word_payload(y)]
                 ? unify_status::ok
                 : unify_status::failed;
      }
      unify_pairs_.clear();
      while (true) {
        if (budget == 0) {
          return unify_status::too_large;
        }
        --budget;
        if (x != y) {
          tx = detail::word_tag(x);
          ty = detail::word_tag(y);
          if (tx == detail::tag_ref || ty == detail::tag_ref) {
            const unify_status o {bind_checked(x, tx, y, ty, budget)};
            if (o != unify_status::ok) {
              return o;
            }
          }
          else if (tx != ty || tx == detail::tag_atom || tx == detail::tag_int) {
            return unify_status::failed;
          }
          else if (tx == detail::tag_bigint) {
            if (heap_[detail::word_payload(x)] != heap_[detail::word_payload(y)]) {
              return unify_status::failed;
            }
          }
          else if (tx == detail::tag_list) {
            const std::uint32_t ax {detail::word_payload(x)};
            const std::uint32_t ay {detail::word_payload(y)};
            const word          hx {deref(heap_[ax])};
            const word          hy {deref(heap_[ay])};
            if (hx == hy) {
              x = deref(heap_[ax + 1U]);
              y = deref(heap_[ay + 1U]);
              continue;
            }
            unify_pairs_.emplace_back(heap_[ax + 1U], heap_[ay + 1U]);
            x = hx;
            y = hy;
            continue;
          }
          else {
            const std::uint32_t ax {detail::word_payload(x)};
            const std::uint32_t ay {detail::word_payload(y)};
            const word          fx {heap_[ax]};
            if (fx != heap_[ay]) {
              return unify_status::failed;
            }
            const std::uint32_t ar {detail::functor_arity(fx)};
            for (std::uint32_t k {ar}; k > 1U; --k) {
              unify_pairs_.emplace_back(heap_[ax + k], heap_[ay + k]);
            }
            x = deref(heap_[ax + 1U]);
            y = deref(heap_[ay + 1U]);
            continue;
          }
        }
        if (unify_pairs_.empty()) {
          return unify_status::ok;
        }
        x = deref(unify_pairs_.back().first);
        y = deref(unify_pairs_.back().second);
        unify_pairs_.pop_back();
      }
    }

    //! \brief Matches a ground constant word `cw` against `w`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr unify_status match_const(word w,
                                                            word cw)
    {
      w = deref(w);
      if (w == cw) {
        return unify_status::ok;
      }
      const word wt {detail::word_tag(w)};
      if (wt == detail::tag_ref) {
        const word ct {detail::word_tag(cw)};
        if (options_.occurs_check && (ct == detail::tag_list || ct == detail::tag_str)) {
          std::size_t budget {options_.max_term_work};
          if (reaches(w, cw, budget) == unify_status::too_large) {
            return unify_status::too_large;
          }
        }
        bind_ref(w, cw);
        return unify_status::ok;
      }
      const word ct {detail::word_tag(cw)};
      if (wt == ct && (ct == detail::tag_list || ct == detail::tag_str || ct == detail::tag_bigint)) {
        return unify_words(w, cw);
      }
      return unify_status::failed;
    }

    //! \brief Matches `count` inline `sub_*` descriptors against heap cells starting at `s_ptr` (read mode).
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr unify_status match_subargs_read(word*                x,
                                                                   const detail::instr* code,
                                                                   const word*          consts,
                                                                   std::uint32_t&       pc,
                                                                   std::uint32_t        count,
                                                                   std::uint32_t        s_ptr)
    {
      for (std::uint32_t k {0}; k < count; ++k) {
        const detail::instr sub {code[pc++]};
        if (sub.op == detail::opcode::sub_var) {
          x[sub.a] = heap_[s_ptr++];
        }
        else if (sub.op == detail::opcode::sub_val) {
          const unify_status u {unify_words(x[sub.a], heap_[s_ptr++])};
          if (u != unify_status::ok) {
            return u;
          }
        }
        else if (sub.op == detail::opcode::sub_const) {
          const unify_status u {match_const(heap_[s_ptr++], consts[sub.b])};
          if (u != unify_status::ok) {
            return u;
          }
        }
        else {
          ++s_ptr;
        }
      }
      return unify_status::ok;
    }

    //! \brief Appends `count` inline `sub_*` descriptors onto the end of `heap_` (write mode of `get_list`/`get_str`).
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr unify_status match_subargs_write(word*                x,
                                                                    const detail::instr* code,
                                                                    const word*          consts,
                                                                    std::uint32_t&       pc,
                                                                    std::uint32_t        count,
                                                                    word                 cstr)
    {
      for (std::uint32_t k {0}; k < count; ++k) {
        const detail::instr sub {code[pc++]};
        if (sub.op == detail::opcode::sub_var) {
          const word v {detail::make_ref(heap_.size())};
          heap_.push_back(v);
          x[sub.a] = v;
        }
        else if (sub.op == detail::opcode::sub_val) {
          const word v {x[sub.a]};
          if (options_.occurs_check) {
            const word dv {deref(v)};
            const word vt {detail::word_tag(dv)};
            if (vt == detail::tag_list || vt == detail::tag_str) {
              std::size_t        budget {options_.max_term_work};
              const unify_status o      {reaches(cstr, dv, budget)};
              if (o != unify_status::ok) {
                return o;
              }
            }
          }
          heap_.push_back(v);
        }
        else if (sub.op == detail::opcode::sub_const) {
          heap_.push_back(consts[sub.b]);
        }
        else {
          heap_.push_back(detail::make_ref(heap_.size()));
        }
      }
      return unify_status::ok;
    }

    //! \brief Appends `count` inline `sub_*` descriptors onto the end of `heap_` for `put_list` / `put_str`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void build_subargs(word*                x,
                                        const detail::instr* code,
                                        const word*          consts,
                                        std::uint32_t&       pc,
                                        std::uint32_t        count)
    {
      for (std::uint32_t k {0}; k < count; ++k) {
        const detail::instr sub {code[pc++]};
        if (sub.op == detail::opcode::sub_val) {
          heap_.push_back(x[sub.a]);
        }
        else if (sub.op == detail::opcode::sub_const) {
          heap_.push_back(consts[sub.b]);
        }
        else if (sub.op == detail::opcode::sub_var) {
          const word v {detail::make_ref(heap_.size())};
          heap_.push_back(v);
          x[sub.a] = v;
        }
        else {
          heap_.push_back(detail::make_ref(heap_.size()));
        }
      }
    }

    //! \brief Executes a clause's head instructions `[cl.head_pc, cl.head_end)`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr unify_status run_head(word*                          x,
                                                         const detail::compiled_clause& cl,
                                                         const detail::instr*           prog_code,
                                                         const word*                    prog_consts)
    {
      std::uint32_t pc {cl.head_pc};
      while (pc < cl.head_end) {
        const detail::instr ins {prog_code[pc++]};
        if (ins.op == detail::opcode::get_list) {
          const word w  {deref(x[ins.a])};
          const word wt {detail::word_tag(w)};
          if (wt == detail::tag_list) {
            const std::uint32_t addr {detail::word_payload(w)};
            if (prog_code[pc].op == detail::opcode::sub_var
                && prog_code[pc + 1U].op == detail::opcode::sub_var) {
              x[prog_code[pc].a]      = heap_[addr];
              x[prog_code[pc + 1U].a] = heap_[addr + 1U];
              pc                     += 2U;
              continue;
            }
            const unify_status u {match_subargs_read(x, prog_code, prog_consts, pc, 2U, addr)};
            if (u != unify_status::ok) {
              return u;
            }
            continue;
          }
          if (wt == detail::tag_ref) {
            const auto addr      {heap_.size()};
            const word cstr      {detail::make_list(addr)};
            bind_ref(w, cstr);
            const unify_status u {match_subargs_write(x, prog_code, prog_consts, pc, 2U, cstr)};
            if (u != unify_status::ok) {
              return u;
            }
            continue;
          }
          return unify_status::failed;
        }
        if (ins.op == detail::opcode::get_const) {
          const unify_status u {match_const(x[ins.a], prog_consts[ins.b])};
          if (u != unify_status::ok) {
            return u;
          }
          continue;
        }
        if (ins.op == detail::opcode::move) {
          x[ins.a] = x[ins.b];
          continue;
        }
        if (ins.op == detail::opcode::get_str) {
          const word          fw {prog_consts[ins.b]};
          const std::uint32_t ar {detail::functor_arity(fw)};
          const word          w  {deref(x[ins.a])};
          const word          wt {detail::word_tag(w)};
          if (wt == detail::tag_str) {
            const std::uint32_t addr {detail::word_payload(w)};
            if (heap_[addr] != fw) {
              return unify_status::failed;
            }
            const unify_status u {match_subargs_read(x, prog_code, prog_consts, pc, ar, addr + 1U)};
            if (u != unify_status::ok) {
              return u;
            }
            continue;
          }
          if (wt == detail::tag_ref) {
            const auto addr      {heap_.size()};
            heap_.push_back(fw);
            const word cstr      {detail::make_str(addr)};
            bind_ref(w, cstr);
            const unify_status u {match_subargs_write(x, prog_code, prog_consts, pc, ar, cstr)};
            if (u != unify_status::ok) {
              return u;
            }
            continue;
          }
          return unify_status::failed;
        }
        const unify_status u {unify_words(x[ins.a], x[ins.b])};
        if (u != unify_status::ok) {
          return u;
        }
      }
      return unify_status::ok;
    }

    //! \brief Whether `a` and `b` are structurally identical: 1 yes, 0 no, -1 too large.
    [[nodiscard]] constexpr int identical_words(word a,
                                                word b)
    {
      std::size_t budget {options_.max_term_work};
      unify_pairs_.clear();
      unify_pairs_.emplace_back(a, b);
      while (!unify_pairs_.empty()) {
        const word x {deref(unify_pairs_.back().first)};
        const word y {deref(unify_pairs_.back().second)};
        unify_pairs_.pop_back();
        if (budget == 0) {
          return -1;
        }
        --budget;
        if (x == y) {
          continue;
        }
        const word tx {detail::word_tag(x)};
        const word ty {detail::word_tag(y)};
        if (tx != ty || tx == detail::tag_ref || tx == detail::tag_atom || tx == detail::tag_int) {
          return 0;
        }
        if (tx == detail::tag_bigint) {
          if (heap_[detail::word_payload(x)] != heap_[detail::word_payload(y)]) {
            return 0;
          }
          continue;
        }
        if (tx == detail::tag_list) {
          const std::uint32_t ax {detail::word_payload(x)};
          const std::uint32_t ay {detail::word_payload(y)};
          unify_pairs_.emplace_back(heap_[ax + 1U], heap_[ay + 1U]);
          unify_pairs_.emplace_back(heap_[ax], heap_[ay]);
          continue;
        }
        const std::uint32_t ax {detail::word_payload(x)};
        const std::uint32_t ay {detail::word_payload(y)};
        const word          fx {heap_[ax]};
        if (fx != heap_[ay]) {
          return 0;
        }
        const std::uint32_t ar {detail::functor_arity(fx)};
        for (std::uint32_t k {0}; k < ar; ++k) {
          unify_pairs_.emplace_back(heap_[ax + 1U + k], heap_[ay + 1U + k]);
        }
      }
      return 1;
    }

    //! \brief Applies one unary or binary arithmetic operation on the top of `arith_vals_`.
    constexpr outcome apply_arith_op(detail::arith op,
                                     std::uint8_t  arity)
    {
      const std::int64_t b {arith_vals_.back()};
      if (arity == 1U) {
        std::int64_t& out {arith_vals_.back()};
        switch (op) {
          case detail::arith::add:
            out = b;
            break;
          case detail::arith::subtract:
          case detail::arith::abs:
            if (b == std::numeric_limits<std::int64_t>::min()) {
              return raise("evaluation error: integer overflow");
            }
            out = (op == detail::arith::abs && b >= 0) ? b : -b;
            break;
          default: // sign
            out = static_cast<std::int64_t>(b > 0) - static_cast<std::int64_t>(b < 0);
            break;
        }
        return outcome::ok;
      }
      arith_vals_.pop_back();
      const std::int64_t a   {arith_vals_.back()};
      std::int64_t&      out {arith_vals_.back()};
      switch (op) {
        case detail::arith::add:
        case detail::arith::subtract:
        case detail::arith::multiply: {
            const std::optional<std::int64_t> r {detail::checked(op, a, b)};
            if (!r) {
              return raise("evaluation error: integer overflow");
            }
            out = *r;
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
              out = -a;
            }
            else {
              out = 0;
            }
            return outcome::ok;
          }
          if (op == detail::arith::int_divide) {
            out = a / b;
          }
          else {
            const std::int64_t r {a % b};
            out = (op == detail::arith::mod && r != 0 && ((r < 0) != (b < 0))) ? r + b : r;
          }
          return outcome::ok;
        case detail::arith::min:
          out = a < b ? a : b;
          return outcome::ok;
        default: // max
          out = a < b ? b : a;
          return outcome::ok;
      }
    }

    //! \brief Evaluates an arbitrary runtime arithmetic term `root` onto `arith_vals_`.
    constexpr outcome eval_arith_word(word root)
    {
      const word top {deref(root)};
      const word tt  {detail::word_tag(top)};
      if (tt == detail::tag_int) {
        arith_vals_.push_back(detail::decode_small_int(top));
        return outcome::ok;
      }
      if (tt == detail::tag_bigint) {
        arith_vals_.push_back(static_cast<std::int64_t>(heap_[detail::word_payload(top)]));
        return outcome::ok;
      }
      std::size_t budget {options_.max_term_work};
      arith_pending_.clear();
      arith_pending_.push_back({.w = top, .op = detail::arith::none, .ar = 0});
      while (!arith_pending_.empty()) {
        const arith_item it {arith_pending_.back()};
        arith_pending_.pop_back();
        if (it.op != detail::arith::none) {
          if (apply_arith_op(it.op, it.ar) == outcome::error) {
            return outcome::error;
          }
          continue;
        }
        if (budget == 0) {
          return raise("resource error: term too large or cyclic");
        }
        --budget;
        const word x {deref(it.w)};
        const word t {detail::word_tag(x)};
        if (t == detail::tag_int) {
          arith_vals_.push_back(detail::decode_small_int(x));
          continue;
        }
        if (t == detail::tag_bigint) {
          arith_vals_.push_back(static_cast<std::int64_t>(heap_[detail::word_payload(x)]));
          continue;
        }
        if (t == detail::tag_ref) {
          return raise("instantiation error: unbound variable in arithmetic");
        }
        if (t == detail::tag_atom) {
          return raise("type error: evaluable expected, found " + indicator(detail::word_payload(x), 0));
        }
        if (t == detail::tag_list) {
          return raise("type error: evaluable expected, found " + indicator(term_store::dot_symbol, 2));
        }
        const std::uint32_t addr {detail::word_payload(x)};
        const word          fw   {heap_[addr]};
        const symbol_id     sym  {detail::functor_symbol(fw)};
        const std::uint32_t ar   {detail::functor_arity(fw)};
        const detail::arith op   {detail::arith_function(sym, ar)};
        if (op == detail::arith::none) {
          return raise("type error: evaluable expected, found " + indicator(sym, ar));
        }
        arith_pending_.push_back({.w = 0, .op = op, .ar = static_cast<std::uint8_t>(ar)});
        for (std::uint32_t k {ar}; k > 0; --k) {
          arith_pending_.push_back({.w = heap_[addr + k], .op = detail::arith::none, .ar = 0});
        }
      }
      return outcome::ok;
    }

#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] static inline constexpr bool eval_cmp(detail::builtin b,
                                                        std::int64_t    u,
                                                        std::int64_t    v) noexcept
    {
      switch (b) {
        case detail::builtin::less:
          return u < v;
        case detail::builtin::greater:
          return u > v;
        case detail::builtin::less_equal:
          return u <= v;
        case detail::builtin::greater_equal:
          return u >= v;
        case detail::builtin::equal:
          return u == v;
        default: // not_equal
          return u != v;
      }
    }

    [[nodiscard]] static constexpr bool eval_type_test(detail::builtin b,
                                                       word            tag) noexcept
    {
      switch (b) {
        case detail::builtin::is_var:
          return tag == detail::tag_ref;
        case detail::builtin::is_nonvar:
          return tag != detail::tag_ref;
        case detail::builtin::is_atom:
          return tag == detail::tag_atom;
        case detail::builtin::is_integer:
          return tag == detail::tag_int || tag == detail::tag_bigint;
        case detail::builtin::is_atomic:
          return tag == detail::tag_atom || tag == detail::tag_int || tag == detail::tag_bigint;
        case detail::builtin::is_compound:
          return tag == detail::tag_list || tag == detail::tag_str;
        default: // is_callable
          return tag == detail::tag_atom || tag == detail::tag_list || tag == detail::tag_str;
      }
    }

    //! \brief Executes a non-control built-in shared by compiled code and dynamic `call/1`.
    constexpr outcome exec_builtin(detail::builtin b,
                                   word            w0,
                                   word            w1)
    {
      switch (b) {
        case detail::builtin::unify: {
            const unify_status u {unify_words(w0, w1)};
            if (u == unify_status::too_large) {
              return raise("resource error: term too large or cyclic");
            }
            return u == unify_status::ok ? outcome::ok : outcome::failed;
          }
        case detail::builtin::not_unify: {
            const auto          mark     {trail_.size()};
            const std::uint32_t saved_hb {hb_};
            hb_ = heap_.size();
            const unify_status  u        {unify_words(w0, w1)};
            untrail(mark);
            hb_ = saved_hb;
            if (u == unify_status::too_large) {
              return raise("resource error: term too large or cyclic");
            }
            return u == unify_status::ok ? outcome::failed : outcome::ok;
          }
        case detail::builtin::identical:
        case detail::builtin::not_identical: {
            const int same {identical_words(w0, w1)};
            if (same < 0) {
              return raise("resource error: term too large or cyclic");
            }
            const bool want {b == detail::builtin::identical};
            return (same == 1) == want ? outcome::ok : outcome::failed;
          }
        case detail::builtin::is: {
            if (eval_arith_word(w1) == outcome::error) {
              arith_vals_.clear();
              return outcome::error;
            }
            const std::int64_t val {arith_vals_.back()};
            arith_vals_.pop_back();
            const word lhs         {deref(w0)};
            const word lt          {detail::word_tag(lhs)};
            if (lt == detail::tag_ref) {
              bind_ref(lhs, make_int_word(val));
              return outcome::ok;
            }
            if (lt == detail::tag_int || lt == detail::tag_bigint) {
              return decode_int_any(lhs) == val ? outcome::ok : outcome::failed;
            }
            return outcome::failed;
          }
        case detail::builtin::less:
        case detail::builtin::greater:
        case detail::builtin::less_equal:
        case detail::builtin::greater_equal:
        case detail::builtin::equal:
        case detail::builtin::not_equal: {
            if (eval_arith_word(w0) == outcome::error || eval_arith_word(w1) == outcome::error) {
              arith_vals_.clear();
              return outcome::error;
            }
            const std::int64_t v {arith_vals_.back()};
            arith_vals_.pop_back();
            const std::int64_t u {arith_vals_.back()};
            arith_vals_.pop_back();
            return eval_cmp(b, u, v) ? outcome::ok : outcome::failed;
          }
        default: { // unary type tests
            const word tag {detail::word_tag(deref(w0))};
            return eval_type_test(b, tag) ? outcome::ok : outcome::failed;
          }
      }
    }

    //! \brief Looks up candidate clause slice `(offset, count)` in `p.index_clauses`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    //! \brief Looks up non-variable word `arg` (with tag `t`) in argument index `idx`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void lookup_in_index(const detail::arg_index& idx,
                                          word                     arg,
                                          word                     t,
                                          std::uint32_t&           out_offset,
                                          std::uint32_t&           out_count) const noexcept
    {
      if (t == detail::tag_list) {
        out_offset = idx.list_offset;
        out_count  = idx.list_count;
        return;
      }
      if (arg == detail::word_nil) {
        out_offset = idx.nil_offset;
        out_count  = idx.nil_count;
        return;
      }
      std::uint8_t  kind  {1U};
      word          key   {arg};
      std::uint32_t f_off {idx.atom_var_offset};
      std::uint32_t f_cnt {idx.atom_var_count};
      if (t == detail::tag_int) {
        kind  = 2U;
        key   = static_cast<word>(detail::decode_small_int(arg));
        f_off = idx.int_var_offset;
        f_cnt = idx.int_var_count;
      }
      else if (t == detail::tag_bigint) {
        kind  = 2U;
        key   = heap_[detail::word_payload(arg)];
        f_off = idx.int_var_offset;
        f_cnt = idx.int_var_count;
      }
      else if (t == detail::tag_str) {
        kind  = 3U;
        key   = heap_[detail::word_payload(arg)];
        f_off = idx.str_var_offset;
        f_cnt = idx.str_var_count;
      }
      if (!idx.table.empty()) {
        const std::size_t mask {idx.table.size() - 1U};
        std::size_t       slot {detail::mix_key(key, kind) & mask};
        while (idx.table[slot].kind != 0) {
          if (idx.table[slot].kind == kind && idx.table[slot].key == key) {
            out_offset = idx.table[slot].offset;
            out_count  = idx.table[slot].count;
            return;
          }
          slot = (slot + 1U) & mask;
        }
      }
      out_offset = f_off;
      out_count  = f_cnt;
    }

    //! \brief Selects the candidate clause slice `(out_offset, out_count)` inside `p.index_clauses`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr void lookup_candidates(const detail::predicate& p,
                                            std::uint32_t&           out_offset,
                                            std::uint32_t&           out_count) const noexcept
    {
      if (p.indexed) {
        const word arg {deref(x_[p.primary.arg])};
        const word t   {detail::word_tag(arg)};
        if (t != detail::tag_ref) {
          lookup_in_index(p.primary, arg, t, out_offset, out_count);
          return;
        }
        for (const detail::arg_index& alt : p.secondary) {
          const word a2 {deref(x_[alt.arg])};
          const word t2 {detail::word_tag(a2)};
          if (t2 != detail::tag_ref) {
            lookup_in_index(alt, a2, t2, out_offset, out_count);
            return;
          }
        }
      }
      out_offset = 0;
      out_count  = static_cast<std::uint32_t>(p.clauses.size());
    }

    //! \brief Pushes a dynamic goal or dynamic cut marker onto `cont_stack_`.
    constexpr void push_dyn_cont(word          g,
                                 std::uint32_t barrier,
                                 std::uint8_t  flags)
    {
      const auto ebase {env_stack_.size()};
      if ((flags & flag_dyn_goal) != 0) {
        env_stack_.push_back(g);
      }
      const auto cid {cont_stack_.size()};
      cont_stack_.push_back({.return_pc   = 0,
                             .prev_cont   = cur_cont_,
                             .env_base    = ebase,
                             .cut_barrier = barrier,
                             .env_size    = static_cast<std::uint16_t>((flags & flag_dyn_goal) != 0 ? 1U : 0U),
                             .var_base    = 0,
                             .flags       = flags});
      cur_cont_                           = cid;
    }

    //! \brief Pushes a dynamic alternative (`;` / `->` / `\+`) onto `choicepoints_`.
    constexpr void push_dyn_alt(word          alt_goal,
                                std::uint32_t barrier,
                                std::uint8_t  flags)
    {
      const auto args_base {cp_args_.size()};
      if ((flags & flag_dyn_goal) != 0) {
        cp_args_.push_back(alt_goal);
      }
      const auto htop {heap_.size()};
      choicepoints_.push_back({.alt_pc      = 0,
                               .pred_id     = no_id,
                               .cand_next   = 0,
                               .cand_end    = 0,
                               .args_base   = args_base,
                               .args_count  = static_cast<std::uint16_t>((flags & flag_dyn_goal) != 0 ? 1U : 0U),
                               .var_base    = 0,
                               .cont        = cur_cont_,
                               .cut_barrier = barrier,
                               .heap_top    = htop,
                               .trail_top   = trail_.size(),
                               .env_top     = env_stack_.size(),
                               .cont_top    = cont_stack_.size(),
                               .flags       = flags});
      hb_                                   = htop;
    }

    //! \brief Advances `cur_cont_` after a goal succeeds; returns `true` when an answer is complete.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    inline constexpr bool do_proceed() noexcept
    {
      while (cur_cont_ != no_id) {
        const std::uint32_t cidx {cur_cont_};
        const cont_frame    cf   {cont_stack_[cidx]};
        const bool          pop  {choicepoints_.empty() || cidx >= choicepoints_.back().cont_top};
        cur_cont_    = cf.prev_cont;
        cut_barrier_ = cf.cut_barrier;
        if ((cf.flags & flag_dyn_cut) != 0) {
          if (pop) {
            cont_stack_.shrink(cidx);
            env_stack_.shrink(cf.env_base);
          }
          cut(cf.cut_barrier);
          continue;
        }
        if ((cf.flags & flag_dyn_goal) != 0) {
          dyn_goal_ = env_stack_[cf.env_base];
          if (pop) {
            cont_stack_.shrink(cidx);
            env_stack_.shrink(cf.env_base);
          }
          return false;
        }
        for (std::uint16_t k {0}; k < cf.env_size; ++k) {
          x_[cf.var_base + k] = env_stack_[cf.env_base + k];
        }
        if (pop) {
          cont_stack_.shrink(cidx);
          env_stack_.shrink(cf.env_base);
        }
        pc_       = cf.return_pc;
        var_base_ = cf.var_base;
        in_query_ = (cf.flags & flag_in_query) != 0;
        return false;
      }
      return true;
    }

    //! \brief Resumes the youngest choicepoint (or uncommitted shallow candidate); returns `false` if exhausted.
    constexpr bool backtrack() noexcept
    {
      if (shallow_) {
        untrail(shallow_trail_);
        heap_.shrink(shallow_heap_);
        for (std::uint16_t k {0}; k < shallow_arity_; ++k) {
          x_[k] = shallow_args_[k];
        }
        const detail::predicate& p   {program_->predicates_[shallow_pred_]};
        const std::uint32_t      cid {p.index_clauses[shallow_next_++]};
        if (shallow_next_ == shallow_end_) {
          shallow_ = false;
          hb_      = choicepoints_.empty() ? std::uint32_t {0} : choicepoints_.back().heap_top;
        }
        pending_clause_ = cid;
        return true;
      }
      if (choicepoints_.empty()) {
        return false;
      }
      choicepoint& cp {choicepoints_.back()};
      untrail(cp.trail_top);
      heap_.shrink(cp.heap_top);
      env_stack_.shrink(cp.env_top);
      cont_stack_.shrink(cp.cont_top);
      cur_cont_       = cp.cont;
      cut_barrier_    = cp.cut_barrier;
      dyn_goal_       = detail::no_word;
      pending_clause_ = no_id;
      if (cp.alt_pc != no_id) {
        const choicepoint saved {cp};
        choicepoints_.pop_back();
        hb_ = choicepoints_.empty() ? std::uint32_t {0} : choicepoints_.back().heap_top;
        if ((saved.flags & flag_dyn_proceed) != 0) {
          cp_args_.shrink(saved.args_base);
          if (do_proceed()) {
            proceed_now_ = true;
          }
          return true;
        }
        if ((saved.flags & flag_dyn_goal) != 0) {
          dyn_goal_ = cp_args_[saved.args_base];
          cp_args_.shrink(saved.args_base);
          return true;
        }
        for (std::uint16_t k {0}; k < saved.args_count; ++k) {
          x_[saved.var_base + k] = cp_args_[saved.args_base + k];
        }
        cp_args_.shrink(saved.args_base);
        pc_       = saved.alt_pc;
        var_base_ = saved.var_base;
        in_query_ = (saved.flags & flag_in_query) != 0;
        return true;
      }
      const detail::predicate& p   {program_->predicates_[cp.pred_id]};
      const std::uint32_t      cid {p.index_clauses[cp.cand_next]};
      for (std::uint16_t k {0}; k < cp.args_count; ++k) {
        x_[k] = cp_args_[cp.args_base + k];
      }
      ++cp.cand_next;
      if (cp.cand_next == cp.cand_end) {
        const std::uint32_t abase {cp.args_base};
        choicepoints_.pop_back();
        cp_args_.shrink(abase);
        hb_          = choicepoints_.empty() ? std::uint32_t {0} : choicepoints_.back().heap_top;
        cut_barrier_ = height();
      }
      else {
        cut_barrier_ = height() - 1U;
      }
      pending_clause_ = cid;
      return true;
    }

    //! \brief Computes the inference ceiling until the next pause, limit, or stop-flag poll.
    [[nodiscard]] constexpr std::size_t compute_step_limit(stop_flag stop) const noexcept
    {
      std::size_t           lim         {options_.max_inferences < pause_at_ ? options_.max_inferences : pause_at_};
      constexpr std::size_t poll_stride {256U};
      if (stop != nullptr && lim - inferences_ > poll_stride) {
        lim = inferences_ + poll_stride;
      }
      return lim;
    }

    //! \brief Handles hitting `step_limit`; returns `true` to keep running (with updated `step_limit`), `false` to stop.
    constexpr bool check_budget_slow(stop_flag    stop,
                                     std::size_t& step_limit)
    {
      if (inferences_ >= options_.max_inferences) {
        status_ = sld_status::inference_limit;
      }
      else if (inferences_ >= pause_at_ || stop_requested(stop)) {
        status_ = sld_status::paused;
      }
      else {
        step_limit = compute_step_limit(stop);
        return true;
      }
      if (shallow_) {
        commit_shallow();
      }
      return false;
    }

    //! \brief Stores or unifies an evaluated integer `val` into `x[dst]`.
#if defined(__GNUC__) || defined(__clang__)
    [[gnu::always_inline]]
#endif
    [[nodiscard]] inline constexpr bool bind_arith_result(word*         x,
                                                          std::uint16_t dst,
                                                          std::uint8_t  is_first,
                                                          std::int64_t  val)
    {
      if (is_first != 0) {
        x[dst] = make_int_word(val);
        return true;
      }
      const word lhs {deref(x[dst])};
      const word lt  {detail::word_tag(lhs)};
      if (lt == detail::tag_ref) {
        bind_ref(lhs, make_int_word(val));
        return true;
      }
      return (lt == detail::tag_int || lt == detail::tag_bigint) && decode_int_any(lhs) == val;
    }

    //! \brief Executes dynamic goals (`call/1` or meta-variables) until dispatch, proceed, fail, or stop.
    //! \return `0` dispatch `out_pred`, `2` failed, `3` succeeded (proceed), `-1` stopped (status set).
    constexpr int run_dynamic(stop_flag      stop,
                              std::size_t&   step_limit,
                              std::uint32_t& out_pred)
    {
      while (true) {
        if (inferences_ >= step_limit) {
          if (!check_budget_slow(stop, step_limit)) {
            return -1;
          }
        }
        ++inferences_;
        const word raw {dyn_goal_};
        dyn_goal_ = detail::no_word;
        const word w   {deref(raw)};
        const word tag {detail::word_tag(w)};
        if (tag == detail::tag_ref) {
          (void)raise("instantiation error: unbound goal");
          return -1;
        }
        if (tag == detail::tag_int || tag == detail::tag_bigint) {
          (void)raise("type error: callable expected, found " + format_word(w));
          return -1;
        }
        if (detail::word_tag(raw) == detail::tag_ref) {
          dyn_goal_    = w;
          cut_barrier_ = height();
          continue;
        }
        symbol_id     sym   {no_id};
        std::uint32_t arity {0};
        word          a0    {0};
        word          a1    {0};
        if (tag == detail::tag_atom) {
          sym   = detail::word_payload(w);
          arity = 0;
        }
        else if (tag == detail::tag_list) {
          const std::uint32_t addr {detail::word_payload(w)};
          sym   = term_store::dot_symbol;
          arity = 2;
          a0    = heap_[addr];
          a1    = heap_[addr + 1U];
        }
        else {
          const std::uint32_t addr {detail::word_payload(w)};
          const word          fw   {heap_[addr]};
          sym   = detail::functor_symbol(fw);
          arity = detail::functor_arity(fw);
          a0    = heap_[addr + 1U];
          if (arity >= 2U) {
            a1 = heap_[addr + 2U];
          }
        }
        const detail::builtin role {detail::builtin_role(sym, arity)};
        if (role == detail::builtin::none) {
          const std::uint32_t pid {program_->find_predicate(sym, arity)};
          if (pid == no_id || program_->predicates_[pid].clauses.empty()) {
            (void)raise("existence error: unknown procedure " + indicator(sym, arity));
            return -1;
          }
          if (tag == detail::tag_list) {
            x_[0] = a0;
            x_[1] = a1;
          }
          else if (tag == detail::tag_str) {
            const std::uint32_t addr {detail::word_payload(w)};
            for (std::uint32_t k {0}; k < arity; ++k) {
              x_[k] = heap_[addr + 1U + k];
            }
          }
          out_pred = pid;
          return 0;
        }
        switch (role) {
          case detail::builtin::conjunction:
            push_dyn_cont(a1, cut_barrier_, flag_dyn_goal);
            dyn_goal_ = a0;
            continue;
          case detail::builtin::disjunction: {
              const word left {deref(a0)};
              if (detail::word_tag(left) == detail::tag_str) {
                const std::uint32_t addr {detail::word_payload(left)};
                const word          fw   {heap_[addr]};
                if (detail::builtin_role(detail::functor_symbol(fw), detail::functor_arity(fw))
                    == detail::builtin::if_then) {
                  const std::uint32_t h {height()};
                  push_dyn_alt(a1, cut_barrier_, flag_dyn_goal);
                  push_dyn_cont(heap_[addr + 2U], cut_barrier_, flag_dyn_goal);
                  push_dyn_cont(0, h, flag_dyn_cut);
                  dyn_goal_    = heap_[addr + 1U];
                  cut_barrier_ = h + 1U;
                  continue;
                }
              }
              push_dyn_alt(a1, cut_barrier_, flag_dyn_goal);
              dyn_goal_ = left;
              continue;
            }
          case detail::builtin::if_then: {
              const std::uint32_t h {height()};
              push_dyn_alt(detail::word_fail, cut_barrier_, flag_dyn_goal);
              push_dyn_cont(a1, cut_barrier_, flag_dyn_goal);
              push_dyn_cont(0, h, flag_dyn_cut);
              dyn_goal_    = a0;
              cut_barrier_ = h + 1U;
              continue;
            }
          case detail::builtin::cut:
            cut(cut_barrier_);
            return 3;
          case detail::builtin::negation: {
              const std::uint32_t h {height()};
              push_dyn_alt(0, cut_barrier_, flag_dyn_proceed);
              push_dyn_cont(detail::word_fail, 0, flag_dyn_goal);
              push_dyn_cont(0, h, flag_dyn_cut);
              dyn_goal_    = a0;
              cut_barrier_ = h + 1U;
              continue;
            }
          case detail::builtin::call:
            dyn_goal_    = a0;
            cut_barrier_ = height();
            continue;
          case detail::builtin::succeed:
            return 3;
          case detail::builtin::fail:
            return 2;
          default: {
              const outcome o {exec_builtin(role, a0, a1)};
              if (o == outcome::error) {
                return -1;
              }
              return o == outcome::ok ? 3 : 2;
            }
        }
      }
    }

    //! \brief The main VM loop: true at an answer, false when the search ends or pauses (`status_` set).
    constexpr bool run(stop_flag stop)
    {
      if (stop_requested(stop)) {
        status_ = sld_status::paused;
        return false;
      }
      std::size_t step_limit                           {compute_step_limit(stop)};
      std::size_t inf                                  {inferences_};

      const detail::instr* const           prog_code   {program_->code_.data()};
      const word* const                    prog_consts {program_->constants_.data()};
      const detail::instr* const           q_code      {query_code_.data()};
      const word* const                    q_consts    {query_consts_.data()};
      const detail::predicate* const       preds       {program_->predicates_.data()};
      const detail::compiled_clause* const clauses     {program_->clauses_.data()};
      word* const                          x           {x_.data()};

      const detail::instr* code                        {in_query_ ? q_code : prog_code};
      const word*          consts                      {in_query_ ? q_consts : prog_consts};
      std::uint32_t        pc                          {pc_};

      enum class enter_mode : std::uint8_t { clause, pred, proceed, fail, dyn };

      // Unified control transition loop: predicate dispatch, head matching, facts, cut-facts,
      // neck cuts, direct tail-call chains, shallow/deep backtracking, proceed, and dynamic goals.
      // Returns: 0 = continue body VM at `pc`, 1 = answer found, -1 = stopped (status set).
      auto enter_loop = [&](enter_mode mode, std::uint32_t arg) -> int {
                          while (true) {
                            if (mode == enter_mode::pred) {
                              const detail::predicate& p   {preds[arg]};
                              std::uint32_t            off {0};
                              std::uint32_t            cnt {0};
                              lookup_candidates(p, off, cnt);
                              if (cnt == 0) {
                                if (p.clauses.empty()) {
                                  inferences_ = inf;
                                  (void)raise("existence error: unknown procedure " + indicator(p.name, p.arity));
                                  return -1;
                                }
                                mode = enter_mode::fail;
                                continue;
                              }
                              const std::uint32_t cid {p.index_clauses[off]};
                              if (cnt > 1U) {
                                for (std::uint32_t k {0}; k < p.arity; ++k) {
                                  shallow_args_[k] = x[k];
                                }
                                shallow_       = true;
                                shallow_pred_  = arg;
                                shallow_next_  = off + 1U;
                                shallow_end_   = off + cnt;
                                shallow_arity_ = static_cast<std::uint16_t>(p.arity);
                                shallow_heap_  = heap_.size();
                                shallow_trail_ = trail_.size();
                                hb_            = shallow_heap_;
                              }
                              cut_barrier_ = height();
                              arg          = cid;
                              mode         = enter_mode::clause;
                            }
                            else if (mode != enter_mode::clause) {
                              if (mode == enter_mode::fail) {
                                if (!backtrack()) {
                                  inferences_ = inf;
                                  status_     = sld_status::exhausted;
                                  return -1;
                                }
                                if (proceed_now_) {
                                  proceed_now_ = false;
                                  inferences_  = inf;
                                  return 1;
                                }
                                if (pending_clause_ != no_id) {
                                  arg             = pending_clause_;
                                  pending_clause_ = no_id;
                                  mode            = enter_mode::clause;
                                  continue;
                                }
                              }
                              else if (mode == enter_mode::proceed) {
                                if (do_proceed()) {
                                  inferences_ = inf;
                                  return 1;
                                }
                              }
                              else { // enter_mode::dyn
                                std::uint32_t next_pred {no_id};
                                inferences_ = inf;
                                const int dr            {run_dynamic(stop, step_limit, next_pred)};
                                inf = inferences_;
                                if (dr < 0) {
                                  return -1;
                                }
                                if (dr == 2) {
                                  mode = enter_mode::fail;
                                  continue;
                                }
                                if (dr == 3) {
                                  mode = enter_mode::proceed;
                                  continue;
                                }
                                arg  = next_pred;
                                mode = enter_mode::pred;
                                continue;
                              }
                              if (dyn_goal_ != detail::no_word) {
                                mode = enter_mode::dyn;
                                continue;
                              }
                              code   = in_query_ ? q_code : prog_code;
                              consts = in_query_ ? q_consts : prog_consts;
                              pc     = pc_;
                              return 0;
                            }

                            const detail::compiled_clause& cl {clauses[arg]};
                            const unify_status             hu {run_head(x, cl, prog_code, prog_consts)};
                            if (hu == unify_status::ok) {
                              if (cl.body_pc == no_id) {
                                if (shallow_) {
                                  commit_shallow();
                                }
                                mode = enter_mode::proceed;
                                continue;
                              }
                              if (cl.neck_kind == 1U && inf < step_limit) {
                                ++inf;
                                cut(cut_barrier_);
                                mode = enter_mode::proceed;
                                continue;
                              }
                              std::uint32_t body_start {cl.body_pc};
                              if (cl.neck_kind == 2U && inf + 2U <= step_limit) {
                                inf += 2U;
                                cut(cut_barrier_);
                                body_start = cl.body_pc + 2U;
                              }
                              if (cl.tail_pred != no_id && (cl.neck_kind == 0 || body_start != cl.body_pc)) {
                                if (shallow_) {
                                  commit_shallow();
                                }
                                if (inf >= step_limit) {
                                  inferences_ = inf;
                                  pc_         = body_start;
                                  var_base_   = cl.var_base;
                                  in_query_   = false;
                                  if (!check_budget_slow(stop, step_limit)) {
                                    return -1;
                                  }
                                }
                                ++inf;
                                arg  = cl.tail_pred;
                                mode = enter_mode::pred;
                                continue;
                              }
                              var_base_ = cl.var_base;
                              in_query_ = false;
                              code      = prog_code;
                              consts    = prog_consts;
                              pc        = body_start;
                              return 0;
                            }
                            if (hu == unify_status::too_large) {
                              inferences_ = inf;
                              (void)raise("resource error: term too large or cyclic");
                              return -1;
                            }
                            if (shallow_) {
                              untrail(shallow_trail_);
                              heap_.shrink(shallow_heap_);
                              for (std::uint16_t k {0}; k < shallow_arity_; ++k) {
                                x[k] = shallow_args_[k];
                              }
                              const detail::predicate& p {preds[shallow_pred_]};
                              arg = p.index_clauses[shallow_next_++];
                              if (shallow_next_ == shallow_end_) {
                                shallow_ = false;
                                hb_      = choicepoints_.empty() ? std::uint32_t {0} : choicepoints_.back().heap_top;
                              }
                              continue;
                            }
                            mode = enter_mode::fail;
                          }
                        };

      if (dyn_goal_ != detail::no_word || pending_clause_ != no_id) {
        const enter_mode    em  {dyn_goal_ != detail::no_word ? enter_mode::dyn : enter_mode::clause};
        const std::uint32_t cid {pending_clause_};
        pending_clause_ = no_id;
        const int er            {enter_loop(em, cid)};
        if (er != 0) {
          return er > 0;
        }
      }

      while (true) {
        const detail::instr ins {code[pc++]};
        if (ins.op >= detail::opcode::tick) {
          if (inf >= step_limit) {
            inferences_ = inf;
            if (!check_budget_slow(stop, step_limit)) {
              pc_ = pc - 1U;
              return false;
            }
          }
          ++inf;
        }
        switch (ins.op) {
          case detail::opcode::move:
            x[ins.a] = x[ins.b];
            while (code[pc].op == detail::opcode::move) {
              const detail::instr m {code[pc++]};
              x[m.a] = x[m.b];
            }
            continue;
          case detail::opcode::put_var: {
              const auto addr {heap_.size()};
              const word v    {detail::make_ref(addr)};
              heap_.push_back(v);
              x[ins.a] = v;
              x[ins.b] = v;
            }
            continue;
          case detail::opcode::put_const:
            x[ins.a] = consts[ins.b];
            continue;
          case detail::opcode::put_list: {
              const auto addr {heap_.size()};
              build_subargs(x, code, consts, pc, 2U);
              x[ins.a] = detail::make_list(addr);
            }
            continue;
          case detail::opcode::put_str: {
              const auto addr {heap_.size()};
              const word fw   {consts[ins.b]};
              heap_.push_back(fw);
              build_subargs(x, code, consts, pc, detail::functor_arity(fw));
              x[ins.a] = detail::make_str(addr);
            }
            continue;
          case detail::opcode::tick:
            continue;
          case detail::opcode::push_cont: {
              if (shallow_) {
                commit_shallow();
              }
              const auto ebase {env_stack_.size()};
              for (std::uint16_t k {0}; k < ins.a; ++k) {
                env_stack_.push_back(x[var_base_ + k]);
              }
              const auto cid {cont_stack_.size()};
              cont_stack_.push_back({.return_pc   = ins.b,
                                     .prev_cont   = cur_cont_,
                                     .env_base    = ebase,
                                     .cut_barrier = cut_barrier_,
                                     .env_size    = ins.a,
                                     .var_base    = var_base_,
                                     .flags       = in_query_ ? flag_in_query : std::uint8_t {0}});
              cur_cont_                           = cid;
              if (code[pc].op == detail::opcode::exec && inf < step_limit) {
                const detail::instr ex {code[pc++]};
                ++inf;
                const int er           {enter_loop(enter_mode::pred, ex.b)};
                if (er != 0) {
                  return er > 0;
                }
              }
              continue;
            }
          case detail::opcode::exec: {
              if (shallow_) {
                commit_shallow();
              }
              const int er {enter_loop(enter_mode::pred, ins.b)};
              if (er != 0) {
                return er > 0;
              }
              continue;
            }
          case detail::opcode::proceed: {
              if (shallow_) {
                commit_shallow();
              }
              const int er {enter_loop(enter_mode::proceed, no_id)};
              if (er != 0) {
                return er > 0;
              }
              continue;
            }
          case detail::opcode::cut:
            cut(cut_barrier_);
            continue;
          case detail::opcode::save_ite:
            if (shallow_) {
              commit_shallow();
            }
            x[ins.a] = (static_cast<word>(cut_barrier_) << 32U) | static_cast<word>(height());
            continue;
          case detail::opcode::push_alt: {
              if (shallow_) {
                commit_shallow();
              }
              const auto abase {cp_args_.size()};
              for (std::uint16_t k {0}; k < ins.a; ++k) {
                cp_args_.push_back(x[var_base_ + k]);
              }
              const auto htop {heap_.size()};
              choicepoints_.push_back({.alt_pc      = ins.b,
                                       .pred_id     = no_id,
                                       .cand_next   = 0,
                                       .cand_end    = 0,
                                       .args_base   = abase,
                                       .args_count  = ins.a,
                                       .var_base    = var_base_,
                                       .cont        = cur_cont_,
                                       .cut_barrier = cut_barrier_,
                                       .heap_top    = htop,
                                       .trail_top   = trail_.size(),
                                       .env_top     = env_stack_.size(),
                                       .cont_top    = cont_stack_.size(),
                                       .flags       = in_query_ ? flag_in_query : std::uint8_t {0}});
              hb_                                   = htop;
              if (ins.aux != 0) {
                cut_barrier_ = height();
              }
              continue;
            }
          case detail::opcode::commit_ite: {
              const word packed {x[ins.a]};
              cut(static_cast<std::uint32_t>(packed & 0xFFFFFFFFULL));
              cut_barrier_ = static_cast<std::uint32_t>(packed >> 32U);
              continue;
            }
          case detail::opcode::jump:
            pc = ins.b;
            continue;
          case detail::opcode::fail:
            break;
          case detail::opcode::call_dyn: {
              if (shallow_) {
                commit_shallow();
              }
              const word raw {x[ins.a]};
              if (ins.aux == 1U) {
                dyn_goal_    = raw;
                cut_barrier_ = height();
              }
              else if (ins.aux == 2U) {
                --inf;
                dyn_goal_ = raw;
              }
              else {
                const word w   {deref(raw)};
                const word tag {detail::word_tag(w)};
                if (tag == detail::tag_ref) {
                  (void)raise("instantiation error: unbound goal");
                  break;
                }
                if (tag == detail::tag_int || tag == detail::tag_bigint) {
                  (void)raise("type error: callable expected, found " + format_word(w));
                  break;
                }
                dyn_goal_    = w;
                cut_barrier_ = height();
              }
              const int er {enter_loop(enter_mode::dyn, no_id)};
              if (er != 0) {
                return er > 0;
              }
              continue;
            }
          case detail::opcode::builtin_op:
            if (exec_builtin(static_cast<detail::builtin>(ins.aux), x[ins.a], x[ins.b]) == outcome::ok) {
              continue;
            }
            break;
          case detail::opcode::a_cmp_vars: {
              const auto b  {static_cast<detail::builtin>(ins.aux)};
              const word w0 {deref(x[ins.a])};
              const word w1 {deref(x[ins.b])};
              if (detail::word_tag(w0) == detail::tag_int && detail::word_tag(w1) == detail::tag_int) {
                if (eval_cmp(b, detail::decode_small_int(w0), detail::decode_small_int(w1))) {
                  continue;
                }
                break;
              }
              if (exec_builtin(b, w0, w1) == outcome::ok) {
                continue;
              }
              break;
            }
          case detail::opcode::a_cmp_vimm: {
              const auto b  {static_cast<detail::builtin>(ins.aux)};
              const word w0 {deref(x[ins.a])};
              const word cw {consts[ins.b]};
              if (detail::word_tag(w0) == detail::tag_int) {
                if (eval_cmp(b, detail::decode_small_int(w0), decode_int_any(cw))) {
                  continue;
                }
                break;
              }
              if (exec_builtin(b, w0, cw) == outcome::ok) {
                continue;
              }
              break;
            }
          case detail::opcode::a_is_add_imm: {
              const std::uint16_t src {static_cast<std::uint16_t>(ins.b >> 16U)};
              const std::int64_t  imm {static_cast<std::int16_t>(static_cast<std::uint16_t>(ins.b & 0xFFFFU))};
              const word          sw  {deref(x[src])};
              std::int64_t        val {0};
              if (detail::word_tag(sw) == detail::tag_int) {
                val = detail::decode_small_int(sw) + imm;
              }
              else {
                if (eval_arith_word(sw) == outcome::error) {
                  break;
                }
                arith_vals_.push_back(imm);
                if (apply_arith_op(detail::arith::add, 2U) == outcome::error) {
                  break;
                }
                val = arith_vals_.back();
                arith_vals_.pop_back();
              }
              if (bind_arith_result(x, ins.a, ins.aux, val)) {
                continue;
              }
              break;
            }
          case detail::opcode::a_push_var: {
              const word w {deref(x[ins.a])};
              if (detail::word_tag(w) == detail::tag_int) {
                arith_vals_.push_back(detail::decode_small_int(w));
                continue;
              }
              if (eval_arith_word(w) == outcome::ok) {
                continue;
              }
              break;
            }
          case detail::opcode::a_push_const:
            arith_vals_.push_back(decode_int_any(consts[ins.b]));
            continue;
          case detail::opcode::a_op:
            if (apply_arith_op(static_cast<detail::arith>(ins.aux), static_cast<std::uint8_t>(ins.a))
                == outcome::ok) {
              continue;
            }
            break;
          case detail::opcode::a_is: {
              const std::int64_t val {arith_vals_.back()};
              arith_vals_.pop_back();
              if (bind_arith_result(x, ins.a, ins.aux, val)) {
                continue;
              }
              break;
            }
          default: { // a_cmp
              const std::int64_t v {arith_vals_.back()};
              arith_vals_.pop_back();
              const std::int64_t u {arith_vals_.back()};
              arith_vals_.pop_back();
              if (eval_cmp(static_cast<detail::builtin>(ins.aux), u, v)) {
                continue;
              }
              break;
            }
        }
        if (status_ == sld_status::error) {
          arith_vals_.clear();
          inferences_ = inf;
          return false;
        }
        const int fr {enter_loop(enter_mode::fail, no_id)};
        if (fr != 0) {
          return fr > 0;
        }
      }
    }

    //! \brief Formats a single runtime word in canonical syntax (for error messages).
    [[nodiscard]] constexpr std::string format_word(word w) const
    {
      std::vector<word> naming;
      return write_word(w, &naming);
    }

    //! \brief Writes `root` in canonical syntax, renaming unbound variables to `_0`, `_1`, … via `naming`.
    [[nodiscard]] constexpr std::string write_word(word               root,
                                                   std::vector<word>* naming) const
    {
      enum class step : std::uint8_t { term, list_rest, text, leave };
      struct item
      {
        step             what;
        word             w;
        std::string_view text;
      };
      std::string       out;
      std::vector<item> pending {{step::term, root, {}}};
      std::vector<bool> open;
      auto              enter = [&](std::uint32_t addr) {
                                  if (open.size() <= addr) {
                                    open.resize(static_cast<std::size_t>(addr) + 1U, false);
                                  }
                                  const bool was {open[addr]};
                                  open[addr] = true;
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
          open[detail::word_payload(it.w)] = false;
          continue;
        }
        const word x   {deref(it.w)};
        const word tag {detail::word_tag(x)};
        if (it.what == step::list_rest) {
          if (tag == detail::tag_list) {
            const std::uint32_t addr {detail::word_payload(x)};
            if (!enter(addr)) {
              out += "|...]";
              continue;
            }
            out += ',';
            pending.push_back({step::leave, x, {}});
            pending.push_back({step::list_rest, heap_[addr + 1U], {}});
            pending.push_back({step::term, heap_[addr], {}});
          }
          else if (x == detail::word_nil) {
            out += ']';
          }
          else {
            out += '|';
            pending.push_back({step::text, 0, "]"});
            pending.push_back({step::term, x, {}});
          }
          continue;
        }
        switch (tag) {
          case detail::tag_atom:
            detail::append_atom(out, symbol_name(detail::word_payload(x)));
            break;
          case detail::tag_int:
            detail::append_integer(out, detail::decode_small_int(x));
            break;
          case detail::tag_bigint:
            detail::append_integer(out, static_cast<std::int64_t>(heap_[detail::word_payload(x)]));
            break;
          case detail::tag_ref: {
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
              detail::append_integer(out, static_cast<std::int64_t>(index));
            }
            break;
          case detail::tag_list: {
              const std::uint32_t addr {detail::word_payload(x)};
              if (!enter(addr)) {
                out += "...";
                break;
              }
              out += '[';
              pending.push_back({step::leave, x, {}});
              pending.push_back({step::list_rest, heap_[addr + 1U], {}});
              pending.push_back({step::term, heap_[addr], {}});
              break;
            }
          default: { // tag_str
              const std::uint32_t addr {detail::word_payload(x)};
              if (!enter(addr)) {
                out += "...";
                break;
              }
              const word          fw {heap_[addr]};
              const symbol_id     sy {detail::functor_symbol(fw)};
              const std::uint32_t ar {detail::functor_arity(fw)};
              pending.push_back({step::leave, x, {}});
              detail::append_atom(out, symbol_name(sy));
              out += '(';
              pending.push_back({step::text, 0, ")"});
              for (std::uint32_t k {ar}; k > 0; --k) {
                pending.push_back({step::term, heap_[addr + k], {}});
                if (k > 1U) {
                  pending.push_back({step::text, 0, ","});
                }
              }
              break;
            }
        }
      }
      return out;
    }

    [[nodiscard]] constexpr sld_answer answer() const
    {
      sld_answer        out;
      std::vector<word> naming;
      for (const auto& [name, w] : query_vars_) {
        out.bindings.push_back({name, write_word(w, &naming)});
      }
      if (options_.structured) {
        out.structured.emplace();
        std::vector<std::pair<word, term_id>> variables;
        for (const auto& [name, w] : query_vars_) {
          out.structured->values.push_back(copy_out(w, out.structured->store, variables));
        }
      }
      return out;
    }

    /*!
     * \brief A copy of `root` as bound, into `into`: each free variable copied once (in `variables`, from the engine's
     *        to the copy's), named `_0`, `_1`, … by first occurrence; a cycle closes on the atom `...`.
     */
    [[nodiscard]] constexpr term_id copy_out(word                                   root,
                                             term_store&                            into,
                                             std::vector<std::pair<word, term_id>>& variables) const
    {
      struct item
      {
        word w;
        bool expanded;
      };
      std::vector<item>    pending {{root, false}};
      std::vector<term_id> results;
      std::vector<bool>    open;
      while (!pending.empty()) {
        const item it {pending.back()};
        pending.pop_back();
        if (it.expanded) {
          const std::uint32_t addr {detail::word_payload(it.w)};
          open[addr] = false;
          if (detail::word_tag(it.w) == detail::tag_list) {
            const std::size_t first {results.size() - 2U};
            const term_id     c     {into.compound(term_store::dot_symbol,
                                                   std::span<const term_id> {results}.subspan(first))};
            results.resize(first);
            results.push_back(c);
          }
          else {
            const word          fw    {heap_[addr]};
            const std::uint32_t ar    {detail::functor_arity(fw)};
            const std::size_t   first {results.size() - ar};
            const term_id       c     {into.compound(symbol_name(detail::functor_symbol(fw)),
                                                     std::span<const term_id> {results}.subspan(first))};
            results.resize(first);
            results.push_back(c);
          }
          continue;
        }
        const word x   {deref(it.w)};
        const word tag {detail::word_tag(x)};
        switch (tag) {
          case detail::tag_atom:
            results.push_back(into.atom(symbol_name(detail::word_payload(x))));
            break;
          case detail::tag_int:
            results.push_back(into.integer(detail::decode_small_int(x)));
            break;
          case detail::tag_bigint:
            results.push_back(into.integer(static_cast<std::int64_t>(heap_[detail::word_payload(x)])));
            break;
          case detail::tag_ref: {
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
          case detail::tag_list: {
              const std::uint32_t addr {detail::word_payload(x)};
              if (open.size() <= addr) {
                open.resize(static_cast<std::size_t>(addr) + 1U, false);
              }
              if (open[addr]) {
                results.push_back(into.atom("..."));
                break;
              }
              open[addr] = true;
              pending.push_back({x, true});
              pending.push_back({heap_[addr + 1U], false});
              pending.push_back({heap_[addr], false});
              break;
            }
          default: { // tag_str
              const std::uint32_t addr {detail::word_payload(x)};
              if (open.size() <= addr) {
                open.resize(static_cast<std::size_t>(addr) + 1U, false);
              }
              if (open[addr]) {
                results.push_back(into.atom("..."));
                break;
              }
              open[addr] = true;
              const std::uint32_t ar {detail::functor_arity(heap_[addr])};
              pending.push_back({x, true});
              for (std::uint32_t k {ar}; k > 0; --k) {
                pending.push_back({heap_[addr + k], false});
              }
              break;
            }
        }
      }
      return results.back();
    }

    const program*                            program_;
    sld_options                               options_;
    std::vector<std::string>                  extra_symbols_;
    std::vector<detail::instr>                query_code_;
    std::vector<word>                         query_consts_;
    detail::fast_stack<word>                  heap_;
    detail::fast_stack<std::uint32_t>         trail_;
    std::vector<word>                         x_;
    std::vector<word>                         shallow_args_;
    detail::fast_stack<word>                  env_stack_;
    detail::fast_stack<cont_frame>            cont_stack_;
    detail::fast_stack<word>                  cp_args_;
    detail::fast_stack<choicepoint>           choicepoints_;
    std::vector<std::pair<word, word>>        unify_pairs_;
    std::vector<word>                         occurs_walk_;
    std::vector<arith_item>                   arith_pending_;
    std::vector<std::int64_t>                 arith_vals_;
    std::vector<std::pair<std::string, word>> query_vars_;
    std::uint32_t                             pc_             {0};
    std::uint32_t                             cur_cont_       {no_id};
    std::uint32_t                             cut_barrier_    {0};
    std::uint32_t                             hb_             {0};
    std::uint32_t                             pending_clause_ {no_id};
    std::uint32_t                             shallow_pred_   {no_id};
    std::uint32_t                             shallow_next_   {0};
    std::uint32_t                             shallow_end_    {0};
    std::uint32_t                             shallow_heap_   {0};
    std::uint32_t                             shallow_trail_  {0};
    std::uint16_t                             shallow_arity_  {0};
    std::uint16_t                             var_base_       {0};
    bool                                      shallow_        {false};
    bool                                      in_query_       {true};
    bool                                      proceed_now_    {false};
    word                                      dyn_goal_       {detail::no_word};
    sld_status                                status_         {sld_status::running};
    std::size_t                               pause_at_       {std::numeric_limits<std::size_t>::max()};
    std::size_t                               inferences_     {0};
    std::size_t                               answers_        {0};
    bool                                      answered_       {false};
    std::string                               message_;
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

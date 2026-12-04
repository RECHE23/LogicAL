/*!
 * \file propositional.hpp
 * \brief Propositional logic: formulas over named variables (constants, not, and, or, implies, iff, xor), a parser
 *        and a printer, evaluation, negation normal form, simplification, truth tables, model counting,
 *        equivalence, and conversion to conjunctive normal form, by distribution or by Tseitin's encoding, as plain
 *        clause lists in DIMACS convention.
 *
 *        Its one key idea: a formula is a hash-consed DAG whose nodes are numbered children first, so every
 *        bottom-up algorithm (evaluation, normal forms, the encodings) is one pass over a vector in index order,
 *        with no recursion, and structurally equal subformulas share one node, which keeps negation normal form
 *        and Tseitin's encoding linear in the size of the DAG. Truth tables are computed 64 assignments at a time,
 *        one machine word per node.
 */
#ifndef LOGICAL_LOGIC_PROPOSITIONAL_HPP
#define LOGICAL_LOGIC_PROPOSITIONAL_HPP

#include "../core/bitset.hpp"
#include "parser.hpp"
#include "term.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical::logic {

  //! \brief The connective of a formula node.
  enum class prop_op : std::uint8_t
  {
    constant_false, //!< ⊥.
    constant_true,  //!< ⊤.
    variable,       //!< A variable; `left` is its index.
    negation,       //!< ¬left.
    conjunction,    //!< left ∧ right.
    disjunction,    //!< left ∨ right.
    implication,    //!< left → right.
    equivalence,    //!< left ↔ right.
    exclusive_or    //!< left ⊕ right.
  };

  /*!
   * \brief A formula in conjunctive normal form, as plain clause lists: variable `i` (from 0) of the source is the
   *        positive literal `i + 1` and the negative literal `-(i + 1)` (DIMACS convention).
   */
  struct cnf
  {
    std::uint32_t                          variable_count {0}; //!< The variables, numbered 1 … variable_count.
    std::vector<std::vector<std::int32_t>> clauses;            //!< The clauses; an empty one is false.

    /*!
     * \brief The CNF in DIMACS text: a `p cnf` header, then each clause ended by `0`.
     */
    [[nodiscard]] constexpr std::string to_dimacs() const
    {
      std::string out {"p cnf "};
      detail::append_integer(out, variable_count);
      out += ' ';
      detail::append_integer(out, static_cast<std::int64_t>(clauses.size()));
      out += '\n';
      for (const auto& clause : clauses) {
        for (const std::int32_t lit : clause) {
          detail::append_integer(out, lit);
          out += ' ';
        }
        out += "0\n";
      }
      return out;
    }

    /*!
     * \brief Whether `assignment` (value of variable `i + 1` at index `i`) satisfies every clause.
     * \throws std::invalid_argument When `assignment` does not have `variable_count` values, or a literal is out of
     *         range.
     */
    [[nodiscard]] constexpr bool evaluate(const std::vector<bool>& assignment) const
    {
      if (assignment.size() != variable_count) {
        throw std::invalid_argument("logical::logic::cnf: assignment of the wrong size");
      }
      for (const auto& clause : clauses) {
        bool satisfied {false};
        for (const std::int32_t lit : clause) {
          const std::uint32_t v {literal_variable(lit)};
          satisfied = satisfied || assignment[v - 1] == (lit > 0);
        }
        if (!satisfied) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief The number of satisfying assignments, by enumeration.
     * \throws std::length_error When there are more than 30 variables.
     * \throws std::invalid_argument When a literal is out of range.
     */
    [[nodiscard]] constexpr std::uint64_t model_count() const
    {
      return enumerate(false);
    }

    /*!
     * \brief Whether some assignment satisfies every clause, by enumeration (stopping at the first model).
     * \throws std::length_error When there are more than 30 variables.
     * \throws std::invalid_argument When a literal is out of range.
     */
    [[nodiscard]] constexpr bool satisfiable() const
    {
      return enumerate(true) != 0;
    }

  private:

    [[nodiscard]] constexpr std::uint32_t literal_variable(std::int32_t lit) const
    {
      const std::int64_t wide {lit};
      const std::int64_t v    {wide < 0 ? -wide : wide};
      if (v == 0 || std::cmp_greater(v, variable_count)) {
        throw std::invalid_argument("logical::logic::cnf: literal out of range");
      }
      return static_cast<std::uint32_t>(v);
    }

    //! \brief The models, 64 assignments per word (assignment k gives variable i the bit i of k).
    [[nodiscard]] constexpr std::uint64_t enumerate(bool stop_at_first) const;
  };

  namespace detail {

    //! \brief The word of variable `i` in block `block` of 64 consecutive assignments.
    [[nodiscard]] constexpr std::uint64_t variable_word(std::uint32_t i,
                                                        std::uint64_t block) noexcept
    {
      constexpr std::uint64_t low[6] {0xAAAAAAAAAAAAAAAAULL, 0xCCCCCCCCCCCCCCCCULL, 0xF0F0F0F0F0F0F0F0ULL,
                                      0xFF00FF00FF00FF00ULL, 0xFFFF0000FFFF0000ULL, 0xFFFFFFFF00000000ULL};
      if (i < 6) {
        return low[i];
      }
      return ((block >> (i - 6)) & 1U) != 0 ? ~std::uint64_t {0} : 0;
    }

    //! \brief The mask of the valid assignments of a block when there are `n` variables.
    [[nodiscard]] constexpr std::uint64_t block_mask(std::uint32_t n) noexcept
    {
      return n >= 6 ? ~std::uint64_t {0} : (std::uint64_t {1} << (std::uint64_t {1} << n)) - 1;
    }
  } // namespace detail

  constexpr std::uint64_t cnf::enumerate(bool stop_at_first) const
  {
    if (variable_count > 30) {
      throw std::length_error("logical::logic::cnf: too many variables to enumerate");
    }
    for (const auto& clause : clauses) {
      for (const std::int32_t lit : clause) {
        (void)literal_variable(lit);
      }
    }
    const std::uint64_t blocks {variable_count <= 6 ? 1 : std::uint64_t {1} << (variable_count - 6)};
    const std::uint64_t mask   {detail::block_mask(variable_count)};
    std::uint64_t       count  {0};
    for (std::uint64_t b {0}; b < blocks; ++b) {
      std::uint64_t word {mask};
      for (const auto& clause : clauses) {
        std::uint64_t any {0};
        for (const std::int32_t lit : clause) {
          const std::uint64_t w {detail::variable_word(literal_variable(lit) - 1, b)};
          any |= lit > 0 ? w : ~w;
        }
        word &= any;
        if (word == 0) {
          break;
        }
      }
      count += static_cast<std::uint64_t>(std::popcount(word));
      if (stop_at_first && count != 0) {
        return count;
      }
    }
    return count;
  }

  namespace detail {
    class formula_reader;
  } // namespace detail

  /*!
   * \brief A propositional formula: a hash-consed DAG of nodes over a list of named variables.
   *
   *        The variables are those the formula was built with, numbered in order of first appearance; they define
   *        the assignments of `evaluate` and the truth table, even if a transformation removes a variable's last
   *        occurrence. Combining two formulas merges their variables by name, the left operand's first.
   */
  class formula
  {
  public:

    //! \brief A node: its connective and its operands (node ids, or the variable's index).
    struct node
    {
      prop_op       op    {prop_op::constant_false}; //!< The connective.
      std::uint32_t left  {0};                       //!< The first operand, or the variable's index.
      std::uint32_t right {0};                       //!< The second operand of a binary connective.

      [[nodiscard]] friend constexpr bool operator==(const node&,
                                                     const node&) noexcept = default;
    };

  private:

    /*!
     * \brief Enumerates the assignments 64 at a time, one word per node: counts the models, sets them in `table`
     *        when given, and stops at the first block holding one when `stop_at_first`.
     */
    constexpr std::uint64_t scan(dynamic_bitset* table,
                                 bool            stop_at_first) const
    {
      const auto n {static_cast<std::uint32_t>(names_.size())};
      if (n > 30) {
        throw std::length_error("logical::logic::formula: too many variables to enumerate");
      }
      const std::vector<std::uint32_t> order  {reachable()};
      std::vector<std::uint64_t>       word(nodes_.size(), 0);
      const std::uint64_t              blocks {n <= 6 ? 1 : std::uint64_t {1} << (n - 6)};
      const std::uint64_t              mask   {detail::block_mask(n)};
      std::uint64_t                    count  {0};
      for (std::uint64_t b {0}; b < blocks; ++b) {
        for (const std::uint32_t k : order) {
          const node&   x {nodes_[k]};
          std::uint64_t w {0};
          switch (x.op) {
            case prop_op::constant_false:
              break;
            case prop_op::constant_true:
              w = ~std::uint64_t {0};
              break;
            case prop_op::variable:
              w = detail::variable_word(x.left, b);
              break;
            case prop_op::negation:
              w = ~word[x.left];
              break;
            default:
              w = apply_word(x.op, word[x.left], word[x.right]);
              break;
          }
          word[k] = w;
        }
        std::uint64_t models {word[root_] & mask};
        count += static_cast<std::uint64_t>(std::popcount(models));
        if (stop_at_first && count != 0) {
          return count;
        }
        while (table != nullptr && models != 0) {
          table->set(static_cast<std::size_t>((b * 64) + static_cast<std::uint64_t>(std::countr_zero(models))));
          models &= models - 1;
        }
      }
      return count;
    }

  public:

    //! \brief The constant false.
    constexpr formula() : root_ {make(prop_op::constant_false, 0, 0)}
    {}

    //! \brief The constant `value`.
    [[nodiscard]] static constexpr formula constant(bool value)
    {
      formula f;
      f.root_ = f.make(value ? prop_op::constant_true : prop_op::constant_false, 0, 0);
      return f;
    }

    /*!
     * \brief The variable `name`.
     * \throws std::invalid_argument When `name` is not an identifier (a letter or `_`, then letters, digits, `_`) or is
     *         `true` or `false`.
     */
    [[nodiscard]] static constexpr formula variable(std::string_view name)
    {
      if (!is_identifier(name)) {
        throw std::invalid_argument("logical::logic::formula: invalid variable name");
      }
      formula f;
      f.root_ = f.make(prop_op::variable, f.names_.intern(name), 0);
      return f;
    }

    /*!
     * \brief Reads a formula. Connectives, loosest first: `<->` (also `<=>`, left-associative), `->` (also `=>`,
     *        right-associative), `|` (also `||`, `\/`), `^` (exclusive or), `&` (also `&&`, `/\`), and the prefix
     *        `!` (also `~`); constants `true`, `false`, `1`, `0`; variables are identifiers; parentheses group.
     *        Reading is linear in the text, its nesting bounded by memory alone.
     * \throws parse_error On a syntax error.
     */
    [[nodiscard]] static constexpr formula parse(std::string_view text);

    //! \brief ¬a.
    [[nodiscard]] friend constexpr formula operator!(const formula& a)
    {
      return a.unary(prop_op::negation);
    }

    //! \brief a ∧ b.
    [[nodiscard]] friend constexpr formula operator&(formula        a,
                                                     const formula& b)
    {
      return combine(prop_op::conjunction, std::move(a), b);
    }

    //! \brief a ∨ b.
    [[nodiscard]] friend constexpr formula operator|(formula        a,
                                                     const formula& b)
    {
      return combine(prop_op::disjunction, std::move(a), b);
    }

    //! \brief a ⊕ b.
    [[nodiscard]] friend constexpr formula operator^(formula        a,
                                                     const formula& b)
    {
      return combine(prop_op::exclusive_or, std::move(a), b);
    }

    //! \brief a → b.
    [[nodiscard]] friend constexpr formula implies(formula        a,
                                                   const formula& b)
    {
      return combine(prop_op::implication, std::move(a), b);
    }

    //! \brief a ↔ b.
    [[nodiscard]] friend constexpr formula iff(formula        a,
                                               const formula& b)
    {
      return combine(prop_op::equivalence, std::move(a), b);
    }

    //! \brief The number of variables.
    [[nodiscard]] constexpr std::size_t variable_count() const noexcept
    {
      return names_.size();
    }

    /*!
     * \brief The name of variable `i`.
     * \throws std::out_of_range When there is no such variable.
     */
    [[nodiscard]] constexpr const std::string& variable_name(std::size_t i) const
    {
      if (i >= names_.size()) {
        throw std::out_of_range("logical::logic::formula: no such variable");
      }
      return names_.name(static_cast<symbol_id>(i));
    }

    //! \brief The root node's id.
    [[nodiscard]] constexpr std::uint32_t root() const noexcept
    {
      return root_;
    }

    //! \brief The nodes; every node's operands have smaller ids. Some may be unreachable from the root.
    [[nodiscard]] constexpr std::span<const node> nodes() const noexcept
    {
      return nodes_;
    }

    //! \brief The number of nodes reachable from the root (the size of the DAG).
    [[nodiscard]] constexpr std::size_t size() const
    {
      return reachable().size();
    }

    //! \brief Whether the two formulas are the same DAG over the same variables (syntactic identity).
    [[nodiscard]] friend constexpr bool operator==(const formula& a,
                                                   const formula& b)
    {
      return a.variable_count() == b.variable_count() && a.to_string() == b.to_string()
             && a.same_names(b);
    }

    /*!
     * \brief The formula in the syntax `parse` reads, with as few parentheses as reading it back needs.
     */
    [[nodiscard]] constexpr std::string to_string() const;

    /*!
     * \brief The truth value under `assignment` (the value of variable `i` at index `i`).
     * \throws std::invalid_argument When `assignment` does not have `variable_count()` values.
     */
    [[nodiscard]] constexpr bool evaluate(const std::vector<bool>& assignment) const
    {
      if (assignment.size() != names_.size()) {
        throw std::invalid_argument("logical::logic::formula: assignment of the wrong size");
      }
      std::vector<bool> value(nodes_.size(), false);
      for (const std::uint32_t k : reachable()) {
        const node& n {nodes_[k]};
        bool        v {false};
        switch (n.op) {
          case prop_op::constant_false:
            break;
          case prop_op::constant_true:
            v = true;
            break;
          case prop_op::variable:
            v = assignment[n.left];
            break;
          case prop_op::negation:
            v = !value[n.left];
            break;
          default:
            v = apply(n.op, value[n.left], value[n.right]);
            break;
        }
        value[k] = v;
      }
      return value[root_];
    }

    /*!
     * \brief The truth table: bit `k` is the value under the assignment giving variable `i` the bit `i` of `k`.
     * \throws std::length_error When there are more than 24 variables.
     */
    [[nodiscard]] constexpr dynamic_bitset truth_table() const
    {
      if (names_.size() > 24) {
        throw std::length_error("logical::logic::formula: too many variables for a truth table");
      }
      dynamic_bitset table(std::size_t {1} << names_.size());
      (void)scan(&table, false);
      return table;
    }

    /*!
     * \brief The number of satisfying assignments of its variables.
     * \throws std::length_error When there are more than 30 variables.
     */
    [[nodiscard]] constexpr std::uint64_t model_count() const
    {
      return scan(nullptr, false);
    }

    /*!
     * \brief Whether some assignment makes it true, by enumeration.
     * \throws std::length_error When there are more than 30 variables.
     */
    [[nodiscard]] constexpr bool satisfiable() const
    {
      return scan(nullptr, true) != 0;
    }

    /*!
     * \brief Whether every assignment makes it true, by enumeration.
     * \throws std::length_error When there are more than 30 variables.
     */
    [[nodiscard]] constexpr bool tautology() const
    {
      return !(!*this).satisfiable();
    }

    /*!
     * \brief Whether `a` and `b` agree under every assignment of their variables (merged by name), by enumeration.
     * \throws std::length_error When they have more than 30 variables together.
     */
    [[nodiscard]] friend constexpr bool equivalent(const formula& a,
                                                   const formula& b)
    {
      return iff(a, b).tautology();
    }

    /*!
     * \brief The negation normal form: only ∧, ∨, constants, variables and negated variables, equivalent to it.
     *        Implications, equivalences and exclusive ors are expanded; shared subformulas keep the result linear in
     *        the size of the DAG (an equivalence is needed in both polarities, so at most twice it).
     */
    [[nodiscard]] constexpr formula nnf() const;

    /*!
     * \brief An equivalent formula with no constant (unless it is one), no double negation, and none of `x ∧ x`,
     *        `x ∧ ¬x`, `x ∨ x`, `x ∨ ¬x`, `x ⊕ x`, `x → x`, `x ↔ x` (and their variants with a negated operand),
     *        rewritten bottom up.
     */
    [[nodiscard]] constexpr formula simplify() const;

    /*!
     * \brief An equivalent CNF over its variables, by negation normal form and distribution, with tautological
     *        clauses dropped, literals sorted and duplicates removed. Its size can be exponential.
     * \param max_clauses The most clauses an intermediate or final result may have.
     * \throws std::length_error When it would exceed `max_clauses`.
     */
    [[nodiscard]] constexpr cnf     to_cnf(std::size_t max_clauses = 1'000'000) const;

    /*!
     * \brief Tseitin's encoding: a CNF over its variables (1 … n) and one new variable per connective of the
     *        simplified DAG (n + 1 …), each defined equivalent to its subformula. Its models restricted to the first
     *        n variables are exactly the formula's, each extended in exactly one way, so the model count is
     *        preserved; it is linear in the size of the DAG.
     */
    [[nodiscard]] constexpr cnf     tseitin() const;

  private:

    [[nodiscard]] static constexpr bool apply(prop_op op,
                                              bool    a,
                                              bool    b) noexcept
    {
      switch (op) {
        case prop_op::conjunction:
          return a && b;
        case prop_op::disjunction:
          return a || b;
        case prop_op::implication:
          return !a || b;
        case prop_op::equivalence:
          return a == b;
        default: // exclusive_or
          return a != b;
      }
    }

    [[nodiscard]] static constexpr std::uint64_t apply_word(prop_op       op,
                                                            std::uint64_t a,
                                                            std::uint64_t b) noexcept
    {
      switch (op) {
        case prop_op::conjunction:
          return a & b;
        case prop_op::disjunction:
          return a | b;
        case prop_op::implication:
          return ~a | b;
        case prop_op::equivalence:
          return ~(a ^ b);
        default: // exclusive_or
          return a ^ b;
      }
    }

    [[nodiscard]] static constexpr bool is_identifier(std::string_view name) noexcept
    {
      if (name.empty() || detail::is_digit(name.front()) || name == "true" || name == "false") {
        return false;
      }
      return std::ranges::all_of(name, [](char c) { return detail::is_alnum(c); });
    }

    [[nodiscard]] constexpr bool same_names(const formula& b) const
    {
      for (std::size_t i {0}; i < names_.size(); ++i) {
        if (variable_name(i) != b.variable_name(i)) {
          return false;
        }
      }
      return true;
    }

    [[nodiscard]] static constexpr std::uint64_t hash(prop_op       op,
                                                      std::uint32_t a,
                                                      std::uint32_t b) noexcept
    {
      std::uint64_t h {(static_cast<std::uint64_t>(op) << 56U) ^ (static_cast<std::uint64_t>(a) << 28U) ^ b};
      h ^= h >> 33U;
      h *= 0xFF51AFD7ED558CCDULL;
      h ^= h >> 33U;
      return h;
    }

    //! \brief The node `op(a, b)`, shared with an equal one if it exists.
    constexpr std::uint32_t make(prop_op       op,
                                 std::uint32_t a,
                                 std::uint32_t b)
    {
      if (op == prop_op::constant_false || op == prop_op::constant_true) {
        a = 0;
        b = 0;
      }
      else if (op == prop_op::variable || op == prop_op::negation) {
        b = 0;
      }
      if (2 * (nodes_.size() + 1) > table_.size()) {
        table_.assign(std::max<std::size_t>(16, 2 * table_.size()), no_id);
        for (std::size_t k {0}; k < nodes_.size(); ++k) {
          table_[slot(nodes_[k])] = static_cast<std::uint32_t>(k);
        }
      }
      const node        n {.op = op, .left = a, .right = b};
      const std::size_t s {slot(n)};
      if (table_[s] != no_id) {
        return table_[s];
      }
      nodes_.push_back(n);
      table_[s] = static_cast<std::uint32_t>(nodes_.size() - 1);
      return table_[s];
    }

    //! \brief The slot of `n` in the hash table, or the empty slot where it would go.
    [[nodiscard]] constexpr std::size_t slot(const node& n) const
    {
      const std::size_t mask {table_.size() - 1};
      std::size_t       s    {static_cast<std::size_t>(hash(n.op, n.left, n.right)) & mask};
      while (table_[s] != no_id && nodes_[table_[s]] != n) {
        s = (s + 1) & mask;
      }
      return s;
    }

    //! \brief The ids of the nodes reachable from the root, in increasing order (children first).
    [[nodiscard]] constexpr std::vector<std::uint32_t> reachable() const
    {
      std::vector<bool> mark(nodes_.size(), false);
      mark[root_] = true;
      for (std::size_t k {nodes_.size()}; k > 0; --k) {
        const node& n {nodes_[k - 1]};
        if (!mark[k - 1]) {
          continue;
        }
        if (n.op >= prop_op::negation) {
          mark[n.left] = true;
        }
        if (n.op >= prop_op::conjunction) {
          mark[n.right] = true;
        }
      }
      std::vector<std::uint32_t> out;
      for (std::size_t k {0}; k < nodes_.size(); ++k) {
        if (mark[k]) {
          out.push_back(static_cast<std::uint32_t>(k));
        }
      }
      return out;
    }

    //! \brief A formula with the same variables and no node: the start of a transformation.
    [[nodiscard]] constexpr formula empty_like() const
    {
      formula f;
      f.names_ = names_;
      return f;
    }

    [[nodiscard]] constexpr formula unary(prop_op op) const
    {
      formula f {*this};
      f.root_ = f.make(op, root_, 0);
      return f;
    }

    //! \brief Copies the nodes of `b` reachable from its root into this formula, merging variables by name;
    //!        returns the image of its root.
    constexpr std::uint32_t import(const formula& b)
    {
      std::vector<std::uint32_t> image(b.nodes_.size(), 0);
      for (const std::uint32_t k : b.reachable()) {
        const node& n {b.nodes_[k]};
        switch (n.op) {
          case prop_op::constant_false:
          case prop_op::constant_true:
            image[k] = make(n.op, 0, 0);
            break;
          case prop_op::variable:
            image[k] = make(n.op, names_.intern(b.variable_name(n.left)), 0);
            break;
          case prop_op::negation:
            image[k] = make(n.op, image[n.left], 0);
            break;
          default:
            image[k] = make(n.op, image[n.left], image[n.right]);
            break;
        }
      }
      return image[b.root_];
    }

    //! \brief `op(a, b)`, built in `a`'s nodes: an operand passed as an rvalue (`std::move(f) & g`) is extended
    //!        in place, so building a formula operand by operand costs the size of what is added.
    [[nodiscard]] static constexpr formula combine(prop_op        op,
                                                   formula        a,
                                                   const formula& b)
    {
      const std::uint32_t left  {a.root_};
      const std::uint32_t right {a.import(b)};
      a.root_ = a.make(op, left, right);
      return a;
    }

    friend class detail::formula_reader;

    symbol_table               names_;
    std::vector<node>          nodes_;
    std::vector<std::uint32_t> table_;
    std::uint32_t              root_ {0};
  };

  namespace detail {

    //! \brief The reader behind `formula::parse`: operator precedence with stacks of its own, every node made
    //!        once in the formula being read.
    class formula_reader
    {
    public:

      constexpr explicit formula_reader(std::string_view text) : text_ {text}
      {}

      constexpr formula read()
      {
        bool operand {true}; // whether an operand is expected next
        while (true) {
          skip();
          if (operand) {
            if (accept("!") || accept("~")) {
              operators_.push_back({.op = prop_op::negation, .strength = 6});
            }
            else if (accept("(")) {
              operators_.push_back({.op = prop_op::constant_false, .strength = 0}); // a parenthesis
            }
            else {
              operands_.push_back(word());
              operand = false;
            }
            continue;
          }
          const binary b {binary_operator()};
          if (b.strength != 0) {
            // Reduce what binds tighter, and what binds as tightly and groups to the left.
            while (!operators_.empty() && operators_.back().strength != 0
                   && (operators_.back().strength > b.strength
                       || (operators_.back().strength == b.strength && b.op != prop_op::implication))) {
              reduce();
            }
            operators_.push_back(b);
            operand = true;
            continue;
          }
          if (accept(")")) {
            close();
            continue;
          }
          break; // the formula is complete
        }
        if (pos_ != text_.size()) {
          fail("unexpected text after the formula");
        }
        while (!operators_.empty()) {
          if (operators_.back().strength == 0) {
            fail("expected ')'");
          }
          reduce();
        }
        f_.root_ = operands_.back();
        return std::move(f_);
      }

    private:

      //! \brief An operator on the stack; strength 0 marks an open parenthesis.
      struct binary
      {
        prop_op op       {prop_op::constant_false};
        int     strength {0};
      };

      constexpr void skip()
      {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n'
                                       || text_[pos_] == '\r')) {
          if (text_[pos_] == '\n') {
            ++line_;
            line_start_ = pos_ + 1;
          }
          ++pos_;
        }
      }

      //! \brief Consumes `token` if it comes next.
      constexpr bool accept(std::string_view token)
      {
        if (text_.substr(pos_, token.size()) == token) {
          pos_ += token.size();
          return true;
        }
        return false;
      }

      [[noreturn]] void fail(const std::string& message) const
      {
        throw parse_error(message, line_, pos_ - line_start_ + 1);
      }

      //! \brief The binary connective that comes next, consumed, or one of strength 0 when none does.
      constexpr binary binary_operator()
      {
        if (accept("<->") || accept("<=>")) {
          return {.op = prop_op::equivalence, .strength = 1};
        }
        if (accept("->") || accept("=>")) {
          return {.op = prop_op::implication, .strength = 2};
        }
        if (accept("||") || accept("|") || accept("\\/")) {
          return {.op = prop_op::disjunction, .strength = 3};
        }
        if (accept("^")) {
          return {.op = prop_op::exclusive_or, .strength = 4};
        }
        if (accept("&&") || accept("&") || accept("/\\")) {
          return {.op = prop_op::conjunction, .strength = 5};
        }
        return {};
      }

      //! \brief A constant or a variable, made a node.
      constexpr std::uint32_t word()
      {
        const std::size_t start {pos_};
        while (pos_ < text_.size() && is_alnum(text_[pos_])) {
          ++pos_;
        }
        const std::string_view w {text_.substr(start, pos_ - start)};
        if (w == "true" || w == "1" || w == "false" || w == "0") {
          const bool value {w == "true" || w == "1"};
          return f_.make(value ? prop_op::constant_true : prop_op::constant_false, 0, 0);
        }
        if (w.empty() || is_digit(w.front())) {
          pos_ = start;
          fail(w.empty() ? "expected a formula" : "invalid variable name");
        }
        return f_.make(prop_op::variable, f_.names_.intern(w), 0);
      }

      //! \brief Applies the operator on top of the stack to its operands.
      constexpr void reduce()
      {
        const binary b            {operators_.back()};
        operators_.pop_back();
        const std::uint32_t right {operands_.back()};
        operands_.pop_back();
        if (b.op == prop_op::negation) {
          operands_.push_back(f_.make(prop_op::negation, right, 0));
          return;
        }
        operands_.back() = f_.make(b.op, operands_.back(), right);
      }

      //! \brief A closing parenthesis: reduces down to its opening one, which must be there.
      constexpr void close()
      {
        while (!operators_.empty() && operators_.back().strength != 0) {
          reduce();
        }
        if (operators_.empty()) {
          --pos_;
          fail("unexpected text after the formula");
        }
        operators_.pop_back();
      }

      std::string_view           text_;
      std::size_t                pos_        {0};
      std::size_t                line_       {1};
      std::size_t                line_start_ {0};
      formula                    f_;
      std::vector<binary>        operators_;
      std::vector<std::uint32_t> operands_;
    };
  } // namespace detail

  constexpr formula formula::parse(std::string_view text)
  {
    return detail::formula_reader {text}.read();
  }

  constexpr std::string formula::to_string() const
  {
    // Binding strength: the higher, the tighter. A child is parenthesised when it binds more loosely than its
    // position allows; same-strength operands are parenthesised on the side the reader would not group them.
    auto strength = [](prop_op op) {
                      switch (op) {
                        case prop_op::equivalence:
                          return 1;
                        case prop_op::implication:
                          return 2;
                        case prop_op::disjunction:
                          return 3;
                        case prop_op::exclusive_or:
                          return 4;
                        case prop_op::conjunction:
                          return 5;
                        case prop_op::negation:
                          return 6;
                        default:
                          return 7;
                      }
                    };
    struct item
    {
      std::uint32_t    id;
      int              min_strength;
      std::string_view text; //!< When not empty, literal text to emit instead of a node.
    };
    std::string       out;
    std::vector<item> pending {{root_, 0, {}}};
    while (!pending.empty()) {
      const item it {pending.back()};
      pending.pop_back();
      if (!it.text.empty()) {
        out += it.text;
        continue;
      }
      const node& n     {nodes_[it.id]};
      const int   s     {strength(n.op)};
      const bool  paren {s < it.min_strength};
      if (paren) {
        out += '(';
        pending.push_back({0, 0, ")"});
      }
      switch (n.op) {
        case prop_op::constant_false:
          out += "false";
          break;
        case prop_op::constant_true:
          out += "true";
          break;
        case prop_op::variable:
          out += names_.name(n.left);
          break;
        case prop_op::negation:
          out += '!';
          pending.push_back({n.left, 6, {}});
          break;
        default: {
            std::string_view symbol {" <-> "};
            switch (n.op) {
              case prop_op::implication:
                symbol = " -> ";
                break;
              case prop_op::disjunction:
                symbol = " | ";
                break;
              case prop_op::exclusive_or:
                symbol = " ^ ";
                break;
              case prop_op::conjunction:
                symbol = " & ";
                break;
              default:
                break;
            }
            const bool right_assoc {n.op == prop_op::implication};
            pending.push_back({n.right, right_assoc ? s : s + 1, {}});
            pending.push_back({0, 0, symbol});
            pending.push_back({n.left, right_assoc ? s + 1 : s, {}});
            break;
          }
      }
    }
    return out;
  }

  constexpr formula formula::nnf() const
  {
    formula                    f {empty_like()};
    std::vector<std::uint32_t> pos(nodes_.size(), 0);
    std::vector<std::uint32_t> neg(nodes_.size(), 0);
    for (const std::uint32_t k : reachable()) {
      const node&         n  {nodes_[k]};
      const std::uint32_t pa {n.op >= prop_op::negation ? pos[n.left] : 0};
      const std::uint32_t na {n.op >= prop_op::negation ? neg[n.left] : 0};
      const std::uint32_t pb {n.op >= prop_op::conjunction ? pos[n.right] : 0};
      const std::uint32_t nb {n.op >= prop_op::conjunction ? neg[n.right] : 0};
      switch (n.op) {
        case prop_op::constant_false:
        case prop_op::constant_true: {
            const bool value {n.op == prop_op::constant_true};
            pos[k] = f.make(value ? prop_op::constant_true : prop_op::constant_false, 0, 0);
            neg[k] = f.make(value ? prop_op::constant_false : prop_op::constant_true, 0, 0);
            break;
          }
        case prop_op::variable:
          pos[k] = f.make(prop_op::variable, n.left, 0);
          neg[k] = f.make(prop_op::negation, pos[k], 0);
          break;
        case prop_op::negation:
          pos[k] = na;
          neg[k] = pa;
          break;
        case prop_op::conjunction:
          pos[k] = f.make(prop_op::conjunction, pa, pb);
          neg[k] = f.make(prop_op::disjunction, na, nb);
          break;
        case prop_op::disjunction:
          pos[k] = f.make(prop_op::disjunction, pa, pb);
          neg[k] = f.make(prop_op::conjunction, na, nb);
          break;
        case prop_op::implication:
          pos[k] = f.make(prop_op::disjunction, na, pb);
          neg[k] = f.make(prop_op::conjunction, pa, nb);
          break;
        default: { // equivalence or exclusive or
            const std::uint32_t same   {f.make(prop_op::disjunction, f.make(prop_op::conjunction, pa, pb),
                                               f.make(prop_op::conjunction, na, nb))};
            const std::uint32_t differ {f.make(prop_op::disjunction, f.make(prop_op::conjunction, pa, nb),
                                               f.make(prop_op::conjunction, na, pb))};
            pos[k] = n.op == prop_op::equivalence ? same : differ;
            neg[k] = n.op == prop_op::equivalence ? differ : same;
            break;
          }
      }
    }
    f.root_ = pos[root_];
    formula compact {empty_like()};
    compact.root_ = compact.import(f);
    return compact;
  }

  constexpr formula formula::simplify() const
  {
    formula                    f {empty_like()};
    const std::uint32_t        t {f.make(prop_op::constant_true, 0, 0)};
    const std::uint32_t        z {f.make(prop_op::constant_false, 0, 0)};
    std::vector<std::uint32_t> image(nodes_.size(), 0);
    auto                       negate = [&](std::uint32_t x) {
                                          const node& m {f.nodes_[x]};
                                          if (m.op == prop_op::negation) {
                                            return m.left;
                                          }
                                          if (m.op == prop_op::constant_true || m.op == prop_op::constant_false) {
                                            return m.op == prop_op::constant_true ? z : t;
                                          }
                                          return f.make(prop_op::negation, x, 0);
                                        };
    // Whether x and y are complementary: one is the negation of the other.
    auto opposite = [&](std::uint32_t x, std::uint32_t y) {
                      return (f.nodes_[x].op == prop_op::negation && f.nodes_[x].left == y)
                             || (f.nodes_[y].op == prop_op::negation && f.nodes_[y].left == x);
                    };
    // The rewrite of `op(a, b)`, its operands already simplified: the first rule that applies.
    auto simplified = [&](prop_op op, std::uint32_t a, std::uint32_t b) {
                        const bool same          {a == b};
                        const bool complementary {opposite(a, b)};
                        if (op == prop_op::conjunction) {
                          if (a == z || b == z || complementary) {
                            return z;
                          }
                          if (a == t) {
                            return b;
                          }
                          if (b == t || same) {
                            return a;
                          }
                        }
                        else if (op == prop_op::disjunction) {
                          if (a == t || b == t || complementary) {
                            return t;
                          }
                          if (a == z) {
                            return b;
                          }
                          if (b == z || same) {
                            return a;
                          }
                        }
                        else if (op == prop_op::implication) {
                          if (a == z || b == t || same) {
                            return t;
                          }
                          if (a == t || complementary) {
                            return b;
                          }
                          if (b == z) {
                            return negate(a);
                          }
                        }
                        else {
                          // Equivalence, or exclusive or: the negation of an equivalence.
                          const bool          equivalence {op == prop_op::equivalence};
                          const std::uint32_t yes         {equivalence ? t : z};
                          const std::uint32_t no          {equivalence ? z : t};
                          if (same || complementary) {
                            return same ? yes : no;
                          }
                          if (a == yes || b == yes) {
                            return a == yes ? b : a;
                          }
                          if (a == no || b == no) {
                            return negate(a == no ? b : a);
                          }
                        }
                        return f.make(op, a, b);
                      };
    for (const std::uint32_t k : reachable()) {
      const node& n {nodes_[k]};
      switch (n.op) {
        case prop_op::constant_false:
          image[k] = z;
          break;
        case prop_op::constant_true:
          image[k] = t;
          break;
        case prop_op::variable:
          image[k] = f.make(prop_op::variable, n.left, 0);
          break;
        case prop_op::negation:
          image[k] = negate(image[n.left]);
          break;
        default:
          image[k] = simplified(n.op, image[n.left], image[n.right]);
          break;
      }
    }
    f.root_ = image[root_];
    formula compact {empty_like()};
    compact.root_ = compact.import(f);
    return compact;
  }

  constexpr cnf formula::to_cnf(std::size_t max_clauses) const
  {
    using clause_set = std::vector<std::vector<std::int32_t>>;
    const formula           g {nnf()};
    std::vector<clause_set> sets(g.nodes_.size());
    auto                    normalise = [](std::vector<std::int32_t>& c) {
                                          std::ranges::sort(c);
                                          c.erase(std::ranges::unique(c).begin(), c.end());
                                          for (std::size_t i {0}; i + 1 < c.size(); ++i) {
                                            for (std::size_t j {i + 1}; j < c.size(); ++j) {
                                              if (c[i] == -c[j]) {
                                                return false; // tautological
                                              }
                                            }
                                          }
                                          return true;
                                        };
    auto finish = [](clause_set& s) {
                    std::ranges::sort(s);
                    s.erase(std::ranges::unique(s).begin(), s.end());
                  };
    for (const std::uint32_t k : g.reachable()) {
      const node& n {g.nodes_[k]};
      clause_set  s;
      switch (n.op) {
        case prop_op::constant_false:
          s.emplace_back();
          break;
        case prop_op::constant_true:
          break;
        case prop_op::variable:
          s.push_back({static_cast<std::int32_t>(n.left + 1)});
          break;
        case prop_op::negation: // of a variable, in negation normal form
          s.push_back({-static_cast<std::int32_t>(g.nodes_[n.left].left + 1)});
          break;
        case prop_op::conjunction:
          s = sets[n.left];
          s.insert(s.end(), sets[n.right].begin(), sets[n.right].end());
          break;
        default: // disjunction
          for (const auto& x : sets[n.left]) {
            for (const auto& y : sets[n.right]) {
              std::vector<std::int32_t> c {x};
              c.insert(c.end(), y.begin(), y.end());
              if (normalise(c)) {
                s.push_back(std::move(c));
                if (s.size() > max_clauses) {
                  throw std::length_error("logical::logic::formula: CNF too large");
                }
              }
            }
          }
          break;
      }
      finish(s);
      if (s.size() > max_clauses) {
        throw std::length_error("logical::logic::formula: CNF too large");
      }
      sets[k] = std::move(s);
    }
    return {.variable_count = static_cast<std::uint32_t>(names_.size()), .clauses = std::move(sets[g.root_])};
  }

  constexpr cnf formula::tseitin() const
  {
    const formula g {simplify()};
    cnf           out;
    out.variable_count = static_cast<std::uint32_t>(names_.size());
    const node& top {g.nodes_[g.root_]};
    if (top.op == prop_op::constant_true) {
      return out;
    }
    if (top.op == prop_op::constant_false) {
      out.clauses.emplace_back();
      return out;
    }
    std::vector<std::int32_t> lit(g.nodes_.size(), 0);
    for (const std::uint32_t k : g.reachable()) {
      const node& n {g.nodes_[k]};
      if (n.op == prop_op::variable) {
        lit[k] = static_cast<std::int32_t>(n.left + 1);
        continue;
      }
      if (n.op == prop_op::negation) {
        lit[k] = -lit[n.left];
        continue;
      }
      const std::int32_t x {static_cast<std::int32_t>(++out.variable_count)};
      const std::int32_t a {lit[n.left]};
      const std::int32_t b {lit[n.right]};
      lit[k] = x;
      switch (n.op) {
        case prop_op::conjunction:
          out.clauses.push_back({-x, a});
          out.clauses.push_back({-x, b});
          out.clauses.push_back({x, -a, -b});
          break;
        case prop_op::disjunction:
          out.clauses.push_back({-x, a, b});
          out.clauses.push_back({x, -a});
          out.clauses.push_back({x, -b});
          break;
        case prop_op::implication:
          out.clauses.push_back({-x, -a, b});
          out.clauses.push_back({x, a});
          out.clauses.push_back({x, -b});
          break;
        case prop_op::equivalence:
          out.clauses.push_back({-x, -a, b});
          out.clauses.push_back({-x, a, -b});
          out.clauses.push_back({x, a, b});
          out.clauses.push_back({x, -a, -b});
          break;
        default: // exclusive_or
          out.clauses.push_back({-x, a, b});
          out.clauses.push_back({-x, -a, -b});
          out.clauses.push_back({x, -a, b});
          out.clauses.push_back({x, a, -b});
          break;
      }
    }
    out.clauses.push_back({lit[g.root_]});
    return out;
  }
} // namespace logical::logic

#endif // LOGICAL_LOGIC_PROPOSITIONAL_HPP

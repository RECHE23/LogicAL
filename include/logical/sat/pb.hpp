/*!
 * \file pb.hpp
 * \brief Pseudo-Boolean constraints, OPB parsing and writing, encodings and decision solving.
 *
 *        Coefficients are 64-bit signed integers at the input boundary and unsigned in normal form.  Negative
 *        coefficients and repeated literals are removed before a constraint is encoded.
 */
#ifndef LOGICAL_SAT_PB_HPP
#define LOGICAL_SAT_PB_HPP

#include <cstdint>
#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <initializer_list>
#include <iterator>
#include <algorithm>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../core/budget.hpp"
#include "../core/id_table.hpp"
#include "encodings.hpp"
#include "literal.hpp"
#include "maxsat.hpp"
#include "solver.hpp"

namespace logical::sat {

  /*!
   * \brief A signed 128-bit integer in two's complement, portable (no compiler extension): exact objective
   *        coefficients and values beyond 64 bits.
   */
  struct pb_int128
  {
    std::uint64_t high {0}; //!< The upper 64 bits; the sign is its top bit.
    std::uint64_t low  {0}; //!< The lower 64 bits.

    //! \brief `value`, sign-extended.
    [[nodiscard]] static constexpr pb_int128 from(std::int64_t value) noexcept
    {
      return pb_int128 {.high = value < 0 ? ~std::uint64_t {0} : std::uint64_t {0}, .low = static_cast<std::uint64_t>(value)};
    }

    //! \brief Whether the value is negative.
    [[nodiscard]] constexpr bool negative() const noexcept
    {
      return (high >> 63U) != 0U;
    }

    //! \brief Whether the value fits in `std::int64_t`.
    [[nodiscard]] constexpr bool fits_i64() const noexcept
    {
      return high == ((low >> 63U) != 0U ? ~std::uint64_t {0} : std::uint64_t {0});
    }

    //! \brief The sum, modulo 2^128.
    [[nodiscard]] friend constexpr pb_int128 operator+(pb_int128 a,
                                                       pb_int128 b) noexcept
    {
      const std::uint64_t sum {a.low + b.low};
      return pb_int128 {.high = a.high + b.high + (sum < a.low ? 1U : 0U), .low = sum};
    }

    //! \brief The negation, modulo 2^128.
    [[nodiscard]] friend constexpr pb_int128 operator-(pb_int128 a) noexcept
    {
      const std::uint64_t complement {~a.low + 1U};
      return pb_int128 {.high = ~a.high + (complement == 0U ? 1U : 0U), .low = complement};
    }

    //! \brief Signed order.
    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(pb_int128 a,
                                                                    pb_int128 b) noexcept
    {
      if (a.high != b.high) {
        return static_cast<std::int64_t>(a.high) <=> static_cast<std::int64_t>(b.high);
      }
      return a.low <=> b.low;
    }

    //! \brief Equality.
    [[nodiscard]] friend constexpr bool operator==(pb_int128 a,
                                                   pb_int128 b) noexcept = default;

    //! \brief The decimal form, `-` first when negative.
    [[nodiscard]] constexpr std::string to_string() const
    {
      const bool                   minus {negative()};
      const pb_int128              m     {minus ? -*this : *this};
      // Long division by 10 over four 32-bit limbs, most significant first; the most negative value's magnitude
      // is 2^127, which these unsigned limbs hold.
      std::array<std::uint64_t, 4> limbs {m.high >> 32U, m.high & 0xFFFFFFFFU, m.low >> 32U, m.low & 0xFFFFFFFFU};
      std::string                  digits;
      for (;;) {
        std::uint64_t remainder {0};
        for (std::uint64_t& limb : limbs) {
          const std::uint64_t current {(remainder << 32U) | limb};
          limb      = current / 10U;
          remainder = current % 10U;
        }
        digits += static_cast<char>('0' + static_cast<int>(remainder));
        if (limbs[0] == 0U && limbs[1] == 0U && limbs[2] == 0U && limbs[3] == 0U) {
          break;
        }
      }
      if (minus) {
        digits += '-';
      }
      std::ranges::reverse(digits);
      return digits;
    }
  };

  //! \brief One coefficient/literal term of a pseudo-Boolean constraint or objective.
  struct pb_term
  {
    std::int64_t coefficient {0}; //!< The signed coefficient; `INT64_MIN` is rejected.
    literal      lit         {};  //!< The literal multiplied by the coefficient.
  };

  //! \brief The comparison in a pseudo-Boolean constraint.
  enum class pb_relation : std::uint8_t
  {
    at_least, //!< Sum of terms is at least the bound.
    at_most,  //!< Sum of terms is at most the bound.
    equal     //!< Sum of terms equals the bound.
  };

  //! \brief A linear pseudo-Boolean constraint.
  struct pb_constraint
  {
    std::vector<pb_term> terms;                            //!< Its coefficient/literal terms.
    pb_relation          relation {pb_relation::at_least}; //!< Its relation.
    std::int64_t         bound    {0};                     //!< Its signed bound.
  };

  //! \brief A simplified `sum coefficient_i literal_i >= degree` normal form.
  struct pb_normal
  {
    std::vector<std::pair<std::uint64_t, literal>> terms;      //!< Terms sorted by decreasing coefficient, then literal code.
    std::uint64_t                                  degree {1}; //!< The unsigned degree.  An empty term list with degree 1 is false.
  };

  //! \brief A linearised non-linear product and the fresh variable that represents it.
  struct pb_product
  {
    std::vector<literal> literals;  //!< The literals multiplied together.
    literal              output {}; //!< `output <=> AND(literals)`.
  };

  //! \brief A pseudo-Boolean formula, with an optional linear objective.
  struct pb_formula
  {
    std::uint32_t                  num_vars {0};            //!< Variables, including fresh product variables.
    std::vector<pb_constraint>     constraints;             //!< Hard constraints.
    std::vector<pb_term>           objective;               //!< Stored objective terms.
    bool                           minimise         {true}; //!< Whether the stored objective is minimised.
    std::vector<pb_product>        products;                //!< Distinct products linearised as fresh AND variables.
    //! Empty, or the exact stored objective coefficients (parallel to `objective`) when one exceeds 64 bits:
    //! `objective` then holds them divided by `2^objective_shift`, rounded to nearest.
    std::vector<pb_int128>         objective_exact;
    std::uint32_t                  objective_shift  {0};    //!< The scaling of `objective` against `objective_exact`.

    /*!
     * \brief Appends a hard constraint.
     * \param constraint The constraint.
     */
    constexpr void add(const pb_constraint& constraint)
    {
      constraints.push_back(constraint);
      for (const pb_term& term : constraint.terms) {
        cover(term.lit.var());
      }
    }

    /*!
     * \brief Creates a fresh formula variable.
     * \return The variable index.
     * \throws std::length_error If `num_vars >= max_variables`.
     */
    constexpr std::uint32_t new_var()
    {
      if (num_vars >= max_variables) {
        throw std::length_error("logical::sat::pb_formula: too many variables");
      }
      const std::uint32_t v {num_vars};
      ++num_vars;
      return v;
    }

  private:

    constexpr void cover(std::uint32_t variable)
    {
      if (variable >= num_vars) {
        if (variable >= max_variables) {
          throw std::length_error("logical::sat::pb_formula: too many variables");
        }
        num_vars = variable + 1U;
      }
    }
  };

  namespace detail {

    //! Appends the decimal form of `value`.
    constexpr void pb_append_integer(std::string& out,
                                     std::int64_t value)
    {
      // The magnitude in unsigned arithmetic, so the most negative value needs no special case.
      auto magnitude {static_cast<std::uint64_t>(value)};
      if (value < 0) {
        out       += '-';
        magnitude  = 0U - magnitude;
      }
      std::array<char, 20> digits {};
      std::size_t          count  {0};
      while (count == 0U || magnitude != 0U) { // one digit at least, for 0
        digits[count] = static_cast<char>('0' + static_cast<int>(magnitude % 10U));
        ++count;
        magnitude /= 10U;
      }
      while (count != 0U) {
        --count;
        out += digits[count];
      }
    }

    //! Throws the `std::overflow_error` of the checked operations below.
    [[noreturn]] inline void pb_overflow()
    {
      throw std::overflow_error("logical::sat: pseudo-Boolean arithmetic overflows 64 bits");
    }

    //! `a + b`; throws `std::overflow_error` when it overflows.
    [[nodiscard]] constexpr std::int64_t add_i64(std::int64_t a,
                                                 std::int64_t b)
    {
      if ((b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) ||
          (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b)) {
        pb_overflow();
      }
      return a + b;
    }

    //! `a + b`, or the largest value when it overflows: totals compared with a degree.
    [[nodiscard]] constexpr std::uint64_t saturating_add(std::uint64_t a,
                                                         std::uint64_t b) noexcept
    {
      return a > std::numeric_limits<std::uint64_t>::max() - b ? std::numeric_limits<std::uint64_t>::max() : a + b;
    }

    [[nodiscard]] constexpr std::uint64_t abs_i64(std::int64_t value)
    {
      if (value == std::numeric_limits<std::int64_t>::min()) {
        pb_overflow();
      }
      return value < 0 ? static_cast<std::uint64_t>(-value)
                       : static_cast<std::uint64_t>(value);
    }

    [[nodiscard]] constexpr std::int64_t neg_i64(std::int64_t value)
    {
      if (value == std::numeric_limits<std::int64_t>::min()) {
        pb_overflow();
      }
      return -value;
    }

    [[nodiscard]] constexpr std::int64_t sub_i64(std::int64_t a,
                                                 std::int64_t b)
    {
      if ((b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) ||
          (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b)) {
        pb_overflow();
      }
      return a - b;
    }
  } // namespace detail

  /*!
   * \brief Normalises a pseudo-Boolean constraint.
   *
   *        Equalities become two normal constraints.  A trivially true constraint is omitted.  An impossible
   *        constraint becomes one normal with no terms and degree 1.
   * \param constraint The input constraint.
   * \return The at-least normal constraints.
   * \throws std::overflow_error On `INT64_MIN` or an arithmetic overflow.
   */
  [[nodiscard]] constexpr std::vector<pb_normal> normalise(const pb_constraint& constraint)
  {
    // One `sum c_i l_i >= b` side, its coefficients and bound negated when `negate` (an `at_most`, or the upper half
    // of an `equal`). Sorting by variable merges repeated variables in O(n log n).
    const auto at_least = [](const std::vector<pb_term>& terms,
                             std::int64_t                bound,
                             bool                        negate) -> std::vector<pb_normal> {
                            std::vector<std::pair<std::uint32_t, std::int64_t>> net;
                            net.reserve(terms.size());
                            std::int64_t constant {0};
                            for (const pb_term& term : terms) {
                              const std::int64_t c {negate ? detail::neg_i64(term.coefficient) : term.coefficient};
                              if (c == 0) {
                                continue;
                              }
                              if (term.lit.sign()) {
                                // c ~x = c - c x
                                constant = detail::add_i64(constant, c);
                                net.emplace_back(term.lit.var(), detail::neg_i64(c));
                              }
                              else {
                                net.emplace_back(term.lit.var(), c);
                              }
                            }
                            std::ranges::sort(net, {}, &std::pair<std::uint32_t, std::int64_t>::first);
                            pb_normal normal;
                            for (std::size_t i {0}; i < net.size();) {
                              const std::uint32_t variable {net[i].first};
                              std::int64_t        sum      {0};
                              for (; i < net.size() && net[i].first == variable; ++i) {
                                sum = detail::add_i64(sum, net[i].second);
                              }
                              if (sum > 0) {
                                normal.terms.emplace_back(static_cast<std::uint64_t>(sum), literal::positive(variable));
                              }
                              else if (sum < 0) {
                                // s x = s + |s| ~x for s < 0
                                constant = detail::add_i64(constant, sum);
                                normal.terms.emplace_back(detail::abs_i64(sum), literal::negative(variable));
                              }
                            }
                            const std::int64_t required {detail::sub_i64(negate ? detail::neg_i64(bound) : bound,
                                                                         constant)};
                            if (required <= 0) {
                              return {};
                            }
                            normal.degree = static_cast<std::uint64_t>(required);
                            // Saturation keeps every 0/1 solution: a term reaching the degree alone satisfies it.
                            std::uint64_t total {0};
                            for (auto& [coefficient, lit] : normal.terms) {
                              coefficient = std::min(coefficient, normal.degree);
                              total       = detail::saturating_add(total, coefficient);
                            }
                            if (total < normal.degree) {
                              return std::vector<pb_normal> {pb_normal {.terms = {}, .degree = 1}};
                            }
                            std::ranges::sort(normal.terms, [](const auto& a,
                                                               const auto& b) {
                                                return a.first != b.first ? a.first > b.first
                                                                          : a.second.code < b.second.code;
                                              });
                            return std::vector<pb_normal> {std::move(normal)};
                          };
    if (constraint.relation == pb_relation::at_least) {
      return at_least(constraint.terms, constraint.bound, false);
    }
    if (constraint.relation == pb_relation::at_most) {
      return at_least(constraint.terms, constraint.bound, true);
    }
    std::vector<pb_normal> lower {at_least(constraint.terms, constraint.bound, false)};
    std::vector<pb_normal> upper {at_least(constraint.terms, constraint.bound, true)};
    for (std::vector<pb_normal>* side : {&lower, &upper}) {
      if (side->size() == 1 && side->front().terms.empty()) {
        return std::move(*side);
      }
    }
    lower.insert(lower.end(), std::make_move_iterator(upper.begin()), std::make_move_iterator(upper.end()));
    return lower;
  }

  namespace detail {

    //! Throws the `std::invalid_argument` of `parse_opb`, with the 1-based line number.
    [[noreturn]] inline void pb_syntax(std::string_view what,
                                       std::size_t      line)
    {
      std::string message {"logical::sat::parse_opb: "};
      message += what;
      message += " (line ";
      pb_append_integer(message, static_cast<std::int64_t>(line));
      message += ')';
      throw std::invalid_argument(message);
    }

    //! The value of a non-empty decimal digit string, at most `limit`; throws `what` otherwise.
    [[nodiscard]] constexpr std::uint64_t pb_digits(std::string_view token,
                                                    std::uint64_t    limit,
                                                    std::string_view what,
                                                    std::size_t      line)
    {
      if (token.empty()) {
        pb_syntax(what, line);
      }
      std::uint64_t value {0};
      for (const char c : token) {
        if (c < '0' || c > '9') {
          pb_syntax(what, line);
        }
        const auto digit {static_cast<std::uint64_t>(c - '0')};
        if (value > (limit - digit) / 10U) {
          pb_syntax(what, line);
        }
        value = (value * 10U) + digit;
      }
      return value;
    }

    /*!
     * OPB tokens: `;` is a token on its own, other tokens end at white space or `;`, and a line whose first
     * non-blank character is `*` is a comment, read only for its `#variable=` count.
     */
    class pb_reader
    {
    public:

      constexpr explicit pb_reader(std::string_view text) noexcept
        : text_ {text}
      {}

      //! The next token, or an empty view at the end of the text.
      constexpr std::string_view next()
      {
        while (pos_ < text_.size()) {
          const char c {text_[pos_]};
          if (c == '\n') {
            ++line_;
            line_start_ = true;
            ++pos_;
          }
          else if (c == ' ' || c == '\t' || c == '\r') {
            ++pos_;
          }
          else if (c == '*' && line_start_) {
            comment();
          }
          else {
            break;
          }
        }
        line_start_ = false;
        const std::size_t start {pos_};
        if (pos_ < text_.size() && text_[pos_] == ';') {
          ++pos_;
        }
        else {
          while (pos_ < text_.size() && !separator(text_[pos_])) {
            ++pos_;
          }
        }
        return text_.substr(start, pos_ - start);
      }

      //! Whether `token` starts a coefficient.
      [[nodiscard]] static constexpr bool is_number(std::string_view token) noexcept
      {
        return !token.empty() && (token[0] == '+' || token[0] == '-' || (token[0] >= '0' && token[0] <= '9'));
      }

      //! Whether `token` starts a literal.
      [[nodiscard]] static constexpr bool is_literal(std::string_view token) noexcept
      {
        return token.starts_with('x') || token.starts_with('~');
      }

      //! A signed integer within `[-(2^63 - 1), 2^63 - 1]`.
      [[nodiscard]] constexpr std::int64_t integer(std::string_view token) const
      {
        const bool negative {token.starts_with('-')};
        if (negative || token.starts_with('+')) {
          token.remove_prefix(1);
        }
        const std::uint64_t magnitude {pb_digits(token, static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()),
                                                 "expected a 64-bit integer", line_)};
        return negative ? -static_cast<std::int64_t>(magnitude) : static_cast<std::int64_t>(magnitude);
      }

      //! A signed integer below 2^100 in magnitude (objective coefficients may exceed 64 bits).
      [[nodiscard]] constexpr pb_int128 wide(std::string_view token) const
      {
        const bool negative {token.starts_with('-')};
        if (negative || token.starts_with('+')) {
          token.remove_prefix(1);
        }
        if (token.empty()) {
          pb_syntax("expected an integer below 2^100", line_);
        }
        pb_int128 value {};
        for (const char c : token) {
          if (c < '0' || c > '9' || (value.high >> 32U) != 0U) { // below 2^96 before the step: below 2^100 after
            pb_syntax("expected an integer below 2^100", line_);
          }
          // value * 10 + digit = (value << 3) + (value << 1) + digit
          const pb_int128 eight {.high = (value.high << 3U) | (value.low >> 61U), .low = value.low << 3U};
          const pb_int128 two {.high = (value.high << 1U) | (value.low >> 63U), .low = value.low << 1U};
          value = eight + two + pb_int128::from(c - '0');
        }
        return negative ? -value : value;
      }

      //! A literal `xN` or `~xN`, `1 <= N <= max_variables`; records the largest variable seen.
      [[nodiscard]] constexpr literal lit(std::string_view token)
      {
        const bool negative {token.starts_with('~')};
        if (negative) {
          token.remove_prefix(1);
        }
        if (!token.starts_with('x')) {
          pb_syntax("expected a literal", line_);
        }
        token.remove_prefix(1);
        const std::uint64_t number {pb_digits(token, max_variables, "expected a variable xN, 1 <= N <= max_variables", line_)};
        if (number == 0U) {
          pb_syntax("expected a variable xN, 1 <= N <= max_variables", line_);
        }
        const auto variable {static_cast<std::uint32_t>(number - 1U)};
        used_ = std::max(used_, variable + 1U);
        return literal::make(variable, negative);
      }

      //! Throws a syntax error on the current line.
      [[noreturn]] void fail(std::string_view what) const
      {
        pb_syntax(what, line_);
      }

      //! The variable count: the largest declared by `#variable=` or used.
      [[nodiscard]] constexpr std::uint32_t variables() const noexcept
      {
        return std::max(declared_, used_);
      }

    private:

      [[nodiscard]] static constexpr bool separator(char c) noexcept
      {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ';';
      }

      constexpr void comment()
      {
        const std::size_t end          {std::min(text_.find('\n', pos_), text_.size())};
        std::string_view  rest         {text_.substr(pos_, end - pos_)};
        pos_ = end;
        constexpr std::string_view key {"#variable="};
        const std::size_t          at  {rest.find(key)};
        if (at == std::string_view::npos) {
          return;
        }
        rest.remove_prefix(at + key.size());
        while (rest.starts_with(' ') || rest.starts_with('\t')) {
          rest.remove_prefix(1);
        }
        const std::string_view number {rest.substr(0, std::min(rest.find_first_of(" \t\r"), rest.size()))};
        declared_ = static_cast<std::uint32_t>(pb_digits(number, max_variables, "malformed #variable= count", line_));
      }

      std::string_view text_;
      std::size_t      pos_        {0};
      std::size_t      line_       {1};
      bool             line_start_ {true};
      std::uint32_t    declared_   {0};
      std::uint32_t    used_       {0};
    };

    //! Distinct products by their sorted literals: the indices into `products`, by an `id_table`.
    class pb_product_table
    {
    public:

      //! The index in `products` of `lits` (sorted, without repeats), appended when new.
      constexpr std::size_t find_or_add(std::vector<pb_product>& products,
                                        std::vector<literal>     lits)
      {
        std::uint64_t hash {1};
        for (const literal l : lits) {
          hash = logical::detail::mix(hash, l.code);
        }
        const std::uint32_t known {ids_.find(hash, [&](std::uint32_t id) { return products[id].literals == lits; })};
        if (known != logical::detail::no_id) {
          return known;
        }
        ids_.insert(hash, static_cast<std::uint32_t>(products.size()));
        products.push_back(pb_product {.literals = std::move(lits), .output = {}});
        return products.size() - 1U;
      }

    private:

      logical::detail::id_table ids_;
    };
  } // namespace detail

  namespace detail {

    //! The state of `parse_opb`: the formula so far, and its product terms whose outputs are numbered at the end.
    class pb_parser
    {
    public:

      constexpr explicit pb_parser(std::string_view text) noexcept
        : in_ {text}
      {}

      [[nodiscard]] constexpr pb_formula parse()
      {
        for (std::string_view token {in_.next()}; !token.empty(); token = in_.next()) {
          if (token == "min:" || token == "max:") {
            objective(token == "min:");
          }
          else {
            constraint(token);
          }
        }
        // Product outputs come after every declared or used variable, so they never collide with one.
        formula_.num_vars = in_.variables();
        for (pb_product& product : formula_.products) {
          product.output = literal::positive(formula_.new_var());
        }
        for (const pending_term& p : pending_) {
          std::vector<pb_term>& terms {p.owner == objective_owner ? formula_.objective : formula_.constraints[p.owner].terms};
          terms[p.term].lit = formula_.products[p.product].output;
        }
        return std::move(formula_);
      }

    private:

      static constexpr std::size_t objective_owner {std::numeric_limits<std::size_t>::max()};

      //! A product term: statement (`objective_owner` for the objective), term index, product index.
      struct pending_term
      {
        std::size_t owner;
        std::size_t term;
        std::size_t product;
      };

      constexpr void objective(bool minimise)
      {
        if (has_objective_) {
          in_.fail("a second objective");
        }
        has_objective_ = true;
        if (terms(in_.next(), formula_.objective, objective_owner) != ";") {
          in_.fail("expected ; after the objective");
        }
        if (!minimise) {
          for (pb_term& term : formula_.objective) {
            term.coefficient = neg_i64(term.coefficient);
          }
          for (pb_int128& exact : exact_) {
            exact = -exact;
          }
          formula_.minimise = false;
        }
        if (!std::ranges::all_of(exact_, narrow) || !summable()) {
          scale_objective();
        }
      }

      //! Whether `value` is a valid 64-bit coefficient (`INT64_MIN` excluded).
      [[nodiscard]] static constexpr bool narrow(pb_int128 value) noexcept
      {
        return value.fits_i64() && value != pb_int128::from(std::numeric_limits<std::int64_t>::min());
      }

      //! Whether the magnitudes of the objective's coefficients, 64-bit ones, sum below `INT64_MAX`: every cost, and
      //! every bound the minimisation states on it, then fits 64 bits.
      [[nodiscard]] constexpr bool summable() const noexcept
      {
        std::uint64_t room {static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - 1U};
        for (const pb_int128 exact : exact_) {
          const std::uint64_t magnitude {(exact.negative() ? -exact : exact).low};
          if (magnitude > room) {
            return false;
          }
          room -= magnitude;
        }
        return true;
      }

      //! `value >> 1` for a non-negative value.
      [[nodiscard]] static constexpr pb_int128 half(pb_int128 value) noexcept
      {
        return pb_int128 {.high = value.high >> 1U, .low = (value.low >> 1U) | (value.high << 63U)};
      }

      /*!
       * Keeps the exact objective and scales `objective` by `2^-s`, rounded to nearest, with `s` such that the
       * magnitudes' sum stays below about 2^62: `n` terms below `2^w` each sum below `2^(w + bit_width(n))`.
       */
      constexpr void scale_objective()
      {
        int width {0};
        for (const pb_int128 exact : exact_) {
          const pb_int128 m {exact.negative() ? -exact : exact};
          // std::bit_width returned its argument type before LWG 3656, so the casts are kept for older libraries.
          // NOLINTNEXTLINE(readability-redundant-casting)
          width = std::max(width, m.high != 0U ? 64 + static_cast<int>(std::bit_width(m.high)) : static_cast<int>(std::bit_width(m.low)));
        }
        // Some coefficient needs 64 bits, or the sum 63 at least: the shift is at least 1.
        // NOLINTNEXTLINE(readability-redundant-casting) Same LWG 3656 portability.
        const auto shift {static_cast<std::uint32_t>(width + static_cast<int>(std::bit_width(exact_.size())) - 62)};
        for (std::size_t k {0}; k < exact_.size(); ++k) {
          pb_int128 m {exact_[k].negative() ? -exact_[k] : exact_[k]};
          for (std::uint32_t step {1}; step < shift; ++step) {
            m = half(m);
          }
          m = half(m + pb_int128::from(1)); // the last bit rounds
          const auto scaled {static_cast<std::int64_t>(m.low)};
          formula_.objective[k].coefficient = exact_[k].negative() ? -scaled : scaled;
        }
        formula_.objective_exact = std::move(exact_);
        formula_.objective_shift = shift;
      }

      constexpr void constraint(std::string_view first)
      {
        pb_constraint          c;
        const std::string_view relation {terms(first, c.terms, formula_.constraints.size())};
        if (relation == ">=") {
          c.relation = pb_relation::at_least;
        }
        else if (relation == "<=") {
          c.relation = pb_relation::at_most;
        }
        else if (relation == "=") {
          c.relation = pb_relation::equal;
        }
        else {
          in_.fail("expected a term, >=, <= or =");
        }
        c.bound = in_.integer(in_.next());
        if (in_.next() != ";") {
          in_.fail("expected ; after the bound");
        }
        formula_.constraints.push_back(std::move(c));
      }

      //! Reads terms from `token` on into `out`; returns the first token that starts no term.
      constexpr std::string_view terms(std::string_view      token,
                                       std::vector<pb_term>& out,
                                       std::size_t           owner)
      {
        while (pb_reader::is_number(token) || pb_reader::is_literal(token)) {
          std::int64_t coefficient {1};
          if (pb_reader::is_number(token) && owner == objective_owner) {
            // Objective coefficients may exceed 64 bits: kept exactly, `0` stands in until the objective is scaled.
            const pb_int128 exact {in_.wide(token)};
            exact_.push_back(exact);
            coefficient = narrow(exact) ? static_cast<std::int64_t>(exact.low) : 0;
            token       = in_.next();
          }
          else if (pb_reader::is_number(token)) {
            coefficient = in_.integer(token);
            token       = in_.next();
          }
          else if (owner == objective_owner) {
            exact_.push_back(pb_int128::from(1));
          }
          std::vector<literal> lits;
          while (pb_reader::is_literal(token)) {
            lits.push_back(in_.lit(token));
            token = in_.next();
          }
          if (lits.empty()) {
            in_.fail("expected a literal after the coefficient");
          }
          std::ranges::sort(lits, {}, &literal::code);
          const auto repeats {std::ranges::unique(lits)};
          lits.erase(repeats.begin(), repeats.end());
          out.push_back(pb_term {.coefficient = coefficient, .lit = lits[0]});
          if (lits.size() > 1U) {
            const std::size_t product {table_.find_or_add(formula_.products, std::move(lits))};
            pending_.push_back(pending_term {.owner = owner, .term = out.size() - 1U, .product = product});
          }
        }
        return token;
      }

      pb_reader                 in_;
      pb_product_table          table_;
      pb_formula                formula_;
      bool                      has_objective_ {false};
      std::vector<pending_term> pending_;
      std::vector<pb_int128>    exact_; // the objective's exact coefficients
    };

    //! Appends ` x<v+1>` or ` ~x<v+1>`.
    constexpr void pb_write_literal(std::string& out,
                                    literal      l)
    {
      out += l.sign() ? " ~x" : " x";
      pb_append_integer(out, static_cast<std::int64_t>(l.var()) + 1);
    }

    /*!
     * Appends `terms`, negated if `negate`, with the coefficients of `exact` instead when it is not empty;
     * `product_of[v]` is the product whose output is `v` (`none` if none).
     */
    constexpr void pb_write_terms(std::string&                    out,
                                  const pb_formula&               formula,
                                  const std::vector<std::size_t>& product_of,
                                  const std::vector<pb_term>&     terms,
                                  const std::vector<pb_int128>&   exact,
                                  bool                            negate)
    {
      const std::size_t none {formula.products.size()};
      for (std::size_t k {0}; k < terms.size(); ++k) {
        const pb_term&  term        {terms[k]};
        const pb_int128 stored      {exact.empty() ? pb_int128::from(term.coefficient) : exact[k]};
        const pb_int128 coefficient {negate ? -stored : stored};
        out += coefficient.negative() ? " " : " +";
        out += coefficient.to_string();
        // A formula built by hand may use variables beyond `num_vars`: those are no product output.
        const bool        output  {!term.lit.sign() && term.lit.var() < product_of.size()};
        const std::size_t product {output ? product_of[term.lit.var()] : none};
        if (product == none) {
          pb_write_literal(out, term.lit);
        }
        else {
          for (const literal l : formula.products[product].literals) {
            pb_write_literal(out, l);
          }
        }
      }
    }
  } // namespace detail

  /*!
   * \brief Reads an OPB pseudo-Boolean instance (the PB competition format, linear and non-linear).
   *
   * Statements end at `;` and may span lines; a line starting with `*` is a comment, whose `#variable= N` sets the
   * variable count (more are added when used).  A statement is `min:` or `max:` and terms (the objective, at most
   * one), or terms, a relation `>=`, `<=` or `=` and an integer.  A term is an optional coefficient (`+3`, `-2`,
   * `7`; 1 when omitted) and one or more literals `xN` / `~xN`; several literals are a product, replaced by a
   * fresh variable defined in `products` (equal products share it; products get the variables after all others).
   * A `max:` objective is stored negated with `minimise` false.
   *
   * \param text The OPB text.
   * \return The parsed formula.
   * \throws std::invalid_argument For malformed syntax or out-of-range numbers, with the line number.
   * \throws std::length_error If the variables and products exceed `max_variables`.
   */
  [[nodiscard]] constexpr pb_formula parse_opb(std::string_view text)
  {
    detail::pb_parser parser {text};
    return parser.parse();
  }

  /*!
   * \brief Writes a formula in OPB syntax.
   *
   * A positive product output is written as its product, and the declared variable count leaves out the trailing
   * product outputs, so `parse_opb(to_opb(f))` rebuilds `f` when `f` was read by `parse_opb`.
   *
   * \param formula The formula.
   * \return The OPB text.
   */
  [[nodiscard]] constexpr std::string to_opb(const pb_formula& formula)
  {
    const std::size_t        none {formula.products.size()};
    std::vector<std::size_t> product_of(formula.num_vars, none);
    for (std::size_t k {0}; k < formula.products.size(); ++k) {
      const std::uint32_t v {formula.products[k].output.var()};
      if (v >= product_of.size()) {
        product_of.resize(v + 1U, none);
      }
      product_of[v] = k;
    }
    std::size_t declared {product_of.size()};
    while (declared != 0U && product_of[declared - 1U] != none) {
      --declared;
    }

    std::string out {"* #variable= "};
    detail::pb_append_integer(out, static_cast<std::int64_t>(declared));
    out += " #constraint= ";
    detail::pb_append_integer(out, static_cast<std::int64_t>(formula.constraints.size()));
    out += '\n';
    if (!formula.objective.empty()) {
      out += formula.minimise ? "min:" : "max:";
      detail::pb_write_terms(out, formula, product_of, formula.objective, formula.objective_exact, !formula.minimise);
      out += " ;\n";
    }
    for (const pb_constraint& constraint : formula.constraints) {
      detail::pb_write_terms(out, formula, product_of, constraint.terms, {}, false);
      if (constraint.relation == pb_relation::at_least) {
        out += " >= ";
      }
      else if (constraint.relation == pb_relation::at_most) {
        out += " <= ";
      }
      else {
        out += " = ";
      }
      detail::pb_append_integer(out, constraint.bound);
      out += " ;\n";
    }
    return out;
  }

  //! \brief Which clausal encoding `encode_pb` chose for a normal constraint.
  enum class pb_encoding_kind : std::uint8_t
  {
    cardinality, //!< Unit coefficients: one clause (degree 1) or a totalizer.
    bdd,         //!< A reduced ordered BDD (interval-memoised), generalised arc consistent.
    adder        //!< A binary adder network and a comparator, when the BDD or the totalizer would be too large.
  };

  //! \brief Size limits that make `encode_pb` fall back to the adder network.
  struct pb_encoding_options
  {
    std::size_t bdd_node_limit  {1000000U};  //!< BDD nodes before the adder fallback (`0`: always the adder).
    std::size_t totalizer_limit {10000000U}; //!< Totalizer size `n * degree` before the adder fallback.
    bool        native          {true};      //!< Whether `pb_solver` hands every constraint to the solver's
                                             //!< native propagation (`solver::add_pb`) instead of encoding it.
  };

  //! \brief Kind and size of one emitted encoding.
  struct pb_encoding_result
  {
    pb_encoding_kind kind      {pb_encoding_kind::adder}; //!< Selected encoding.
    std::uint32_t    variables {0};                       //!< Variables created.
    std::size_t      clauses   {0};                       //!< Clauses added.
  };

  namespace detail {

    /*!
     * The sink the encoders write to, and count the clauses of.  One interface whatever the caller's sink, so each
     * encoder is one function (compiled and tested once); its virtual calls cost nothing next to building a clause.
     */
    class pb_sink
    {
    public:

      std::size_t clauses {0}; //!< Clauses added through `add_clause`.

      [[nodiscard]] constexpr virtual std::uint32_t num_vars() const = 0;
      constexpr virtual std::uint32_t               new_var()        = 0;

      constexpr void add_clause(std::span<const literal> c)
      {
        ++clauses;
        put(c);
      }

      constexpr void add_clause(std::initializer_list<literal> c)
      {
        add_clause(std::span<const literal> {c.begin(), c.size()});
      }

    protected:

      constexpr pb_sink()                              = default;
      constexpr pb_sink(const pb_sink&)                = default;
      constexpr pb_sink(pb_sink&&)                     = default;
      constexpr pb_sink&     operator=(const pb_sink&) = default;
      constexpr pb_sink&     operator=(pb_sink&&)      = default;
      constexpr ~pb_sink()                             = default;

      constexpr virtual void put(std::span<const literal> c) = 0;
    };

    //! `pb_sink` over a caller's `clause_sink`.
    template <clause_sink Sink>
    class pb_sink_for final : public pb_sink
    {
    public:

      constexpr explicit pb_sink_for(Sink& sink) noexcept
        : sink_ {&sink}
      {}

      [[nodiscard]] constexpr std::uint32_t num_vars() const override
      {
        return static_cast<std::uint32_t>(sink_->num_vars());
      }

      constexpr std::uint32_t new_var() override
      {
        return static_cast<std::uint32_t>(sink_->new_var());
      }

    private:

      constexpr void put(std::span<const literal> c) override
      {
        sink_->add_clause(c);
      }

      Sink* sink_;
    };

    constexpr void pb_cover(pb_sink&                  sink,
                            std::span<const literal>  lits)
    {
      std::uint32_t top {0};
      for (const literal lit : lits) {
        top = std::max(top, lit.var() + 1U);
      }
      while (sink.num_vars() < top) {
        (void)sink.new_var();
      }
    }

    //! A totalizer node's outputs: `out[j - 1]` true forces at least `j` of the node's inputs true.
    using pb_counter = std::vector<literal>;

    //! Bailleux and Boufkhad's totalizer, the at-least half only, outputs bounded by `cap`.
    constexpr pb_counter pb_totalizer(pb_sink&                  sink,
                                      std::span<const literal>  lits,
                                      std::size_t               cap)
    {
      std::vector<pb_counter> level;
      level.reserve(lits.size());
      for (const literal lit : lits) {
        level.push_back(pb_counter {lit});
      }
      while (level.size() > 1) {
        std::vector<pb_counter> next;
        next.reserve((level.size() + 1U) / 2U);
        for (std::size_t i {0}; i + 1U < level.size(); i += 2U) {
          const pb_counter& a {level[i]};
          const pb_counter& b {level[i + 1U]};
          const std::size_t m {std::min(a.size() + b.size(), cap)};
          pb_counter        r;
          r.reserve(m);
          for (std::size_t s {0}; s < m; ++s) {
            r.push_back(literal::positive(sink.new_var()));
          }
          // Fewer than i + 1 true in a and fewer than j + 1 true in b: fewer than i + j + 1 true in r.
          for (std::size_t i_a {0}; i_a <= a.size(); ++i_a) {
            for (std::size_t j_b {0}; j_b <= b.size() && i_a + j_b < m; ++j_b) {
              std::array<literal, 3> c {};
              std::size_t            n {0};
              if (i_a < a.size()) {
                c[n++] = a[i_a];
              }
              if (j_b < b.size()) {
                c[n++] = b[j_b];
              }
              c[n++] = ~r[i_a + j_b];
              sink.add_clause(std::span<const literal> {c.data(), n});
            }
          }
          next.push_back(std::move(r));
        }
        if (level.size() % 2U == 1U) {
          next.push_back(std::move(level.back()));
        }
        level = std::move(next);
      }
      return std::move(level.front()); // `lits` is never empty: 1 <= k <= lits.size()
    }

    //! One internal BDD node: `variable` is the term's index, `high` and `low` node ids (0 false, 1 true).
    struct pb_bdd_node
    {
      std::size_t   term {0};
      std::uint32_t high {0};
      std::uint32_t low  {0};
    };

    //! A memoised interval of remaining degrees `[lo, hi]` that all lead to `node` at one level.
    struct pb_bdd_interval
    {
      std::uint64_t lo   {0};
      std::uint64_t hi   {0};
      std::uint32_t node {0};
    };

    //! The BDD of `normal` (Abio, Nieuwenhuis, Oliveras, Rodriguez-Carbonell and Mayer-Eichberger, 2012: each node
    //! memoised with the interval of degrees it stands for), built without recursion; `false` past `node_limit`.
    constexpr bool pb_build_bdd(const pb_normal&          normal,
                                std::size_t               node_limit,
                                std::vector<pb_bdd_node>& nodes,
                                std::uint32_t&            root)
    {
      constexpr std::uint64_t    top {std::numeric_limits<std::uint64_t>::max()};
      const std::size_t          n   {normal.terms.size()};
      std::vector<std::uint64_t> suffix(n + 1U, 0U);
      for (std::size_t i {n}; i > 0; --i) {
        suffix[i - 1U] = saturating_add(suffix[i], normal.terms[i - 1U].first);
      }
      std::vector<std::vector<pb_bdd_interval>> memo(n + 1U);
      struct result
      {
        std::uint32_t node;
        std::uint64_t lo;
        std::uint64_t hi;
      };
      // A degree `k` still needed from terms `i..n-1`: 0 is satisfied, more than their sum is false.
      const auto known = [&](std::size_t   i,
                             std::uint64_t k,
                             result&       out) {
                           if (k == 0) {
                             out = result {.node = 1, .lo = 0, .hi = 0};
                             return true;
                           }
                           if (k > suffix[i]) {
                             out = result {.node = 0, .lo = suffix[i] + 1U, .hi = top};
                             return true;
                           }
                           const std::vector<pb_bdd_interval>& level {memo[i]};
                           const auto                          at    {std::ranges::upper_bound(level, k, {}, &pb_bdd_interval::lo)};
                           if (at != level.begin() && std::prev(at)->hi >= k) {
                             out = result {.node = std::prev(at)->node, .lo = std::prev(at)->lo, .hi = std::prev(at)->hi};
                             return true;
                           }
                           return false;
                         };
      struct frame
      {
        std::size_t   i;
        std::uint64_t k;
        bool          high_done;
        result        high;
      };
      std::vector<frame> stack;
      result             last {};
      if (!known(0, normal.degree, last)) {
        stack.push_back(frame {.i = 0, .k = normal.degree, .high_done = false, .high = {}});
      }
      while (!stack.empty()) {
        frame&              f {stack.back()};
        const std::uint64_t a {normal.terms[f.i].first};
        if (!f.high_done) {
          const std::uint64_t k_high {f.k > a ? f.k - a : 0U};
          result              child  {};
          if (!known(f.i + 1U, k_high, child)) {
            stack.push_back(frame {.i = f.i + 1U, .k = k_high, .high_done = false, .high = {}});
            continue;
          }
          f.high      = child;
          f.high_done = true;
        }
        result low {};
        if (!known(f.i + 1U, f.k, low)) {
          stack.push_back(frame {.i = f.i + 1U, .k = f.k, .high_done = false, .high = {}});
          continue;
        }
        // The high child holds for degrees k - a in [lo, hi], so for k in [lo + a, hi + a] (any k <= hi + a when
        // lo is 0, the satisfied degrees).
        const std::uint64_t high_lo {f.high.lo == 0 ? 0U : saturating_add(f.high.lo, a)};
        const std::uint64_t high_hi {saturating_add(f.high.hi, a)};
        // The children always differ, so no node is redundant: the degrees one node stands for lie between two
        // consecutive subset sums of the terms below it, which differ by at most the largest of those
        // coefficients, at most `a` since coefficients decrease; k and k - a never share a node.
        if (nodes.size() >= node_limit) {
          return false;
        }
        nodes.push_back(pb_bdd_node {.term = f.i, .high = f.high.node, .low = low.node});
        const result made {.node = static_cast<std::uint32_t>(nodes.size() + 1U),
                           .lo   = std::max(high_lo, low.lo),
                           .hi   = std::min(high_hi, low.hi)};
        std::vector<pb_bdd_interval>& level {memo[f.i]};
        const auto                    at    {std::ranges::upper_bound(level, made.lo, {}, &pb_bdd_interval::lo)};
        level.insert(at, pb_bdd_interval {.lo = made.lo, .hi = made.hi, .node = made.node});
        last                                  = made;
        stack.pop_back();
        if (!stack.empty()) {
          frame& parent {stack.back()};
          if (!parent.high_done) {
            parent.high      = made;
            parent.high_done = true;
          }
        }
      }
      root = last.node;
      return true;
    }

    //! A literal of the adder network, or a constant false bit.
    struct pb_bit
    {
      bool    present {false};
      literal lit     {};
    };

    constexpr void pb_full_adder(pb_sink&  sink,
                                 literal   x,
                                 literal   y,
                                 literal   z,
                                 literal&  sum,
                                 literal&  carry)
    {
      sum   = literal::positive(sink.new_var());
      carry = literal::positive(sink.new_var());
      // sum <=> x xor y xor z
      for (std::uint32_t mask {0}; mask < 8U; ++mask) {
        const bool    odd {(std::popcount(mask) % 2) != 0};
        const literal lx  {(mask & 1U) != 0 ? ~x : x};
        const literal ly  {(mask & 2U) != 0 ? ~y : y};
        const literal lz  {(mask & 4U) != 0 ? ~z : z};
        sink.add_clause({lx, ly, lz, odd ? sum : ~sum});
      }
      // carry <=> at least two of x, y, z
      sink.add_clause({~x, ~y, carry});
      sink.add_clause({~x, ~z, carry});
      sink.add_clause({~y, ~z, carry});
      sink.add_clause({x, y, ~carry});
      sink.add_clause({x, z, ~carry});
      sink.add_clause({y, z, ~carry});
    }

    constexpr void pb_half_adder(pb_sink&  sink,
                                 literal   x,
                                 literal   y,
                                 literal&  sum,
                                 literal&  carry)
    {
      sum   = literal::positive(sink.new_var());
      carry = literal::positive(sink.new_var());
      sink.add_clause({~x, ~y, ~sum});
      sink.add_clause({x, y, ~sum});
      sink.add_clause({~x, y, sum});
      sink.add_clause({x, ~y, sum});
      sink.add_clause({~carry, x});
      sink.add_clause({~carry, y});
      sink.add_clause({~x, ~y, carry});
    }

    //! Eén and Sörensson's adder network for `sum a_i l_i`, then the comparator `sum >= degree`.
    constexpr void pb_adder(pb_sink&          sink,
                            const pb_normal&  normal)
    {
      std::vector<std::vector<literal>> buckets(64);
      for (const auto& [coefficient, lit] : normal.terms) {
        for (std::size_t b {0}; b < 64U; ++b) {
          if (((coefficient >> b) & 1U) != 0) {
            buckets[b].push_back(lit);
          }
        }
      }
      std::vector<pb_bit> bits;
      for (std::size_t b {0}; b < buckets.size(); ++b) {
        std::size_t next {0};
        while (buckets[b].size() - next >= 2U) {
          literal sum   {};
          literal carry {};
          if (buckets[b].size() - next >= 3U) {
            pb_full_adder(sink, buckets[b][next], buckets[b][next + 1U], buckets[b][next + 2U], sum, carry);
            next += 3U;
          }
          else {
            pb_half_adder(sink, buckets[b][next], buckets[b][next + 1U], sum, carry);
            next += 2U;
          }
          buckets[b].push_back(sum);
          if (b + 1U == buckets.size()) {
            buckets.emplace_back();
          }
          buckets[b + 1U].push_back(carry);
        }
        bits.push_back(next < buckets[b].size() ? pb_bit {.present = true, .lit = buckets[b][next]} : pb_bit {});
      }
      // sum < degree iff, at some bit b where the degree has a 1, the sum has a 0 and every higher bit is equal:
      // one clause forbids each such b.
      const std::uint64_t degree {normal.degree};
      for (std::size_t b {0}; b < 64U; ++b) {
        if (((degree >> b) & 1U) == 0) {
          continue;
        }
        // `bits` has an entry per bucket, at least 64 (65 when the sum needs it).
        std::vector<literal> c;
        if (bits[b].present) {
          c.push_back(bits[b].lit);
        }
        bool satisfied {false};
        for (std::size_t j {b + 1U}; j < bits.size(); ++j) {
          const bool degree_bit {j < 64U && ((degree >> j) & 1U) != 0};
          const bool present    {bits[j].present};
          if (degree_bit && !present) {
            satisfied = true; // that higher bit already differs, its own clause covers it
            break;
          }
          if (present) {
            c.push_back(degree_bit ? ~bits[j].lit : bits[j].lit);
          }
        }
        if (!satisfied) {
          sink.add_clause(c);
        }
      }
    }
  } // namespace detail

  /*!
   * \brief Adds "at least `k` of `lits`" with a bounded totalizer and returns its outputs.
   * \param sink The formula or solver.
   * \param lits The input literals.
   * \param k The degree, at least 1 and at most `lits.size()`.
   * \return The outputs `out[0..k-1]`: `out[j - 1]` true forces at least `j` inputs true; the caller asserts
   *         `out[k - 1]` (or keeps it as a selector).
   * \throws std::invalid_argument When `k` is 0 or exceeds `lits.size()`.
   */
  template <clause_sink Sink>
  constexpr std::vector<literal> encode_totalizer(Sink&                    sink,
                                                  std::span<const literal> lits,
                                                  std::size_t              k)
  {
    if (k == 0 || k > lits.size()) {
      throw std::invalid_argument("logical::sat::encode_totalizer: k must be in [1, lits.size()]");
    }
    detail::pb_sink_for<Sink> adapter {sink};
    detail::pb_cover(adapter, lits);
    return detail::pb_totalizer(adapter, lits, k);
  }

  namespace detail {

    //! `encode_pb` on a `pb_sink`.
    constexpr pb_encoding_result pb_encode(pb_sink&            sink,
                                           const pb_normal&    normal,
                                           pb_encoding_options options)
    {
      std::vector<literal> lits;
      lits.reserve(normal.terms.size());
      bool unit {true};
      for (const auto& [coefficient, lit] : normal.terms) {
        lits.push_back(lit);
        unit = unit && coefficient == 1U;
      }
      pb_cover(sink, lits);
      const std::uint32_t            start {sink.num_vars()};
      const auto                     done  = [&](pb_encoding_kind kind) {
                                               return pb_encoding_result {.kind      = kind,
                                                                          .variables = sink.num_vars() - start,
                                                                          .clauses   = sink.clauses};
                                             };
      if (normal.degree == 0U) {
        return done(pb_encoding_kind::cardinality);
      }
      if (normal.terms.empty()) {
        sink.add_clause(std::span<const literal> {});
        return done(pb_encoding_kind::cardinality);
      }
      if (unit) {
        if (normal.degree == 1U || normal.degree > lits.size()) {
          sink.add_clause(normal.degree == 1U ? std::span<const literal> {lits} : std::span<const literal> {});
          return done(pb_encoding_kind::cardinality);
        }
        if (lits.size() <= options.totalizer_limit / normal.degree) {
          const std::vector<literal> out {pb_totalizer(sink, lits, static_cast<std::size_t>(normal.degree))};
          sink.add_clause(std::span<const literal> {&out[static_cast<std::size_t>(normal.degree) - 1U], 1U});
          return done(pb_encoding_kind::cardinality);
        }
      }
      else {
        std::vector<pb_bdd_node>         nodes;
        std::uint32_t                    root {0};
        if (options.bdd_node_limit != 0 && pb_build_bdd(normal, options.bdd_node_limit, nodes, root)) {
          // Node id `t + 2` is `nodes[t]`, created after its children: variables in that order, then two clauses
          // per node (Abio et al.'s monotone encoding: v -> high, v -> x or low).
          std::vector<literal> var(nodes.size());
          for (literal& v : var) {
            v = literal::positive(sink.new_var());
          }
          for (std::size_t t {0}; t < nodes.size(); ++t) {
            const literal       v {var[t]};
            const literal       x {normal.terms[nodes[t].term].second};
            const std::uint32_t h {nodes[t].high};
            const std::uint32_t l {nodes[t].low};
            // A node's high child is never false (the node would be false: k > every sum) and its low child never
            // true (k would be 0): high is true or a node, low false or a node.
            if (h != 1) {
              sink.add_clause({~v, var[h - 2U]});
            }
            if (l == 0) {
              sink.add_clause({~v, x});
            }
            else {
              sink.add_clause({~v, x, var[l - 2U]});
            }
          }
          // The root is a node, or false when the degree exceeds the sum; never true (degree >= 1).
          if (root == 0) {
            sink.add_clause(std::span<const literal> {});
          }
          else {
            sink.add_clause({var[root - 2U]});
          }
          return done(pb_encoding_kind::bdd);
        }
      }
      pb_adder(sink, normal);
      return done(pb_encoding_kind::adder);
    }
  } // namespace detail

  /*!
   * \brief Adds one normal constraint `sum a_i l_i >= degree` to `sink`.
   *
   *        Unit coefficients give one clause (degree 1) or a totalizer; other constraints a BDD, generalised arc
   *        consistent under unit propagation. Past `options`' limits, the adder network (polynomial, not arc
   *        consistent). A normal with no terms is false: the empty clause.
   * \param sink The formula or solver.
   * \param normal A constraint as `normalise` returns them.
   * \param options The size limits.
   * \return The encoding chosen and its size.
   */
  template <clause_sink Sink>
  constexpr pb_encoding_result encode_pb(Sink&               sink,
                                         const pb_normal&    normal,
                                         pb_encoding_options options = {})
  {
    detail::pb_sink_for<Sink> adapter {sink};
    return detail::pb_encode(adapter, normal, options);
  }

  /*!
   * \brief Encodes all normal forms of a pseudo-Boolean constraint.
   * \param sink The formula or solver sink.
   * \param constraint The original constraint.
   * \param options Encoding limits.
   * \return The last selected encoding and aggregate size.
   * \throws std::overflow_error On coefficient or sum overflow.
   */
  template <clause_sink Sink>
  constexpr pb_encoding_result encode(Sink&                sink,
                                      const pb_constraint& constraint,
                                      pb_encoding_options  options = {})
  {
    pb_encoding_result total {.kind = pb_encoding_kind::cardinality, .variables = 0, .clauses = 0};
    for (const pb_normal& normal : normalise(constraint)) {
      const pb_encoding_result one {encode_pb(sink, normal, options)};
      total.kind       = one.kind;
      total.variables += one.variables;
      total.clauses   += one.clauses;
    }
    return total;
  }

  //! \brief Encoding and solver statistics for a `pb_solver`.
  struct pb_solver_statistics
  {
    std::uint64_t encodings             {0}; //!< Constraints encoded.
    std::uint64_t cardinality_encodings {0}; //!< Cardinality encodings selected.
    std::uint64_t bdd_encodings         {0}; //!< BDD encodings selected.
    std::uint64_t adder_encodings       {0}; //!< Adder fallback encodings selected.
    std::uint64_t native_constraints    {0}; //!< Normal constraints handed to native propagation.
    std::uint64_t variables             {0}; //!< Auxiliary and formula variables in the SAT solver.
    std::uint64_t clauses               {0}; //!< Clauses added by PB encodings and product gates.
    std::uint64_t sat_conflicts         {0}; //!< SAT solver conflicts.
    std::uint64_t sat_decisions         {0}; //!< SAT solver decisions.
    std::uint64_t sat_propagations      {0}; //!< SAT solver propagations.
    std::uint64_t pb_propagations       {0}; //!< Literals implied by native constraints.
    std::uint64_t pb_conflicts          {0}; //!< Conflicts on native constraints.
    std::uint64_t improvements          {0}; //!< Improving models found by `minimise`.
  };

  //! \brief How `pb_solver::minimise` searches.
  enum class pb_strategy : std::uint8_t
  {
    linear,      //!< From model to better model, until the bound is unsatisfiable.
    core_guided, //!< OLL over the objective's terms, raising a lower bound until it meets a model.
    hybrid,      //!< Linear until a first model, then both in turn, with doubling conflict budgets and shared models.
  };

  //! \brief Options of `pb_solver::minimise`.
  struct pb_minimise_options
  {
    pb_strategy    strategy      {pb_strategy::hybrid}; //!< The search.
    std::uint64_t  budget        {1000};                //!< Conflicts of the first turns of the hybrid, or of each turn of the core-guided search alone.
    maxsat_options maxsat        {};                    //!< Options of the core-guided search.
    std::uint64_t  max_conflicts {unlimited};           //!< The conflicts of the whole minimisation, both searches together.
  };

  /*!
   * \brief A decision and optimisation solver for a pseudo-Boolean formula.
   *
   *        `solve` ignores the objective; `minimise` minimises it.  Each may be called again, after either: the bounds
   *        a minimisation set on the objective are withdrawn, and the statistics then start again.  Original
   *        constraints are checked against returned models.
   */
  class pb_solver
  {
  public:

    /*!
     * \brief Builds an encoded decision solver.
     * \param formula The formula to encode.
     * \param options Encoding limits.
     * \throws std::invalid_argument If `objective_exact` is neither empty nor as long as `objective`.
     */
    constexpr explicit pb_solver(const pb_formula&     formula,
                                 pb_encoding_options   options = {})
      : formula_ {formula}, options_ {options}
    {
      if (!formula.objective_exact.empty() && formula.objective_exact.size() != formula.objective.size()) {
        throw std::invalid_argument("logical::sat::pb_solver: objective_exact must match objective");
      }
      build();
    }

    /*!
     * \brief Solves the decision formula.
     * \param stop          Optional atomic stop flag.
     * \param max_conflicts The conflict budget, or `unlimited`.
     * \return SAT, UNSAT or UNKNOWN.
     */
    constexpr status solve(stop_flag     stop          = nullptr,
                           std::uint64_t max_conflicts = unlimited)
    {
      drop_bound();
      optimal_        = false;
      core_conflicts_ = 0;
      answer_         = solve_once(stop, max_conflicts);
      if (answer_ != status::satisfiable) {
        model_.clear();
      }
      return answer_;
    }

    /*!
     * \brief Minimises the objective.
     *
     *        Linear search: each model found tightens the bound to `objective <= cost - 1` until no better model
     *        exists (natively one constraint whose degree is raised in place; encoded, a new encoding of the bound
     *        each time). Core-guided search: OLL (`maxsat_solver`) over the objective's terms as weighted unit soft
     *        clauses and the constraints as native hard constraints, raising a lower bound from unsatisfiable cores.
     *        The hybrid searches linearly until a first model (cores only bound a model's cost), then alternates
     *        the two with conflict budgets that double each round, sharing models: a model either finds is offered
     *        to the other, and the search ends when the core-guided lower bound meets the best model or the linear
     *        bound becomes unsatisfiable. The objective's variables are frozen.
     * \param stop     Optional atomic stop flag.
     * \param on_model Called with the objective value of each improving model, once `model()` holds it.
     * \param options  The strategy and its budgets.
     * \return UNSAT when the formula has no model; SAT with the best model found otherwise (`optimal()` tells
     *         whether it is proven optimal); UNKNOWN when stopped, or out of conflicts, before any model.
     * \throws std::overflow_error If objective arithmetic overflows.
     */
    template <typename OnModel>
    requires std::invocable<OnModel&, std::int64_t>
    constexpr status minimise(stop_flag                  stop,
                              OnModel                    on_model,
                              const pb_minimise_options& options = {})
    {
      start_minimise(options);
      while (minimise_step(stop)) {
        on_model(best_cost_);
      }
      model_ = best_model_;
      return answer_;
    }

    /*!
     * \brief Minimises the objective (see the overload with a callback).
     * \param stop    Optional atomic stop flag.
     * \param options The strategy and its budgets.
     * \return UNSAT, SAT (best model, `optimal()` if proven) or UNKNOWN.
     */
    constexpr status minimise(stop_flag                  stop    = nullptr,
                              const pb_minimise_options& options = {})
    {
      return minimise(stop, [](std::int64_t) {}, options);
    }

    /*!
     * \brief Whether the last `minimise` proved its model optimal; never for a scaled objective (`objective_exact`
     *        set), whose optimum may differ from the exact one.
     */
    [[nodiscard]] constexpr bool optimal() const noexcept
    {
      return optimal_ && formula_.objective_shift == 0U;
    }

    //! \brief The objective value of the best model of the last `minimise` (of the scaled objective, if it is).
    [[nodiscard]] constexpr std::int64_t best_cost() const noexcept
    {
      return best_cost_;
    }

    /*!
     * \brief The exact value of the stored objective under an assignment, with `objective_exact`'s coefficients
     *        when the formula has them, modulo 2^128.
     * \param assignment One truth value per formula variable.
     * \return The sum of the exact coefficients of the true objective literals.
     * \throws std::invalid_argument If the assignment is shorter than `num_vars`.
     */
    [[nodiscard]] constexpr pb_int128 exact_objective_value(const std::vector<bool>& assignment) const
    {
      if (assignment.size() < formula_.num_vars) {
        throw std::invalid_argument("logical::sat::pb_solver::exact_objective_value: assignment shorter than the formula");
      }
      pb_int128 sum {};
      for (std::size_t k {0}; k < formula_.objective.size(); ++k) {
        const pb_term& term {formula_.objective[k]};
        if (assignment[term.lit.var()] != term.lit.sign()) {
          sum = sum + (formula_.objective_exact.empty() ? pb_int128::from(term.coefficient) : formula_.objective_exact[k]);
        }
      }
      return sum;
    }

    /*!
     * \brief The value of the stored objective (`max:` objectives are stored negated) under an assignment.
     * \param assignment One truth value per formula variable.
     * \return The sum of the coefficients of the true objective literals.
     * \throws std::invalid_argument If the assignment is shorter than `num_vars`.
     * \throws std::overflow_error If the sum overflows.
     */
    [[nodiscard]] constexpr std::int64_t objective_value(const std::vector<bool>& assignment) const
    {
      if (assignment.size() < formula_.num_vars) {
        throw std::invalid_argument("logical::sat::pb_solver::objective_value: assignment shorter than the formula");
      }
      std::int64_t sum {0};
      for (const pb_term& term : formula_.objective) {
        if (assignment[term.lit.var()] != term.lit.sign()) {
          sum = detail::add_i64(sum, term.coefficient);
        }
      }
      return sum;
    }

    /*!
     * \brief The model found by the last solve.
     * \return One truth value per formula variable.
     */
    [[nodiscard]] constexpr const std::vector<bool>& model() const noexcept
    {
      return model_;
    }

    /*!
     * \brief Verifies an assignment against every original constraint and product definition.
     * \param assignment One truth value per formula variable.
     * \return True when every constraint holds.
     * \throws std::invalid_argument If the assignment is shorter than `num_vars`.
     * \throws std::overflow_error If coefficient arithmetic overflows.
     */
    [[nodiscard]] constexpr bool check(const std::vector<bool>& assignment) const
    {
      if (assignment.size() < formula_.num_vars) {
        throw std::invalid_argument("logical::sat::pb_solver::check: assignment shorter than the formula");
      }
      for (const pb_product& product : formula_.products) {
        bool all {true};
        for (const literal l : product.literals) {
          all = all && (assignment[l.var()] != l.sign());
        }
        if (all != (assignment[product.output.var()] != product.output.sign())) {
          return false;
        }
      }
      for (const pb_constraint& constraint : formula_.constraints) {
        std::int64_t sum {0};
        for (const pb_term& term : constraint.terms) {
          if (assignment[term.lit.var()] != term.lit.sign()) {
            sum = detail::add_i64(sum, term.coefficient);
          }
        }
        if (constraint.relation == pb_relation::at_least && sum < constraint.bound) {
          return false;
        }
        if (constraint.relation == pb_relation::at_most && sum > constraint.bound) {
          return false;
        }
        if (constraint.relation == pb_relation::equal && sum != constraint.bound) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief Verifies an assignment.
     * \param assignment One truth value per formula variable.
     * \return True when every constraint holds.
     */
    [[nodiscard]] constexpr bool check(std::span<const bool> assignment) const
    {
      const std::vector<bool> copied {assignment.begin(), assignment.end()};
      return check(copied);
    }

    //! \brief Encoding and SAT statistics.
    [[nodiscard]] constexpr const pb_solver_statistics& stats() const noexcept
    {
      return stats_;
    }

  private:

    //! \brief Gives `solver_` the formula: its variables, products and constraints.
    constexpr void build()
    {
      for (std::uint32_t v {0}; v < formula_.num_vars; ++v) {
        (void)solver_.new_var();
      }
      for (const pb_product& product : formula_.products) {
        for (const literal lit : product.literals) {
          std::vector<literal> gate_clause;
          gate_clause.push_back(~product.output);
          gate_clause.push_back(lit);
          (void)solver_.add_clause(gate_clause);
          ++stats_.clauses;
        }
        std::vector<literal> gate_clause;
        gate_clause.push_back(product.output);
        for (const literal lit : product.literals) {
          gate_clause.push_back(~lit);
        }
        (void)solver_.add_clause(gate_clause);
        ++stats_.clauses;
      }
      for (const pb_constraint& constraint : formula_.constraints) {
        add_constraint(constraint);
      }
      stats_.variables = solver_.num_vars();
    }

    //! \brief Withdraws the bound a linear search left on the objective, which excludes models of the formula: the
    //!        solver is made again from it, and the statistics with it.
    constexpr void drop_bound()
    {
      if (!bounded_) {
        return;
      }
      bounded_   = false;
      has_bound_ = false;
      stats_     = {};
      solver_    = solver {};
      build();
    }

    //! \brief Adds a constraint natively or encoded, per the options.
    constexpr void add_constraint(const pb_constraint& constraint)
    {
      if (options_.native) {
        for (const pb_normal& normal : normalise(constraint)) {
          if (normal.terms.empty()) {
            (void)solver_.add_clause(std::span<const literal> {});
          }
          else {
            (void)solver_.add_pb(normal.terms, normal.degree);
          }
          ++stats_.native_constraints;
        }
        return;
      }
      const pb_encoding_result result {encode(solver_, constraint, options_)};
      ++stats_.encodings;
      if (result.kind == pb_encoding_kind::cardinality) {
        ++stats_.cardinality_encodings;
      }
      else if (result.kind == pb_encoding_kind::bdd) {
        ++stats_.bdd_encodings;
      }
      else {
        ++stats_.adder_encodings;
      }
      stats_.clauses += static_cast<std::uint64_t>(result.clauses);
    }

    //! \brief Adds or tightens the bound `objective <= bound`.
    constexpr void tighten(std::int64_t bound)
    {
      bounded_ = true;
      if (!options_.native) {
        add_constraint(pb_constraint {.terms = formula_.objective, .relation = pb_relation::at_most, .bound = bound});
        return;
      }
      // `sum c_i l_i <= bound` is `sum -c_i l_i >= -bound`: a positive `c l` becomes `c ~l` and `c` on the degree.
      // The degree may be negative (the bound holds anyway); the native constraint gets at least 0.
      if (!has_bound_) {
        std::vector<std::pair<std::uint64_t, literal>> terms;
        std::int64_t                                   degree {detail::neg_i64(bound)};
        for (const pb_term& term : formula_.objective) {
          if (term.coefficient > 0) {
            degree = detail::add_i64(degree, term.coefficient);
            terms.emplace_back(static_cast<std::uint64_t>(term.coefficient), ~term.lit);
          }
          else if (term.coefficient < 0) {
            terms.emplace_back(static_cast<std::uint64_t>(detail::neg_i64(term.coefficient)), term.lit);
          }
        }
        has_bound_    = true;
        bound_degree_ = degree;
        last_bound_   = bound;
        (void)solver_.add_pb_bound(terms, static_cast<std::uint64_t>(std::max<std::int64_t>(degree, 0)), bound_id_);
        ++stats_.native_constraints;
        return;
      }
      const std::int64_t degree {detail::add_i64(bound_degree_, detail::add_i64(last_bound_, detail::neg_i64(bound)))};
      const std::int64_t delta  {std::max<std::int64_t>(degree, 0) - std::max<std::int64_t>(bound_degree_, 0)};
      bound_degree_ = degree;
      last_bound_   = bound;
      (void)solver_.raise_pb_degree(bound_id_, static_cast<std::uint64_t>(delta));
    }

    //! \brief Whether `stop` is raised.
    [[nodiscard]] static constexpr bool stopped(stop_flag stop) noexcept
    {
      return stop != nullptr && stop->load(std::memory_order_relaxed);
    }

    /*!
     * \brief Gives `oll` the formula: product gates as hard clauses, constraints as hard native constraints, and the
     *        objective as weighted unit soft clauses.
     * \return The objective's least value, the sum of its negative coefficients, which the soft costs start from.
     */
    constexpr std::int64_t feed(maxsat_solver& oll) const
    {
      for (const pb_product& product : formula_.products) {
        std::vector<literal> gate {product.output};
        for (const literal lit : product.literals) {
          oll.add_hard({~product.output, lit});
          gate.push_back(~lit);
        }
        oll.add_hard(gate);
      }
      for (const pb_constraint& constraint : formula_.constraints) {
        for (const pb_normal& normal : normalise(constraint)) {
          if (normal.terms.empty()) {
            oll.add_hard(std::span<const literal> {});
          }
          else {
            oll.add_hard_pb(normal.terms, normal.degree);
          }
        }
      }
      // `c l` costs `c` when `l` is true: the soft clause `~l` of weight `c`; a negative `c` is `c + |c| ~l`.
      std::int64_t offset {0};
      for (const pb_term& term : formula_.objective) {
        if (term.coefficient > 0) {
          oll.add_soft({~term.lit}, static_cast<std::uint64_t>(term.coefficient));
        }
        else if (term.coefficient < 0) {
          offset = detail::add_i64(offset, term.coefficient);
          oll.add_soft({term.lit}, static_cast<std::uint64_t>(detail::neg_i64(term.coefficient)));
        }
      }
      return offset;
    }

    //! \brief Resets the minimisation state for `options`: the core-guided solver gets the formula, the linear
    //!        search freezes the objective's variables.
    constexpr void start_minimise(const pb_minimise_options& options)
    {
      drop_bound();
      optimal_  = false;
      answer_   = status::unknown;
      finished_ = false;
      model_.clear();
      best_model_.clear();
      linear_         = options.strategy != pb_strategy::core_guided;
      core_           = options.strategy != pb_strategy::linear;
      budget_         = options.strategy == pb_strategy::linear ? unlimited : options.budget;
      allowed_        = options.max_conflicts;
      linear_spent_   = solver_.stats().conflicts;
      core_conflicts_ = 0;
      in_core_turn_   = true;
      oll_            = maxsat_solver {wcnf {formula_.num_vars}, options.maxsat};
      offset_         = core_ ? feed(oll_) : 0;
      if (linear_) {
        for (const pb_term& term : formula_.objective) {
          solver_.freeze(term.lit.var());
        }
      }
    }

    /*!
     * \brief Runs the minimisation until it finds a better model, finishes or is stopped: core-guided and linear
     *        turns in alternation, each within the current conflict budget, which doubles after each pair.
     * \return Whether a better model was found (it is in `best_model_` and `model_`).
     */
    constexpr bool minimise_step(stop_flag stop)
    {
      while (!finished_ && !stopped(stop) && remaining() != 0) {
        if (in_core_turn_) {
          in_core_turn_ = !linear_; // core-guided alone: only core-guided turns
          linear_start_ = solver_.stats().conflicts;
          // Hybrid: cores only bound a model's cost, so the linear search first finds one alone.
          if (!core_ || (linear_ && answer_ != status::satisfiable)) {
            continue;
          }
          const maxsat_status found {oll_.solve(std::min(budget_, remaining()), stop)};
          core_conflicts_      = oll_.stats().sat_conflicts;
          stats_.sat_conflicts = solver_.stats().conflicts + core_conflicts_;
          if (found == maxsat_status::unsatisfiable) {
            answer_   = status::unsatisfiable;
            finished_ = true;
            return false;
          }
          const bool better {(found == maxsat_status::optimal || found == maxsat_status::satisfiable)
                             && improve(oll_.model())};
          // Offered models bound it too, so its lower bound meeting the best model is an optimal answer.
          finished_ = found == maxsat_status::optimal;
          optimal_  = finished_;
          if (better) {
            return true;
          }
          continue;
        }
        // A linear turn: models within the bound are better, until the turn's conflicts run out.
        const std::uint64_t used  {solver_.stats().conflicts - linear_start_};
        const status        found {solve_once(stop, std::min(remaining(), budget_ == unlimited ? unlimited : budget_ - std::min(used, budget_)))};
        if (found == status::satisfiable) {
          (void)improve(solver_.model());
          return true;
        }
        if (found == status::unsatisfiable) {
          optimal_  = answer_ == status::satisfiable;
          answer_   = optimal_ ? answer_ : status::unsatisfiable;
          finished_ = true;
          return false;
        }
        next_round();
      }
      return false;
    }

    //! \brief The conflicts the minimisation may still spend.
    [[nodiscard]] constexpr std::uint64_t remaining() const noexcept
    {
      const std::uint64_t spent {(solver_.stats().conflicts - linear_spent_) + core_conflicts_};
      return allowed_ == unlimited ? unlimited : allowed_ - std::min(spent, allowed_);
    }

    //! \brief Ends a pair of turns: the next is core-guided, with a doubled budget.
    constexpr void next_round() noexcept
    {
      in_core_turn_ = true;
      budget_       = std::min(budget_, unlimited / 2U) * 2U; // saturates near `unlimited`, which the solver treats alike
    }

    /*!
     * \brief Records a model of the formula when it is better than the best one, tightening the linear search's
     *        bound and offering it to the core-guided search.
     * \param full A model of the SAT solver or of `oll_`, at least `num_vars` long.
     * \return Whether it was better.
     */
    constexpr bool improve(const std::vector<bool>& full)
    {
      std::vector<bool>  candidate {full.begin(), full.begin() + static_cast<std::ptrdiff_t>(formula_.num_vars)};
      const std::int64_t cost      {objective_value(candidate)};
      if (answer_ == status::satisfiable && cost >= best_cost_) {
        return false;
      }
      answer_     = status::satisfiable;
      best_cost_  = cost;
      model_      = candidate;
      best_model_ = std::move(candidate);
      ++stats_.improvements;
      if (linear_) {
        tighten(detail::add_i64(cost, -1));
        solver_.set_solution_phase(best_model_);
      }
      if (core_) {
        oll_.offer_model(best_model_);
      }
      return true;
    }

    //! \brief One SAT call within `max_conflicts`; on SAT, `model_` takes the model.  Updates the SAT statistics.
    constexpr status solve_once(stop_flag     stop,
                                std::uint64_t max_conflicts = unlimited)
    {
      const status answer {solver_.solve(std::span<const literal> {}, max_conflicts, stop)};
      if (answer == status::satisfiable) {
        model_.assign(solver_.model().begin(),
                      solver_.model().begin() + static_cast<std::ptrdiff_t>(formula_.num_vars));
      }
      stats_.sat_conflicts    = solver_.stats().conflicts + core_conflicts_;
      stats_.sat_decisions    = solver_.stats().decisions;
      stats_.sat_propagations = solver_.stats().propagations;
      stats_.pb_propagations  = solver_.stats().pb_propagations;
      stats_.pb_conflicts     = solver_.stats().pb_conflicts;
      return answer;
    }

    pb_formula              formula_;
    pb_encoding_options     options_;
    solver                  solver_;
    pb_solver_statistics    stats_      {};
    status                  answer_     {status::unknown};
    bool                    optimal_    {false};
    std::int64_t            best_cost_  {0};
    std::vector<bool>       model_;
    std::vector<bool>       best_model_;
    bool                    bounded_        {false};     //!< Whether a bound on the objective is in `solver_`.
    bool                    has_bound_      {false};     //!< Whether the native objective bound exists.
    std::uint32_t           bound_id_       {0};         //!< Its constraint in `solver_`.
    std::int64_t            bound_degree_   {0};         //!< Its degree before clamping at 0.
    std::int64_t            last_bound_     {0};         //!< The bound it states.
    maxsat_solver           oll_;                        //!< The core-guided search of `minimise`.
    std::int64_t            offset_         {0};         //!< The objective's least value, where `oll_` costs start.
    std::uint64_t           budget_         {0};         //!< The conflicts of each turn of the current round.
    std::uint64_t           allowed_        {unlimited}; //!< The conflicts of the whole minimisation.
    std::uint64_t           linear_spent_   {0};         //!< The SAT solver's conflicts when it began.
    std::uint64_t           core_conflicts_ {0};         //!< The core-guided search's conflicts since.
    std::uint64_t           linear_start_   {0};         //!< The SAT solver's conflicts when the linear turn began.
    bool                    linear_         {false};     //!< Whether `minimise` runs linear turns.
    bool                    core_           {false};     //!< Whether it runs core-guided turns.
    bool                    in_core_turn_   {true};      //!< Whether the next turn is core-guided.
    bool                    finished_       {false};     //!< Whether `minimise` is over.
  };
} // namespace logical::sat

#endif // LOGICAL_SAT_PB_HPP

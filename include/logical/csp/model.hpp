/*!
 * \file model.hpp
 * \brief A constraint model: integer and Boolean variables over finite domains, linear expressions built with the
 *        usual operators, and the constraints posted on them.
 *
 *        Its one key idea: the model is plain data. A variable is an index, a linear expression a list of
 *        (coefficient, variable) terms and a constant, a constraint a tagged record of indices and integers, all
 *        validated when posted. The solver compiles the records into propagators; nothing in the model refers to the
 *        search, so one model can be solved many times with different options.
 *
 *        \code
 *        logical::csp::model m;
 *        const auto x {m.int_var(0, 9)};
 *        const auto y {m.int_var(0, 9)};
 *        m.add(2 * x + 3 * y <= 10);
 *        m.all_different({x, y});
 *        m.maximize(x + y);
 *        \endcode
 */
#ifndef LOGICAL_CSP_MODEL_HPP
#define LOGICAL_CSP_MODEL_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include "domain.hpp"

namespace logical::csp {

  //! \brief A variable of a model: its index, in the order the model created them.
  struct var
  {
    std::uint32_t id {0}; //!< The index.
  };

  //! \brief The largest magnitude of a coefficient, and of the sum of the terms' magnitudes over the initial domains,
  //!        in a linear constraint or objective, after like terms are merged.
  inline constexpr std::int64_t linear_limit {std::int64_t {2'305'843'009'213'693'952}}; // 2^61

  //! \brief One term `coef * x` of a linear expression.
  struct term
  {
    std::int64_t coef {0}; //!< The coefficient.
    var          x    {};  //!< The variable.
  };

  namespace detail {

    //! \brief `v`, checked against `linear_limit`. \throws std::out_of_range if its magnitude exceeds it.
    constexpr std::int64_t checked_linear(std::int64_t v)
    {
      if (v > linear_limit || v < -linear_limit) {
        throw std::out_of_range("logical::csp: a coefficient or constant exceeds linear_limit");
      }
      return v;
    }

    //! \brief `a · k`, `a` within `linear_limit`. \throws std::out_of_range if the product exceeds it.
    constexpr std::int64_t checked_product(std::int64_t a,
                                           std::int64_t k)
    {
      const std::int64_t magnitude {a < 0 ? -a : a}; // `a` is within linear_limit, its negation exact
      if (magnitude != 0 && (k > linear_limit / magnitude || k < -(linear_limit / magnitude))) {
        throw std::out_of_range("logical::csp: a product of coefficients exceeds linear_limit");
      }
      return a * k;
    }
  } // namespace detail

  /*!
   * \brief A linear expression `Σ coef·x + constant`.
   *
   *        Built implicitly from a variable or an integer, and combined with `+`, `-` and multiplication by an
   *        integer; the product of two expressions is not linear (post `model::times` instead). Every operator checks
   *        its operands and its result against `linear_limit` (throwing `std::out_of_range`), so no arithmetic on an
   *        expression overflows.
   */
  struct linear_expr
  {
    std::vector<term> terms;        //!< The terms; a variable may appear in several.
    std::int64_t      constant {0}; //!< The constant.

    //! \brief The expression `0`.
    constexpr linear_expr() = default;

    //! \brief The constant expression `c`. \throws std::out_of_range if `|c|` exceeds `linear_limit`.
    // NOLINTNEXTLINE(hicpp-explicit-conversions,google-explicit-constructor): implicit, so that `x + 1` reads as written
    constexpr linear_expr(std::int64_t c) : constant {detail::checked_linear(c)}
    {}

    //! \brief The expression `x`.
    // NOLINTNEXTLINE(hicpp-explicit-conversions,google-explicit-constructor): implicit, so that `2 * x` reads as written
    constexpr linear_expr(var x) : terms {term {.coef = 1, .x = x}}
    {}

    //! \brief This expression, every coefficient and the constant checked against `linear_limit`.
    //! \throws std::out_of_range if one exceeds it (possible only for an expression whose fields were set directly).
    [[nodiscard]] constexpr const linear_expr& checked() const
    {
      for (const term& t : terms) {
        (void)detail::checked_linear(t.coef);
      }
      (void)detail::checked_linear(constant);
      return *this;
    }
  };

  //! \brief `a + b`. \throws std::out_of_range if an operand or the constant exceeds `linear_limit`.
  [[nodiscard]] constexpr linear_expr operator+(linear_expr        a,
                                                const linear_expr& b)
  {
    (void)a.checked();
    (void)b.checked();
    a.terms.insert(a.terms.end(), b.terms.begin(), b.terms.end());
    a.constant = detail::checked_linear(a.constant + b.constant);
    return a;
  }

  //! \brief `-a`. \throws std::out_of_range if a coefficient or the constant exceeds `linear_limit`.
  [[nodiscard]] constexpr linear_expr operator-(linear_expr a)
  {
    (void)a.checked();
    for (term& t : a.terms) {
      t.coef = -t.coef;
    }
    a.constant = -a.constant;
    return a;
  }

  //! \brief `a - b`. \throws std::out_of_range as `+` does.
  [[nodiscard]] constexpr linear_expr operator-(linear_expr        a,
                                                const linear_expr& b)
  {
    return std::move(a) + -b;
  }

  //! \brief `k * a`. \throws std::out_of_range if a coefficient, the constant or a product exceeds `linear_limit`.
  [[nodiscard]] constexpr linear_expr operator*(std::int64_t k,
                                                linear_expr  a)
  {
    (void)a.checked();
    for (term& t : a.terms) {
      t.coef = detail::checked_product(t.coef, k);
    }
    a.constant = detail::checked_product(a.constant, k);
    return a;
  }

  //! \brief `a * k`. \throws std::out_of_range as `k * a` does.
  [[nodiscard]] constexpr linear_expr operator*(linear_expr  a,
                                                std::int64_t k)
  {
    return k * std::move(a);
  }

  //! \brief How a linear constraint compares its expression with zero.
  enum class relation : std::uint8_t
  {
    less_equal, //!< `expr <= 0`.
    equal,      //!< `expr == 0`.
    not_equal,  //!< `expr != 0`.
  };

  //! \brief A linear constraint `expr rel 0`, made by comparing two linear expressions.
  struct linear_constraint
  {
    linear_expr expr;                       //!< The left-hand side minus the right-hand side.
    relation    rel {relation::less_equal}; //!< The comparison with zero.
  };

  //! \brief `a <= b`.
  [[nodiscard]] constexpr linear_constraint operator<=(const linear_expr& a,
                                                       const linear_expr& b)
  {
    return {.expr = a - b, .rel = relation::less_equal};
  }

  //! \brief `a >= b`.
  [[nodiscard]] constexpr linear_constraint operator>=(const linear_expr& a,
                                                       const linear_expr& b)
  {
    return {.expr = b - a, .rel = relation::less_equal};
  }

  //! \brief `a < b`, that is `a + 1 <= b`.
  [[nodiscard]] constexpr linear_constraint operator<(const linear_expr& a,
                                                      const linear_expr& b)
  {
    return {.expr = a - b + 1, .rel = relation::less_equal};
  }

  //! \brief `a > b`, that is `a >= b + 1`.
  [[nodiscard]] constexpr linear_constraint operator>(const linear_expr& a,
                                                      const linear_expr& b)
  {
    return {.expr = b - a + 1, .rel = relation::less_equal};
  }

  //! \brief `a == b`.
  [[nodiscard]] constexpr linear_constraint operator==(const linear_expr& a,
                                                       const linear_expr& b)
  {
    return {.expr = a - b, .rel = relation::equal};
  }

  //! \brief `a != b`.
  [[nodiscard]] constexpr linear_constraint operator!=(const linear_expr& a,
                                                       const linear_expr& b)
  {
    return {.expr = a - b, .rel = relation::not_equal};
  }

  //! \brief The filtering strength of an `all_different` constraint.
  enum class consistency : std::uint8_t
  {
    value,  //!< A fixed variable's value is removed from the others' domains: cheap, weak.
    domain, //!< Every value without a support is removed (Régin's matching-based algorithm).
    bounds, //!< Every bound without a support among the others' intervals moves (Hall intervals): between the two.
  };

  //! \brief How a Boolean variable is tied to a linear constraint.
  enum class reification : std::uint8_t
  {
    equivalence, //!< `b ↔ c`.
    implication, //!< `b → c` (half-reification).
  };

  //! \brief The kind of a posted constraint.
  enum class constraint_kind : std::uint8_t
  {
    linear,         //!< `Σ data[i]·vars[i] rel rhs`.
    reified_linear, //!< `b ↔ (Σ data[i]·vars[i] rel rhs)` or `b → (…)`, per `mode`.
    all_different,  //!< `vars[i] + data[i]` pairwise distinct.
    element,        //!< `vars[1] = data[vars[0] - rhs]`.
    var_element,    //!< `vars[1] = vars[2 + vars[0] - rhs]`.
    table,          //!< `(vars…)` is one of the tuples laid end to end in `data`.
    clause,         //!< `∨ (vars[i] == data[i])`, over Boolean variables.
    minimum,        //!< `vars[0] = min(vars[1…])`.
    maximum,        //!< `vars[0] = max(vars[1…])`.
    abs,            //!< `vars[0] = |vars[1]|`.
    times,          //!< `vars[0] = vars[1] · vars[2]`.
  };

  //! \brief One posted constraint, as plain data. The meaning of each field depends on `kind`.
  struct constraint
  {
    constraint_kind            kind  {constraint_kind::linear};  //!< What it constrains.
    relation                   rel   {relation::less_equal};     //!< The comparison (linear kinds).
    reification                mode  {reification::equivalence}; //!< The tie to `b` (reified_linear).
    consistency                level {consistency::domain};      //!< The filtering strength (all_different).
    std::uint32_t              b     {0};                        //!< The Boolean variable (reified_linear).
    std::int64_t               rhs   {0};                        //!< The right-hand side (linear kinds).
    std::vector<std::uint32_t> vars;                             //!< The variables.
    std::vector<std::int64_t>  data;                             //!< Coefficients, offsets, values or tuples.
  };

  /*!
   * \brief A constraint model: variables with their initial domains, constraints, and an optional objective.
   *
   *        Every posting function validates its arguments and throws on a malformed constraint; a constraint that
   *        merely cannot hold (`x < x`) is accepted, and makes the model unsatisfiable.
   */
  class model
  {
  public:

    /*!
     * \brief A new integer variable with domain `[lo, hi]`.
     * \throws std::invalid_argument if `lo > hi`.
     * \throws std::out_of_range     if a bound lies outside `[-value_limit, value_limit]`.
     * \throws std::length_error     if the domain has more than `max_domain_width` values.
     */
    constexpr var int_var(std::int64_t lo,
                          std::int64_t hi)
    {
      return var {domains_.add_interval(lo, hi)};
    }

    /*!
     * \brief A new integer variable whose domain is exactly \p values (in any order).
     * \throws std::invalid_argument if \p values is empty.
     * \throws std::out_of_range     if a value lies outside `[-value_limit, value_limit]`.
     * \throws std::length_error     if the values span more than `max_domain_width` integers.
     */
    constexpr var int_var(const std::vector<std::int64_t>& values)
    {
      return var {domains_.add_values(values)};
    }

    //! \brief A new Boolean variable: an integer variable over `{0, 1}`, 1 meaning true.
    constexpr var bool_var()
    {
      return int_var(0, 1);
    }

    //! \brief The number of variables.
    [[nodiscard]] constexpr std::size_t var_count() const noexcept
    {
      return domains_.var_count();
    }

    /*!
     * \brief The initial domain of \p x, in increasing order.
     * \throws std::out_of_range if \p x is not a variable of this model.
     */
    [[nodiscard]] constexpr std::vector<std::int64_t> domain(var x) const
    {
      check_var(x);
      return domains_.values(x.id);
    }

    /*!
     * \brief Posts the linear constraint \p c (`x + y <= 3`, `2 * x == y`, `x != y + 1`, …).
     * \param c     The linear constraint.
     * \param level `bounds` (default) or `domain` (exact domain filtering for small linear equalities).
     * \throws std::out_of_range if a variable is not of this model, or a coefficient, the constant or the sum of the
     *         terms' magnitudes exceeds `linear_limit`.
     */
    constexpr void add(const linear_constraint& c,
                       consistency              level = consistency::bounds)
    {
      constraint out {make_linear(c)};
      out.level = level;
      constraints_.push_back(std::move(out));
    }

    /*!
     * \brief Posts `b ↔ c`: the Boolean variable \p b is 1 exactly when \p c holds.
     * \throws std::invalid_argument if \p b is not Boolean (its domain not within `{0, 1}`).
     * \throws std::out_of_range     as `add` does.
     */
    constexpr void reify(var                      b,
                         const linear_constraint& c)
    {
      add_reified(b, c, reification::equivalence);
    }

    /*!
     * \brief Posts `b → c`: when the Boolean variable \p b is 1, \p c holds.
     * \throws std::invalid_argument if \p b is not Boolean.
     * \throws std::out_of_range     as `add` does.
     */
    constexpr void imply(var                      b,
                         const linear_constraint& c)
    {
      add_reified(b, c, reification::implication);
    }

    /*!
     * \brief Posts that the variables of \p xs take pairwise distinct values.
     * \param xs    The variables.
     * \param level `domain` (Régin's filtering), `bounds` (Hall intervals) or `value` (removal of fixed values).
     * \throws std::out_of_range if a variable is not of this model.
     */
    constexpr void all_different(const std::vector<var>& xs,
                                 consistency             level = consistency::domain)
    {
      all_different(xs, std::vector<std::int64_t>(xs.size(), 0), level);
    }

    /*!
     * \brief Posts that the values `xs[i] + offsets[i]` are pairwise distinct (the diagonals of N-queens).
     * \throws std::invalid_argument if the two vectors differ in length.
     * \throws std::out_of_range     if a variable is not of this model, or an offset exceeds `value_limit` in
     *                               magnitude.
     */
    constexpr void all_different(const std::vector<var>&          xs,
                                 const std::vector<std::int64_t>& offsets,
                                 consistency                      level = consistency::domain)
    {
      if (offsets.size() != xs.size()) {
        throw std::invalid_argument("logical::csp::model::all_different: one offset per variable is needed");
      }
      for (const std::int64_t o : offsets) {
        if (o < -value_limit || o > value_limit) {
          throw std::out_of_range("logical::csp::model::all_different: an offset exceeds value_limit");
        }
      }
      constraint c {make(constraint_kind::all_different)};
      c.level = level;
      c.vars  = ids(xs);
      c.data  = offsets;
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts `result = values[index - index_offset]`, the array indexed from \p index_offset (default 0).
     * \param index        The index variable.
     * \param values       The constant array.
     * \param result       The result variable.
     * \param index_offset The index corresponding to `values[0]` (default `0`).
     * \throws std::invalid_argument if \p values is empty.
     * \throws std::out_of_range     if a variable is not of this model, or \p index_offset exceeds `value_limit` in
     *                               magnitude.
     */
    constexpr void element(var                              index,
                           const std::vector<std::int64_t>& values,
                           var                              result,
                           std::int64_t                     index_offset = 0)
    {
      if (values.empty()) {
        throw std::invalid_argument("logical::csp::model::element: the array is empty");
      }
      if (index_offset < -value_limit || index_offset > value_limit) {
        throw std::out_of_range("logical::csp::model::element: index_offset exceeds value_limit");
      }
      constraint c {make(constraint_kind::element)};
      c.rhs  = index_offset;
      c.vars = ids({index, result});
      c.data = values;
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts `result = xs[index - index_offset]`, where \p xs is an array of variables indexed from
     *        \p index_offset (default 0).
     * \param index        The index variable.
     * \param xs           The variable array.
     * \param result       The result variable.
     * \param index_offset The index corresponding to `xs[0]` (default `0`).
     * \throws std::invalid_argument if \p xs is empty.
     * \throws std::out_of_range     if a variable is not of this model, or \p index_offset exceeds `value_limit` in
     *                               magnitude.
     */
    constexpr void element_var(var                     index,
                               const std::vector<var>& xs,
                               var                     result,
                               std::int64_t            index_offset = 0)
    {
      if (xs.empty()) {
        throw std::invalid_argument("logical::csp::model::element_var: the array is empty");
      }
      if (index_offset < -value_limit || index_offset > value_limit) {
        throw std::out_of_range("logical::csp::model::element_var: index_offset exceeds value_limit");
      }
      constraint c {make(constraint_kind::var_element)};
      c.rhs  = index_offset;
      c.vars = ids({index, result});
      const std::vector<std::uint32_t> elem_ids {ids(xs)};
      c.vars.insert(c.vars.end(), elem_ids.begin(), elem_ids.end());
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts that the tuple `(xs[0], …, xs[k-1])` equals one of \p tuples (an extensional constraint, filtered
     *        by compact-table). No tuple at all makes the model unsatisfiable.
     * \throws std::invalid_argument if \p xs is empty or a tuple's length is not that of \p xs.
     * \throws std::out_of_range     if a variable is not of this model.
     */
    constexpr void table(const std::vector<var>&                       xs,
                         const std::vector<std::vector<std::int64_t>>& tuples)
    {
      if (xs.empty()) {
        throw std::invalid_argument("logical::csp::model::table: no variable");
      }
      constraint c {make(constraint_kind::table)};
      c.vars = ids(xs);
      for (const auto& tuple : tuples) {
        if (tuple.size() != xs.size()) {
          throw std::invalid_argument("logical::csp::model::table: a tuple's length differs from the arity");
        }
        c.data.insert(c.data.end(), tuple.begin(), tuple.end());
      }
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts the clause `p_1 ∨ … ∨ ¬n_1 ∨ …` over Boolean variables. An empty clause makes the model
     *        unsatisfiable.
     * \throws std::invalid_argument if a variable is not Boolean.
     * \throws std::out_of_range     if a variable is not of this model.
     */
    constexpr void clause(const std::vector<var>& positive,
                          const std::vector<var>& negative)
    {
      constraint c {make(constraint_kind::clause)};
      for (const var x : positive) {
        c.vars.push_back(check_bool(x));
        c.data.push_back(1);
      }
      for (const var x : negative) {
        c.vars.push_back(check_bool(x));
        c.data.push_back(0);
      }
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts `y = min(xs)`.
     * \throws std::invalid_argument if \p xs is empty.
     * \throws std::out_of_range     if a variable is not of this model.
     */
    constexpr void minimum(var                     y,
                           const std::vector<var>& xs)
    {
      post_extremum(constraint_kind::minimum, y, xs);
    }

    /*!
     * \brief Posts `y = max(xs)`.
     * \throws std::invalid_argument if \p xs is empty.
     * \throws std::out_of_range     if a variable is not of this model.
     */
    constexpr void maximum(var                     y,
                           const std::vector<var>& xs)
    {
      post_extremum(constraint_kind::maximum, y, xs);
    }

    /*!
     * \brief Posts `y = |x|`.
     * \throws std::out_of_range if a variable is not of this model.
     */
    constexpr void abs(var y,
                       var x)
    {
      constraint c {make(constraint_kind::abs)};
      c.vars = ids({y, x});
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts `z = x · y` (bounds consistency).
     * \throws std::out_of_range if a variable is not of this model.
     */
    constexpr void times(var z,
                         var x,
                         var y)
    {
      constraint c {make(constraint_kind::times)};
      c.vars = ids({z, x, y});
      constraints_.push_back(std::move(c));
    }

    /*!
     * \brief Posts `n = |{i : xs[i] = value}|`, decomposed into one reified equality per variable and a sum.
     * \throws std::out_of_range if a variable is not of this model, or \p value exceeds `value_limit` in magnitude.
     */
    constexpr void count(const std::vector<var>& xs,
                         std::int64_t            value,
                         var                     n)
    {
      if (value < -value_limit || value > value_limit) {
        throw std::out_of_range("logical::csp::model::count: the value exceeds value_limit");
      }
      check_var(n);
      linear_expr sum;
      for (const var x : xs) {
        const var b {bool_var()};
        reify(b, x == value);
        sum = std::move(sum) + b;
      }
      add(sum == n);
    }

    /*!
     * \brief Makes the model an optimisation problem: minimise \p objective. Replaces an earlier objective.
     * \throws std::out_of_range as `add` does.
     */
    constexpr void minimize(const linear_expr& objective)
    {
      set_objective(objective, false);
    }

    /*!
     * \brief Makes the model an optimisation problem: maximise \p objective. Replaces an earlier objective.
     * \throws std::out_of_range as `add` does.
     */
    constexpr void maximize(const linear_expr& objective)
    {
      set_objective(objective, true);
    }

    //! \brief Whether the model has an objective.
    [[nodiscard]] constexpr bool has_objective() const noexcept
    {
      return has_objective_;
    }

    //! \brief Whether the objective is maximised (rather than minimised).
    [[nodiscard]] constexpr bool maximizing() const noexcept
    {
      return maximize_;
    }

    //! \brief The objective, its like terms merged and sorted by variable (meaningful when `has_objective()`).
    [[nodiscard]] constexpr const linear_expr& objective() const noexcept
    {
      return objective_;
    }

    //! \brief The posted constraints, in order.
    [[nodiscard]] constexpr const std::vector<constraint>& constraints() const noexcept
    {
      return constraints_;
    }

    //! \brief The initial domains, for the solver.
    [[nodiscard]] constexpr const detail::domain_store& domains() const noexcept
    {
      return domains_;
    }

  private:

    constexpr void check_var(var x) const
    {
      if (x.id >= domains_.var_count()) {
        throw std::out_of_range("logical::csp::model: not a variable of this model");
      }
    }

    [[nodiscard]] constexpr std::uint32_t check_bool(var x) const
    {
      check_var(x);
      if (domains_.min(x.id) < 0 || domains_.max(x.id) > 1) {
        throw std::invalid_argument("logical::csp::model: a Boolean variable is required");
      }
      return x.id;
    }

    [[nodiscard]] constexpr std::vector<std::uint32_t> ids(const std::vector<var>& xs) const
    {
      std::vector<std::uint32_t> out;
      out.reserve(xs.size());
      for (const var x : xs) {
        check_var(x);
        out.push_back(x.id);
      }
      return out;
    }

    // The expression with its like terms merged (zero coefficients dropped), sorted by variable, checked against
    // linear_limit.
    [[nodiscard]] constexpr linear_expr normalize(const linear_expr& e) const
    {
      linear_expr       out   {e.constant};
      std::vector<term> terms {e.terms};
      for (const term& t : terms) {
        check_var(t.x);
      }
      std::ranges::sort(terms, [](const term& a, const term& b) { return a.x.id < b.x.id; });
      std::int64_t magnitude {0};
      for (std::size_t i {0}; i < terms.size();) {
        std::int64_t coef {0};
        std::size_t  j    {i};
        for (; j < terms.size() && terms[j].x.id == terms[i].x.id; ++j) {
          check_magnitude(terms[j].coef);
          coef += terms[j].coef;
          check_magnitude(coef);
        }
        if (coef != 0) {
          const std::uint32_t x     {terms[i].x.id};
          const std::int64_t  reach {std::max(-domains_.min(x), domains_.max(x))};
          magnitude += (coef < 0 ? -coef : coef) > linear_limit / std::max<std::int64_t>(reach, 1)
                       ? linear_limit + 1
                       : (coef < 0 ? -coef : coef) * reach;
          check_magnitude(magnitude);
          out.terms.push_back(term {.coef = coef, .x = terms[i].x});
        }
        i = j;
      }
      check_magnitude(e.constant);
      return out;
    }

    [[nodiscard]] static constexpr constraint make(constraint_kind kind)
    {
      constraint c;
      c.kind = kind;
      return c;
    }

    static constexpr void check_magnitude(std::int64_t v)
    {
      if (v > linear_limit || v < -linear_limit) {
        throw std::out_of_range("logical::csp::model: a linear constraint exceeds linear_limit");
      }
    }

    [[nodiscard]] constexpr constraint make_linear(const linear_constraint& c) const
    {
      const linear_expr e   {normalize(c.expr)};
      constraint        out {make(constraint_kind::linear)};
      out.rel = c.rel;
      out.rhs = -e.constant;
      for (const term& t : e.terms) {
        out.vars.push_back(t.x.id);
        out.data.push_back(t.coef);
      }
      return out;
    }

    constexpr void add_reified(var                      b,
                               const linear_constraint& c,
                               reification              mode)
    {
      constraint out {make_linear(c)};
      out.kind = constraint_kind::reified_linear;
      out.mode = mode;
      out.b    = check_bool(b);
      constraints_.push_back(std::move(out));
    }

    constexpr void post_extremum(constraint_kind         kind,
                                 var                     y,
                                 const std::vector<var>& xs)
    {
      if (xs.empty()) {
        throw std::invalid_argument("logical::csp::model: minimum or maximum of no variable");
      }
      constraint c                          {make(kind)};
      c.vars = ids({y});
      const std::vector<std::uint32_t> rest {ids(xs)};
      c.vars.insert(c.vars.end(), rest.begin(), rest.end());
      constraints_.push_back(std::move(c));
    }

    constexpr void set_objective(const linear_expr& objective,
                                 bool               maximize)
    {
      objective_     = normalize(objective);
      has_objective_ = true;
      maximize_      = maximize;
    }

    detail::domain_store    domains_;
    std::vector<constraint> constraints_;
    linear_expr             objective_;
    bool                    has_objective_ {false};
    bool                    maximize_      {false};
  };
} // namespace logical::csp

#endif // LOGICAL_CSP_MODEL_HPP

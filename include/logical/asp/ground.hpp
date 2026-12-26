/*!
 * \file ground.hpp
 * \brief The grounder: from a non-ground `program` to a `ground_program`, the rules instantiated over the atoms that
 *        can be derived, simplified by the atoms known to hold.
 *
 *        Predicates are grounded by strongly connected components of their dependency graph (every body literal,
 *        positive or negated, is an edge, and so are the literals of aggregates and conditions; the atoms of a
 *        disjunctive or choice head share a component), lowest first; inside a component, rules are joined by
 *        semi-naive iteration over the atoms derived so far, so that each body instance is met once. Each atom is
 *        *possible* (in some rule head instantiated) and possibly *certain* (derived by a rule whose body holds in
 *        every answer set): a positive literal on a certain atom is dropped from its rule, a negated one drops the
 *        rule, and a negated literal on an atom of a lower component that is not possible is dropped. A stratified
 *        program thus grounds to facts alone. Arithmetic that is undefined (division by zero, overflow, a
 *        non-integer operand) makes its rule instance vanish, as in gringo.
 *
 *        Aggregates, conditional literals and the conditions of choice elements are grounded once the predicates
 *        they read are complete: those predicates must belong to lower components than the rule's head (a
 *        recursive aggregate is refused). An aggregate whose value is decided by the certain and possible atoms is
 *        replaced by its truth value. `X = #agg{...}` with `X` unbound gives one rule instance per value the
 *        aggregate can take.
 */
#ifndef LOGICAL_ASP_GROUND_HPP
#define LOGICAL_ASP_GROUND_HPP

#include "../core/stop.hpp"
#include "../graph/basic_graph.hpp"
#include "../graph/traversal.hpp"
#include "symbol.hpp"
#include "syntax.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace logical::asp {

  //! \brief A conjunction of literals over the undecided atoms of a `ground_program` (and of its aggregates).
  struct ground_body
  {
    std::vector<std::uint32_t> positive;           //!< The atoms that must hold.
    std::vector<std::uint32_t> negative;           //!< The atoms under `not`.
    std::vector<std::uint32_t> double_negative;    //!< The atoms under `not not` (they must hold, without support).
    std::vector<std::uint32_t> aggregates;         //!< The aggregates that must hold.
    std::vector<std::uint32_t> negated_aggregates; //!< The aggregates under `not`.
  };

  /*!
   * \brief A ground rule over the atoms of a `ground_program`, by index: a view on the program's storage, valid while
   *        the program lives unchanged.
   */
  struct ground_rule
  {
    bool                           choice {false};     //!< A choice rule `{h1; ...; hn} :- body` rather than a disjunction.
    std::span<const std::uint32_t> head;               //!< The head atoms; none (and not a choice) for a constraint.
    std::span<const std::uint32_t> positive;           //!< The atoms that must hold.
    std::span<const std::uint32_t> negative;           //!< The atoms under `not`.
    std::span<const std::uint32_t> double_negative;    //!< The atoms under `not not` (they must hold, without support).
    std::span<const std::uint32_t> aggregates;         //!< The aggregates that must hold.
    std::span<const std::uint32_t> negated_aggregates; //!< The aggregates under `not`.
  };

  //! \brief A tuple of a ground aggregate: its weight, and the conditions any of which makes it count.
  struct ground_element
  {
    std::int64_t             weight {1}; //!< Its weight (`#sum`), value (`#min`, `#max`), or 1 (`#count`).
    std::vector<ground_body> conditions; //!< Its conditions (without aggregates); an empty body always holds.
  };

  /*!
   * \brief A bound of a ground aggregate, `value(aggregate) op bound`, with `op` one of `>=`, `<=`, `=`, `!=`.
   *
   *        `#inf` and `#sup` (the values of an empty `#max` and `#min`) are the least and greatest 64-bit integers.
   */
  struct ground_guard
  {
    comparison   op    {comparison::greater_equal}; //!< The comparison.
    std::int64_t bound {0};                         //!< The bound.
  };

  //! \brief A ground aggregate: it holds when its value satisfies every guard.
  struct ground_aggregate
  {
    aggregate_function          function {aggregate_function::count}; //!< The function.
    std::vector<ground_element> elements;                             //!< The distinct tuples.
    std::vector<ground_guard>   guards;                               //!< The bounds.
    bool                        conditional {false};                  //!< Whether it stands for `L : C`, as the count of C's instances with L false, at most 0.
  };

  //! \brief A term of the objective: `weight` added at `priority` when one of `conditions` holds.
  struct ground_minimize
  {
    std::int64_t             weight   {0}; //!< Its weight (negated for `#maximize`).
    std::int64_t             priority {0}; //!< Its priority; higher priorities are optimised first.
    std::vector<ground_body> conditions;   //!< Its conditions; an empty body always holds.
  };

  /*!
   * \brief A ground program: the atoms that are true for sure (facts), the undecided atoms, the rules and aggregates
   *        over the latter, and the objective.
   */
  class ground_program
  {
  public:

    constexpr ground_program() = default;

    //! \brief The number of undecided atoms.
    [[nodiscard]] constexpr std::size_t atom_count() const noexcept
    {
      return atoms_.size();
    }

    //! \brief The undecided atom `a` as a term (`p(1,a)`, `-q`).
    [[nodiscard]] constexpr symbol atom(std::uint32_t a) const
    {
      return atoms_.at(a);
    }

    //! \brief Whether answers show the undecided atom `a`.
    [[nodiscard]] constexpr bool shown(std::uint32_t a) const
    {
      return detail::bit_at(shown_, a);
    }

    //! \brief The atoms true in every answer set (facts and their consequences).
    [[nodiscard]] constexpr const std::vector<symbol>& facts() const noexcept
    {
      return facts_;
    }

    //! \brief The facts that answers show.
    [[nodiscard]] constexpr const std::vector<symbol>& shown_facts() const noexcept
    {
      return shown_facts_;
    }

    //! \brief The rules, as views (see `ground_rule`), indexed from 0 and iterable.
    class rule_list
    {
    public:

      //! \brief An iterator over the rules, yielding views.
      class iterator
      {
      public:

        using value_type      = ground_rule;        //!< The view.
        using difference_type = std::ptrdiff_t;     //!< Signed distance.

        constexpr iterator() = default;

        //! \brief The rule `k` of `program`.
        constexpr iterator(const ground_program* program,
                           std::size_t           k) noexcept
          : program_ {program}, k_ {k}
        {}

        //! \brief The rule here.
        [[nodiscard]] constexpr ground_rule operator*() const
        {
          return program_->rule(k_);
        }

        //! \brief The next rule.
        constexpr iterator& operator++() noexcept
        {
          ++k_;
          return *this;
        }

        //! \brief The next rule, returning this one.
        constexpr iterator operator++(int) noexcept
        {
          const iterator here {*this};
          ++k_;
          return here;
        }

        //! \brief Whether both stand at the same rule.
        [[nodiscard]] constexpr bool operator==(const iterator& other) const noexcept
        {
          return k_ == other.k_;
        }

      private:

        const ground_program* program_ {nullptr};
        std::size_t           k_       {0};
      };

      //! \brief The rules of `program`.
      constexpr explicit rule_list(const ground_program& program) noexcept : program_ {&program}
      {}

      //! \brief The number of rules.
      [[nodiscard]] constexpr std::size_t size() const noexcept
      {
        return program_->extents_.size();
      }

      //! \brief Whether there is none.
      [[nodiscard]] constexpr bool empty() const noexcept
      {
        return program_->extents_.empty();
      }

      //! \brief Rule `k` (from 0).
      [[nodiscard]] constexpr ground_rule operator[](std::size_t k) const
      {
        return program_->rule(k);
      }

      //! \brief The first rule.
      [[nodiscard]] constexpr iterator begin() const noexcept
      {
        return {program_, 0};
      }

      //! \brief Past the last rule.
      [[nodiscard]] constexpr iterator end() const noexcept
      {
        return {program_, size()};
      }

    private:

      const ground_program* program_;
    };

    //! \brief The rules.
    [[nodiscard]] constexpr rule_list rules() const noexcept
    {
      return rule_list {*this};
    }

    //! \brief Rule `k` (from 0).
    [[nodiscard]] constexpr ground_rule rule(std::size_t k) const
    {
      const extent&                        e   {extents_[k]};
      const std::span<const std::uint32_t> all {rule_atoms_};
      return {.choice             = e.choice,
              .head               = all.subspan(e.start, e.ends[0] - e.start),
              .positive           = all.subspan(e.ends[0], e.ends[1] - e.ends[0]),
              .negative           = all.subspan(e.ends[1], e.ends[2] - e.ends[1]),
              .double_negative    = all.subspan(e.ends[2], e.ends[3] - e.ends[2]),
              .aggregates         = all.subspan(e.ends[3], e.ends[4] - e.ends[3]),
              .negated_aggregates = all.subspan(e.ends[4], e.ends[5] - e.ends[4])};
    }

    //! \brief The aggregates the rule bodies and objective conditions refer to.
    [[nodiscard]] constexpr const std::vector<ground_aggregate>& aggregates() const noexcept
    {
      return aggregates_;
    }

    //! \brief The terms of the objective (empty when the program has none).
    [[nodiscard]] constexpr const std::vector<ground_minimize>& objective() const noexcept
    {
      return objective_;
    }

    //! \brief Whether grounding already found an integrity constraint violated: there is no answer set.
    [[nodiscard]] constexpr bool inconsistent() const noexcept
    {
      return inconsistent_;
    }

    //! \brief The terms the atoms are made of.
    [[nodiscard]] constexpr const symbol_store& symbols() const noexcept
    {
      return symbols_;
    }

    //! \brief The text of term `s`.
    [[nodiscard]] constexpr std::string to_string(symbol s) const
    {
      return symbols_.to_string(s);
    }

  private:

    friend class grounder;

    symbol_store                  symbols_;
    std::vector<symbol>           atoms_;
    std::vector<bool>             shown_;
    std::vector<symbol>           facts_;
    std::vector<symbol>           shown_facts_;
    // A rule's six lists, one after the other in `rule_atoms_` from `start`, each ending at its `ends`.
    struct extent
    {
      std::uint32_t                start  {0};
      std::array<std::uint32_t, 6> ends   {};
      bool                         choice {false};
    };

    // Appends a rule: its head, then the lists of `body`.
    constexpr void add_rule(bool                              choice,
                            const std::vector<std::uint32_t>& head,
                            const ground_body&                body)
    {
      extent      e {.start = detail::offset(rule_atoms_.size(), "logical::asp: too many atoms in the ground rules"), .ends = {}, .choice = choice};
      std::size_t list {0};
      for (const std::vector<std::uint32_t>* part : {&head, &body.positive, &body.negative, &body.double_negative,
                                                     &body.aggregates, &body.negated_aggregates}) {
        rule_atoms_.insert(rule_atoms_.end(), part->begin(), part->end());
        e.ends[list] = detail::offset(rule_atoms_.size(), "logical::asp: too many atoms in the ground rules");
        ++list;
      }
      extents_.push_back(e);
    }

    std::vector<std::uint32_t>    rule_atoms_; // the atoms and aggregates of every rule's lists
    std::vector<extent>           extents_;
    std::vector<ground_aggregate> aggregates_;
    std::vector<ground_minimize>  objective_;
    bool                          inconsistent_ {false};
  };

  //! \brief The limits of a grounding: with function terms or arithmetic a program's may be infinite (`n(X+1) :- n(X).`).
  struct grounding_options
  {
    std::uint64_t max_size {std::uint64_t {1} << 23U}; //!< The ground atoms, rules and aggregate conditions kept, at most, and the values of one term with intervals.
    stop_flag     stop     {nullptr};                  //!< An atomic<bool> stop flag, or nullptr.
  };

  /*!
   * \brief Grounds a program (see the file's description); one use.
   */
  class grounder
  {
  public:

    /*!
     * \brief A grounder of `p`, within the limits of `options`.
     * \throws std::invalid_argument On an unsafe rule (a variable that no positive literal, `X = t`, interval or
     *         assignment aggregate binds), an interval outside a head or an `X = a..b`, anonymous variables outside
     *         atoms, a recursive aggregate or condition, or a cyclic `#const` definition (`#const a = b. #const b = a.`).
     * \throws std::length_error When the facts exceed `options.max_size`.
     * \throws std::runtime_error When `options.stop` is raised while the facts are loaded.
     */
    constexpr explicit grounder(const program&           p,
                                const grounding_options& options = {})
      : options_ {options}, symbols_ {p.symbols()}, terms_ {p.terms()}, predicates_ {p.predicates()}, constants_ {p.constants()},
        show_selected_ {p.show_selected()}
    {
      // The `#const` definitions resolved among themselves, in any order (as clingo): each to the end of its chain.
      for (auto& [name, defined] : constants_) {
        std::size_t steps {0};
        while (symbols_.kind(defined) == symbol_kind::constant) {
          const auto next {std::ranges::find_if(constants_, [&](const auto& c) { return symbols_.name(defined) == c.first; })};
          if (next == constants_.end()) {
            break;
          }
          if (++steps > constants_.size()) {
            throw std::invalid_argument("logical::asp: cyclic constant definition: " + name);
          }
          defined = next->second;
        }
      }
      for (term_node& t : terms_) {
        if (t.op == term_op::value) {
          t.value = resolved(t.value);
        }
      }
      for (const rule_syntax& r : p.rules()) {
        prepare(r);
      }
      // The facts of plain values are atoms true from the start, a constant argument resolved as in terms.
      pred_data_.resize(predicates_.size());
      std::vector<symbol> args;
      std::size_t         loaded {0};
      for (const fact_syntax& f : p.facts()) {
        if ((++loaded & 1023U) == 0U && stop_requested(options_.stop)) {
          throw std::runtime_error("logical::asp: grounding stopped");
        }
        const auto first {p.fact_arguments().begin() + f.first};
        args.assign(first, first + predicates_[f.predicate].arity);
        for (symbol& a : args) {
          a = resolved(a);
        }
        derive(atom_id(f.predicate, atom_term(f.predicate, args)), true);
      }
      for (const minimize_syntax& m : p.objective()) {
        objective_syntax_.push_back(m);
      }
      for (const std::uint32_t s : p.shown()) {
        if (s >= shown_predicates_.size()) {
          shown_predicates_.resize(s + 1, false);
        }
        shown_predicates_[s] = true;
      }
    }

    /*!
     * \brief Grounds the program.
     * \throws std::length_error When the grounding outgrows `max_size`.
     * \throws std::runtime_error When stopped.
     */
    constexpr ground_program run()
    {
      pred_data_.resize(predicates_.size());
      const std::vector<std::vector<std::uint32_t>> order {components()};
      for (prepared_rule& r : rules_) {
        r.plans.push_back(make_plan(r.body, r.variables, std::vector<bool>(r.variables, false), no_symbol, r));
        for (const std::uint32_t k : r.recursive) {
          r.plans.push_back(make_plan(r.body, r.variables, std::vector<bool>(r.variables, false), k, r));
        }
        plan_conditions(r);
      }
      for (const std::vector<std::uint32_t>& component : order) {
        ground_component(component);
      }
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        if (rules_[k].component == no_symbol) {
          ground_rule_once(k); // integrity constraints, once every predicate is complete
        }
      }
      ground_objective();
      classical_negation();
      return finish();
    }

  private:

    // `value`, or the value of the `#const` it names (the definitions already resolved among themselves).
    [[nodiscard]] constexpr symbol resolved(symbol value) const
    {
      if (symbols_.kind(value) == symbol_kind::constant) {
        for (const auto& [name, defined] : constants_) {
          if (symbols_.name(value) == name) {
            return defined;
          }
        }
      }
      return value;
    }

    enum class status : std::uint8_t
    {
      none,
      possible,
      certain,
    };

    enum class truth : std::uint8_t
    {
      no,
      yes,
      unknown,
    };

    struct atom_entry
    {
      symbol        term      {no_symbol};
      std::uint32_t predicate {0};
      std::uint32_t position  {0}; // in its predicate's list, once possible
      status        state     {status::none};
    };

    //! \brief Positions of a predicate's atoms that agree on some arguments, newest first.
    struct index
    {
      std::vector<std::uint32_t> positions; // the argument positions hashed
      std::vector<std::uint64_t> keys;
      std::vector<std::uint32_t> heads;     // newest position + 1
      std::vector<std::uint32_t> next;      // per atom position: the next older position + 1, or 0
      std::size_t                used {0};

      [[nodiscard]] constexpr std::uint32_t newest(std::uint64_t key) const
      {
        if (keys.empty()) {
          return 0;
        }
        const std::size_t mask {keys.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(key) & mask};
        while (keys[s] != 0 && keys[s] != key) {
          s = (s + 1) & mask;
        }
        return keys[s] == key ? heads[s] : 0;
      }

      constexpr void link(std::uint64_t key,
                          std::uint32_t position)
      {
        if (2 * (used + 1) > keys.size()) {
          grow();
        }
        const std::size_t mask {keys.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(key) & mask};
        while (keys[s] != 0 && keys[s] != key) {
          s = (s + 1) & mask;
        }
        if (keys[s] == 0) {
          keys[s] = key;
          ++used;
        }
        next.push_back(heads[s]);
        heads[s] = position + 1;
      }

      constexpr void grow()
      {
        const std::vector<std::uint64_t> old_keys  {std::move(keys)};
        const std::vector<std::uint32_t> old_heads {std::move(heads)};
        keys.assign(old_keys.empty() ? 16 : 2 * old_keys.size(), 0);
        heads.assign(keys.size(), 0);
        const std::size_t mask {keys.size() - 1};
        for (std::size_t k {0}; k < old_keys.size(); ++k) {
          if (old_keys[k] != 0) {
            std::size_t s {static_cast<std::size_t>(old_keys[k]) & mask};
            while (keys[s] != 0) {
              s = (s + 1) & mask;
            }
            keys[s]  = old_keys[k];
            heads[s] = old_heads[k];
          }
        }
      }
    };
    struct predicate_data
    {
      std::vector<std::uint32_t> atoms;             // possible atoms, in the order they became possible
      std::vector<index>         indexes;
      std::uint32_t              component {0};
      bool                       grounded  {false}; // its component is done: its possible atoms are final
    };

    enum class step_kind : std::uint8_t
    {
      match,       // a positive literal: scan or index lookup, then match
      lookup,      // a positive literal with every argument bound
      assign,      // X = t (pattern side unbound), possibly over an interval
      test,        // a comparison with both sides bound
      negative,    // not a / not not a, every argument bound
      aggregate,   // an aggregate, its global variables bound (but for an assigned one)
      conditional, // L : C, its global variables bound
    };

    struct step
    {
      step_kind     kind         {step_kind::test};
      std::uint32_t literal      {0};         // index into the literal list
      std::uint32_t index        {no_symbol}; // match: the predicate index used, or no_symbol for a scan
      bool          pattern_left {false};     // assign: the left side is the pattern
      std::uint32_t assigned     {no_symbol}; // aggregate: the variable its `=` guard binds, if any
      bool          deferred     {false};     // aggregate, conditional: it reads its rule's component (grounded later)
    };


    // A literal list to join (a body, a condition), its plan, and the plans of its nested conditions.
    struct query
    {
      std::vector<step>  steps;
      std::vector<query> nested; // per literal: the plan of its aggregate's elements or conditional's condition
    };

    // An aggregate or conditional literal over its rule's component, grounded once the component is complete.
    struct pending
    {
      std::uint32_t         aggregate {0};
      const literal_syntax* literal   {nullptr};
      const query*          plans     {nullptr};
      std::vector<symbol>   binding;
    };
    struct prepared_rule
    {
      std::vector<atom_syntax>           head;
      std::vector<literal_syntax>        body;
      std::uint32_t                      variables {0};
      std::vector<std::string>           names;
      std::size_t                        line      {0};
      bool                               choice    {false};
      std::vector<choice_element_syntax> choices;
      std::vector<guard_syntax>          guards;
      std::vector<query>                 plans;      // [0]: no literal first; [1 + i]: recursive literal i first
      std::vector<std::uint32_t>         recursive;  // the body literals on predicates of the head's component
      std::vector<query>                 conditions; // per choice element: the plan of its condition
      std::uint32_t                      component {no_symbol};
    };
    struct range
    {
      std::uint32_t low  {0};
      std::uint32_t high {std::numeric_limits<std::uint32_t>::max()};
    };
    struct raw_body
    {
      std::vector<std::pair<std::uint32_t, literal_sign>> literals;
      std::vector<std::pair<std::uint32_t, bool>>         aggregates; // (raw aggregate, negated)
    };
    struct raw_rule
    {
      bool                       choice {false};
      std::vector<std::uint32_t> head;
      raw_body                   body;
    };
    struct raw_element
    {
      symbol                tuple  {no_symbol};
      std::int64_t          weight {1};
      std::vector<raw_body> conditions;
    };
    struct raw_aggregate
    {
      aggregate_function        function    {aggregate_function::count};
      std::uint32_t             elements    {0}; // into element_sets_
      std::vector<ground_guard> guards;
      bool                      conditional {false};
    };
    struct raw_minimize
    {
      symbol                key      {no_symbol};
      std::int64_t          weight   {0};
      std::int64_t          priority {0};
      std::vector<raw_body> conditions;
    };

    // One way a step holds, for the body: the literal kept, or the aggregate kept.
    struct frame
    {
      std::size_t                                   trail   {0};
      std::uint32_t                                 cursor  {0};         // match: next position + 1; assign: next value
      bool                                          started {false};
      std::uint32_t                                 atom    {no_symbol}; // the atom met, for the body
      bool                                          keep    {false};     // the literal stays in the ground body
      std::vector<symbol>                           values;
      std::vector<std::pair<symbol, std::uint32_t>> outcomes;            // aggregate: (value bound, raw aggregate or no_symbol)
      std::uint32_t                                 aggregate {no_symbol};
    };

    // -- Preparation ----------------------------------------------------------------------------------------------

    [[noreturn]] static void refuse(std::size_t        line,
                                    const std::string& what)
    {
      throw std::invalid_argument("line " + std::to_string(line) + ": " + what);
    }

    [[noreturn]] static void unsafe(std::size_t                     line,
                                    const std::vector<std::string>& names,
                                    std::uint32_t                   variable)
    {
      refuse(line, "unsafe variable " + (names[variable] == "_" ? std::string {"_ (anonymous)"} : names[variable]));
    }

    // The variables of term `root`: those outside arithmetic (a match binds them) and those under it.
    constexpr void variables_of(std::uint32_t               root,
                                std::vector<std::uint32_t>& binding,
                                std::vector<std::uint32_t>& arithmetic) const
    {
      std::vector<std::pair<std::uint32_t, bool>> stack {{root, false}};
      while (!stack.empty()) {
        const auto [n, under] {stack.back()};
        stack.pop_back();
        const term_node& t {terms_[n]};
        if (t.ground) {
          continue;
        }
        if (t.op == term_op::variable) {
          (under ? arithmetic : binding).push_back(t.variable);
          continue;
        }
        const bool    arithmetic_op {t.op != term_op::function};
        if (!under && arithmetic_op) {
          const std::uint32_t x {invertible(n)};
          if (x != no_symbol) {
            binding.push_back(x); // a match solves for it
            continue;
          }
        }
        std::uint32_t child         {n};
        for (std::uint32_t k {0}; k < t.arity; ++k) {
          child = child - 1;
          stack.emplace_back(child, under || arithmetic_op);
          child = child - terms_[child].size + 1;
        }
      }
    }

    [[nodiscard]] constexpr std::vector<std::uint32_t> all_variables(std::uint32_t root) const
    {
      std::vector<std::uint32_t> out;
      std::vector<std::uint32_t> arithmetic;
      variables_of(root, out, arithmetic);
      out.insert(out.end(), arithmetic.begin(), arithmetic.end());
      return out;
    }

    // Every variable of a literal (nested ones included).
    constexpr void literal_variables(const literal_syntax&       l,
                                     std::vector<std::uint32_t>& out) const
    {
      std::vector<const literal_syntax*> stack {&l};
      const auto                         add = [&](std::uint32_t root) {
                                                 for (const std::uint32_t v : all_variables(root)) {
                                                   out.push_back(v);
                                                 }
                                               };
      while (!stack.empty()) {
        const literal_syntax& x {*stack.back()};
        stack.pop_back();
        switch (x.kind) {
          case literal_kind::comparison:
            add(x.left);
            add(x.right);
            break;
          case literal_kind::aggregate:
            for (const guard_syntax& g : x.aggregate.guards) {
              add(g.term);
            }
            for (const aggregate_element_syntax& e : x.aggregate.elements) {
              for (const std::uint32_t t : e.terms) {
                add(t);
              }
              for (const literal_syntax& c : e.condition) {
                stack.push_back(&c);
              }
            }
            break;
          default:
            for (const std::uint32_t a : x.atom.arguments) {
              add(a);
            }
            for (const literal_syntax& c : x.condition) {
              stack.push_back(&c);
            }
            break;
        }
      }
    }

    // The atoms' predicates a literal reads.
    static constexpr void literal_predicates(const literal_syntax&       l,
                                             std::vector<std::uint32_t>& out)
    {
      std::vector<const literal_syntax*> stack {&l};
      while (!stack.empty()) {
        const literal_syntax& x {*stack.back()};
        stack.pop_back();
        if (x.kind == literal_kind::atom || x.kind == literal_kind::conditional) {
          out.push_back(x.atom.predicate);
        }
        for (const literal_syntax& c : x.condition) {
          stack.push_back(&c);
        }
        for (const aggregate_element_syntax& e : x.aggregate.elements) {
          for (const literal_syntax& c : e.condition) {
            stack.push_back(&c);
          }
        }
      }
    }

    // Checks a simple literal (in a body or condition): intervals and anonymous variables where allowed.
    constexpr void check_simple(const literal_syntax&           l,
                                std::size_t                     line,
                                const std::vector<std::string>& names) const
    {
      if (l.kind == literal_kind::comparison) {
        for (const std::uint32_t side : {l.left, l.right}) {
          for (const std::uint32_t v : all_variables(side)) {
            if (names[v] == "_") {
              refuse(line, "an anonymous variable in a comparison");
            }
          }
        }
        const bool assignment {l.op == comparison::equal};
        if (terms_[l.left].multiple || (terms_[l.right].multiple && !assignment)) {
          refuse(line, "an interval in a body outside 'X = a..b'");
        }
        return;
      }
      for (const std::uint32_t a : l.atom.arguments) {
        if (terms_[a].multiple) {
          refuse(line, "an interval in a body atom");
        }
      }
    }

    constexpr void prepare(const rule_syntax& source)
    {
      prepared_rule r {.head       = source.head,
                       .body       = {},
                       .variables  = source.variables,
                       .names      = source.names,
                       .line       = source.line,
                       .choice     = source.choice,
                       .choices    = source.choices,
                       .guards     = source.guards,
                       .plans      = {},
                       .recursive  = {},
                       .conditions = {},
                       .component  = no_symbol};
      std::vector<std::uint32_t> head_variables;
      for (const atom_syntax& h : r.head) {
        for (const std::uint32_t a : h.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            head_variables.push_back(v);
          }
        }
      }
      for (const guard_syntax& g : r.guards) {
        for (const std::uint32_t v : all_variables(g.term)) {
          head_variables.push_back(v);
        }
      }
      for (const choice_element_syntax& e : r.choices) {
        for (const std::uint32_t a : e.atom.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            head_variables.push_back(v);
          }
        }
        for (const literal_syntax& c : e.condition) {
          check_simple(c, r.line, r.names);
        }
      }
      for (const std::uint32_t v : head_variables) {
        if (r.names[v] == "_") {
          refuse(r.line, "an anonymous variable in a head");
        }
      }
      for (const literal_syntax& l : source.body) {
        if (l.kind == literal_kind::aggregate || l.kind == literal_kind::conditional) {
          for (const literal_syntax& c : l.condition) {
            check_simple(c, r.line, r.names);
          }
          for (const aggregate_element_syntax& e : l.aggregate.elements) {
            for (const literal_syntax& c : e.condition) {
              check_simple(c, r.line, r.names);
            }
            for (const std::uint32_t t : e.terms) {
              if (terms_[t].multiple) {
                refuse(r.line, "an interval in an aggregate element");
              }
            }
          }
          r.body.push_back(l);
          continue;
        }
        check_simple(l, r.line, r.names);
        if (l.kind == literal_kind::comparison || l.sign == literal_sign::positive) {
          r.body.push_back(l);
          continue;
        }
        r.body.push_back(project(l, r));
      }
      rules_.push_back(std::move(r));
    }

    // `not p(X, _)`: the anonymous variables are projected away by an auxiliary predicate.
    constexpr literal_syntax project(const literal_syntax& l,
                                     const prepared_rule&  r)
    {
      std::vector<std::uint32_t> named;
      bool                       projected {false};
      for (const std::uint32_t a : l.atom.arguments) {
        for (const std::uint32_t v : all_variables(a)) {
          if (r.names[v] == "_") {
            projected = true;
          }
          else if (std::ranges::find(named, v) == named.end()) {
            named.push_back(v);
          }
        }
      }
      if (!projected) {
        return l;
      }
      const auto aux {static_cast<std::uint32_t>(predicates_.size())};
      predicates_.push_back({.name = "#p" + std::to_string(aux), .arity = static_cast<std::uint32_t>(named.size()), .negated = false});
      atom_syntax projection {.predicate = aux, .arguments = {}};
      for (const std::uint32_t v : named) {
        terms_.push_back({.op = term_op::variable, .size = 1, .arity = 0, .value = no_symbol, .variable = v, .ground = false});
        projection.arguments.push_back(static_cast<std::uint32_t>(terms_.size() - 1));
      }
      literal_syntax positive {l};
      positive.sign                 = literal_sign::positive;
      rules_.push_back({.head       = {projection},
                        .body       = {positive},
                        .variables  = r.variables,
                        .names      = r.names,
                        .line       = r.line,
                        .choice     = false,
                        .choices    = {},
                        .guards     = {},
                        .plans      = {},
                        .recursive  = {},
                        .conditions = {},
                        .component  = no_symbol});
      literal_syntax replaced {l};
      replaced.atom = projection;
      return replaced;
    }

    // -- Components -----------------------------------------------------------------------------------------------

    [[nodiscard]] static constexpr std::vector<std::uint32_t> head_predicates(const prepared_rule& r)
    {
      std::vector<std::uint32_t> out;
      out.reserve(r.head.size() + r.choices.size());
      for (const atom_syntax& h : r.head) {
        out.push_back(h.predicate);
      }
      for (const choice_element_syntax& e : r.choices) {
        out.push_back(e.atom.predicate);
      }
      return out;
    }

    constexpr std::vector<std::vector<std::uint32_t>> components()
    {
      std::vector<graph::edge> arcs;
      for (const prepared_rule& r : rules_) {
        const std::vector<std::uint32_t> heads {head_predicates(r)};
        std::vector<std::uint32_t>       reads;
        for (const literal_syntax& l : r.body) {
          literal_predicates(l, reads);
        }
        for (const choice_element_syntax& e : r.choices) {
          for (const literal_syntax& c : e.condition) {
            literal_predicates(c, reads);
          }
        }
        for (std::size_t h {0}; h < heads.size(); ++h) {
          for (const std::uint32_t p : reads) {
            arcs.emplace_back(heads[h], p);
          }
          if (h > 0) {
            arcs.emplace_back(heads[h - 1], heads[h]);
            arcs.emplace_back(heads[h], heads[h - 1]);
          }
        }
      }
      const graph::digraph                    g   {predicates_.size(), arcs};
      const graph::components                 scc {graph::strongly_connected_components(g)};
      std::vector<std::vector<std::uint32_t>> order(scc.count);
      for (std::uint32_t p {0}; p < predicates_.size(); ++p) {
        // Component 0 has no arc leaving it: its predicates depend on no other component, so it comes first.
        order[scc.label[p]].push_back(p);
        pred_data_[p].component = scc.label[p];
      }
      for (prepared_rule& r : rules_) {
        const std::vector<std::uint32_t> heads {head_predicates(r)};
        if (heads.empty()) {
          continue;
        }
        r.component = pred_data_[heads.front()].component;
        for (std::uint32_t k {0}; k < r.body.size(); ++k) {
          const literal_syntax& l {r.body[k]};
          if (l.kind == literal_kind::atom && l.sign == literal_sign::positive && pred_data_[l.atom.predicate].component == r.component) {
            r.recursive.push_back(k);
          }
        }
        for (const choice_element_syntax& e : r.choices) {
          std::vector<std::uint32_t> reads;
          for (const literal_syntax& c : e.condition) {
            literal_predicates(c, reads);
          }
          for (const std::uint32_t p : reads) {
            if (pred_data_[p].component == r.component) {
              refuse(r.line, "a recursive condition in a choice rule is not supported yet");
            }
          }
        }
      }
      return order;
    }

    // -- Planning -------------------------------------------------------------------------------------------------

    // The variables of an aggregate or conditional literal that also occur elsewhere in its rule.
    [[nodiscard]] constexpr std::vector<std::uint32_t> local_variables(const literal_syntax&              l,
                                                                       const std::vector<literal_syntax>& literals,
                                                                       std::size_t                        self,
                                                                       const std::vector<std::uint32_t>&  outside) const
    {
      std::vector<std::uint32_t> mine;
      if (l.kind == literal_kind::aggregate) {
        for (const aggregate_element_syntax& e : l.aggregate.elements) {
          for (const std::uint32_t t : e.terms) {
            for (const std::uint32_t v : all_variables(t)) {
              mine.push_back(v);
            }
          }
          for (const literal_syntax& c : e.condition) {
            literal_variables(c, mine);
          }
        }
      }
      else {
        for (const std::uint32_t a : l.atom.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            mine.push_back(v);
          }
        }
        for (const literal_syntax& c : l.condition) {
          literal_variables(c, mine);
        }
      }
      // The global occurrences: the head, plain literals, and the guards of aggregates (the elements of other
      // aggregates and conditional literals have their own local variables).
      std::vector<std::uint32_t> elsewhere {outside};
      for (std::size_t k {0}; k < literals.size(); ++k) {
        const literal_syntax& other {literals[k]};
        if (k == self || other.kind == literal_kind::conditional) {
          continue;
        }
        if (other.kind == literal_kind::aggregate) {
          for (const guard_syntax& g : other.aggregate.guards) {
            for (const std::uint32_t v : all_variables(g.term)) {
              elsewhere.push_back(v);
            }
          }
          continue;
        }
        literal_variables(other, elsewhere);
      }
      if (l.kind == literal_kind::aggregate) {
        for (const guard_syntax& g : l.aggregate.guards) {
          for (const std::uint32_t v : all_variables(g.term)) {
            elsewhere.push_back(v);
          }
        }
      }
      std::vector<std::uint32_t> local;
      for (const std::uint32_t v : mine) {
        if (std::ranges::find(elsewhere, v) == elsewhere.end() && std::ranges::find(local, v) == local.end()) {
          local.push_back(v);
        }
      }
      return local;
    }

    // Plans the conditions of the choice elements of `r`, the head's variables bound.
    constexpr void plan_conditions(prepared_rule& r)
    {
      const std::vector<bool> bound {bound_after(r.body, r.variables)};
      for (const choice_element_syntax& e : r.choices) {
        r.conditions.push_back(make_plan(e.condition, r.variables, bound, no_symbol, r));
        std::vector<bool> after {bound_after(e.condition, r.variables, bound)};
        for (const std::uint32_t a : e.atom.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            if (!after[v]) {
              unsafe(r.line, r.names, v);
            }
          }
        }
      }
    }

    // The variables bound once `literals` are joined, starting from `bound`.
    [[nodiscard]] constexpr std::vector<bool> bound_after(const std::vector<literal_syntax>& literals,
                                                          std::uint32_t                      variables,
                                                          std::vector<bool>                  bound = {}) const
    {
      if (bound.empty()) {
        bound.assign(variables, false);
      }
      bool progress {true};
      while (progress) {
        progress = false;
        for (const literal_syntax& l : literals) {
          std::vector<std::uint32_t> binding;
          std::vector<std::uint32_t> arithmetic;
          if (l.kind == literal_kind::atom && l.sign == literal_sign::positive) {
            for (const std::uint32_t a : l.atom.arguments) {
              variables_of(a, binding, arithmetic);
            }
          }
          else if (l.kind == literal_kind::comparison && l.op == comparison::equal) {
            for (const std::uint32_t side : {l.left, l.right}) {
              const std::uint32_t              other  {side == l.left ? l.right : l.left};
              const std::vector<std::uint32_t> needed {all_variables(other)};
              if (std::ranges::all_of(needed, [&](std::uint32_t v) {
                                        return bound[v];
                                      })) {
                variables_of(side, binding, arithmetic);
              }
            }
          }
          else if (l.kind == literal_kind::aggregate) {
            for (const guard_syntax& g : l.aggregate.guards) {
              if (g.op == comparison::equal && terms_[g.term].op == term_op::variable) {
                binding.push_back(terms_[g.term].variable);
              }
            }
          }
          for (const std::uint32_t v : binding) {
            if (!bound[v]) {
              bound[v] = true;
              progress = true;
            }
          }
        }
      }
      return bound;
    }

    // The order of evaluation of `literals`, `first` (a literal index, or no_symbol) first, from `bound`.
    constexpr query make_plan(const std::vector<literal_syntax>& literals,
                              std::uint32_t                      variables,
                              std::vector<bool>                  bound,
                              std::uint32_t                      first,
                              const prepared_rule&               r)
    {
      static_cast<void>(variables);
      std::vector<bool> done(literals.size(), false);
      query             plan;
      plan.nested.resize(literals.size());
      std::vector<std::uint32_t> outside; // the head's variables
      for (const atom_syntax& h : r.head) {
        for (const std::uint32_t a : h.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            outside.push_back(v);
          }
        }
      }
      for (const guard_syntax& g : r.guards) {
        for (const std::uint32_t v : all_variables(g.term)) {
          outside.push_back(v);
        }
      }
      for (const std::uint32_t v : extra_outside_) {
        outside.push_back(v);
      }
      const auto all_bound = [&](std::uint32_t root) {
                               return std::ranges::all_of(all_variables(root), [&](std::uint32_t v) {
                                                            return bound[v];
                                                          });
                             };
      const auto bind = [&](std::uint32_t root) {
                          std::vector<std::uint32_t> binding;
                          std::vector<std::uint32_t> arithmetic;
                          variables_of(root, binding, arithmetic);
                          for (const std::uint32_t v : binding) {
                            bound[v] = true;
                          }
                        };
      // Whether a positive literal may be matched now: the variables under its arithmetic are bound before or by
      // its own plain occurrences.
      const auto matchable = [&](const literal_syntax& l) {
                               std::vector<bool>          after {bound};
                               std::vector<std::uint32_t> arithmetic;
                               for (const std::uint32_t a : l.atom.arguments) {
                                 std::vector<std::uint32_t> binding;
                                 variables_of(a, binding, arithmetic);
                                 for (const std::uint32_t v : binding) {
                                   after[v] = true;
                                 }
                               }
                               return std::ranges::all_of(arithmetic, [&](std::uint32_t v) {
                                                            return after[v];
                                                          });
                             };
      const auto add_match = [&](std::uint32_t k) {
                               const literal_syntax&      l {literals[k]};
                               std::vector<std::uint32_t> positions;
                               for (std::uint32_t a {0}; a < l.atom.arguments.size(); ++a) {
                                 if (all_bound(l.atom.arguments[a])) {
                                   positions.push_back(a);
                                 }
                               }
                               step s {.kind = step_kind::match, .literal = k, .index = no_symbol, .pattern_left = false, .assigned = no_symbol, .deferred = false};
                               if (positions.size() == l.atom.arguments.size()) {
                                 s.kind = step_kind::lookup;
                               }
                               else if (!positions.empty()) {
                                 s.index = index_for(l.atom.predicate, positions);
                               }
                               plan.steps.push_back(s);
                               for (const std::uint32_t a : l.atom.arguments) {
                                 bind(a);
                               }
                               done[k] = true;
                             };
      // An aggregate or conditional literal: its variables that occur elsewhere must be bound (all but an
      // assigned one), its local ones are its elements' business.
      const auto nested_ready = [&](std::uint32_t k, std::uint32_t& assigned) {
                                  const literal_syntax&            l     {literals[k]};
                                  const std::vector<std::uint32_t> local {local_variables(l, literals, k, outside)};
                                  assigned = no_symbol;
                                  std::vector<std::uint32_t> globals;
                                  literal_variables(l, globals);
                                  if (l.kind == literal_kind::aggregate) {
                                    for (const guard_syntax& g : l.aggregate.guards) {
                                      const term_node& t {terms_[g.term]};
                                      if (g.op == comparison::equal && t.op == term_op::variable && !bound[t.variable] && l.sign == literal_sign::positive) {
                                        assigned = t.variable;
                                      }
                                      else {
                                        for (const std::uint32_t v : all_variables(g.term)) {
                                          globals.push_back(v);
                                        }
                                      }
                                    }
                                  }
                                  return std::ranges::all_of(globals, [&](std::uint32_t v) {
                                                               return bound[v] || v == assigned || std::ranges::find(local, v) != local.end();
                                                             });
                                };
      if (first != no_symbol && matchable(literals[first])) {
        add_match(first); // else in its turn: the delta is its range, wherever it comes in the plan
      }
      bool assignments {false}; // aggregates may bind their `=` variable (only when nothing else can go first)
      for (;;) {
        // 1. Tests whose variables are all bound, and aggregates and conditionals ready.
        bool progress {false};
        for (std::uint32_t k {0}; k < literals.size(); ++k) {
          const literal_syntax& l {literals[k]};
          if (done[k]) {
            continue;
          }
          if (l.kind == literal_kind::comparison && all_bound(l.left) && all_bound(l.right) && !terms_[l.right].multiple) {
            plan.steps.push_back({.kind = step_kind::test, .literal = k, .index = no_symbol, .pattern_left = false, .assigned = no_symbol, .deferred = false});
            done[k]                     = true;
            progress                    = true;
          }
          else if (l.kind == literal_kind::atom && l.sign != literal_sign::positive
                   && std::ranges::all_of(l.atom.arguments, [&](std::uint32_t a) {
                                            return all_bound(a);
                                          })) {
            plan.steps.push_back({.kind = step_kind::negative, .literal = k, .index = no_symbol, .pattern_left = false, .assigned = no_symbol, .deferred = false});
            done[k]                     = true;
            progress                    = true;
          }
          else if (l.kind == literal_kind::aggregate || l.kind == literal_kind::conditional) {
            std::uint32_t assigned {no_symbol};
            if (!nested_ready(k, assigned) || (assigned != no_symbol && !assignments)) {
              continue;
            }
            std::vector<std::uint32_t> reads;
            literal_predicates(l, reads);
            const bool deferred {r.component != no_symbol && std::ranges::any_of(reads, [&](std::uint32_t p) {
                                                                                   return pred_data_[p].component == r.component;
                                                                                 })};
            if (deferred && assigned != no_symbol) {
              refuse(r.line, "an assignment aggregate over the predicates its rule defines is not supported yet");
            }
            plan.steps.push_back({.kind         = l.kind == literal_kind::aggregate ? step_kind::aggregate : step_kind::conditional,
                                  .literal      = k,
                                  .index        = no_symbol,
                                  .pattern_left = false,
                                  .assigned     = assigned,
                                  .deferred     = deferred});
            plan.nested[k]                      = plan_nested(l, bound, r);
            if (assigned != no_symbol) {
              bound[assigned] = true;
            }
            done[k]  = true;
            progress = true;
          }
        }
        if (progress) {
          continue;
        }
        // 2. Assignments `pattern = t` with t bound.
        for (std::uint32_t k {0}; k < literals.size() && !progress; ++k) {
          const literal_syntax& l {literals[k]};
          if (done[k] || l.kind != literal_kind::comparison || l.op != comparison::equal) {
            continue;
          }
          for (const bool left : {true, false}) {
            const std::uint32_t        pattern {left ? l.left : l.right};
            const std::uint32_t        value   {left ? l.right : l.left};
            std::vector<std::uint32_t> binding;
            std::vector<std::uint32_t> arithmetic;
            variables_of(pattern, binding, arithmetic);
            // An interval is never a pattern: the left side never is one, and the right side is tried only when the
            // left side is not bound, so that its own value is not either.
            const bool usable {all_bound(value) && std::ranges::all_of(arithmetic, [&](std::uint32_t v) {
                                                                         return bound[v];
                                                                       })};
            if (usable) {
              plan.steps.push_back({.kind = step_kind::assign, .literal = k, .index = no_symbol, .pattern_left = left, .assigned = no_symbol, .deferred = false});
              bind(pattern);
              done[k]  = true;
              progress = true;
              break;
            }
          }
        }
        if (progress) {
          assignments = false;
          continue;
        }
        // 3. The positive literal with the most bound arguments.
        std::uint32_t best       {no_symbol};
        std::size_t   best_bound {0};
        for (std::uint32_t k {0}; k < literals.size(); ++k) {
          const literal_syntax& l {literals[k]};
          if (done[k] || l.kind != literal_kind::atom || l.sign != literal_sign::positive || !matchable(l)) {
            continue;
          }
          const auto count {static_cast<std::size_t>(std::ranges::count_if(l.atom.arguments, [&](std::uint32_t a) {
                                                                             return all_bound(a);
                                                                           }))};
          if (best == no_symbol || count > best_bound) {
            best       = k;
            best_bound = count;
          }
        }
        if (best == no_symbol) {
          if (assignments) {
            break;
          }
          assignments = true;
          continue;
        }
        assignments = false;
        add_match(best);
      }
      for (std::uint32_t k {0}; k < literals.size(); ++k) {
        if (!done[k]) {
          std::vector<std::uint32_t> vars;
          literal_variables(literals[k], vars);
          for (const std::uint32_t v : vars) {
            if (!bound[v]) {
              unsafe(r.line, r.names, v);
            }
          }
          refuse(r.line, "a literal that cannot be grounded");
        }
      }
      if (&literals == &r.body) {
        for (const atom_syntax& h : r.head) {
          for (const std::uint32_t a : h.arguments) {
            for (const std::uint32_t v : all_variables(a)) {
              if (!bound[v]) {
                unsafe(r.line, r.names, v);
              }
            }
          }
        }
        for (const guard_syntax& g : r.guards) {
          for (const std::uint32_t v : all_variables(g.term)) {
            if (!bound[v]) {
              unsafe(r.line, r.names, v);
            }
          }
        }
      }
      return plan;
    }

    // The plans of an aggregate's elements (one query per element) or of a conditional's condition.
    constexpr query plan_nested(const literal_syntax&    l,
                                const std::vector<bool>& bound,
                                const prepared_rule&     r)
    {
      query out;
      if (l.kind == literal_kind::conditional) {
        out.nested.push_back(make_plan(l.condition, r.variables, bound, no_symbol, r));
        check_bound(l.atom.arguments, bound_after(l.condition, r.variables, bound), r);
        return out;
      }
      for (const aggregate_element_syntax& e : l.aggregate.elements) {
        out.nested.push_back(make_plan(e.condition, r.variables, bound, no_symbol, r));
        const std::vector<bool> after {bound_after(e.condition, r.variables, bound)};
        check_bound(e.terms, after, r);
        if (e.literal_tuple) {
          check_bound(e.condition.front().atom.arguments, after, r);
        }
      }
      return out;
    }

    constexpr void check_bound(const std::vector<std::uint32_t>& roots,
                               const std::vector<bool>&          bound,
                               const prepared_rule&              r) const
    {
      for (const std::uint32_t t : roots) {
        for (const std::uint32_t v : all_variables(t)) {
          if (!bound[v]) {
            unsafe(r.line, r.names, v);
          }
        }
      }
    }

    // The index of predicate `p` on argument `positions`, created if new.
    constexpr std::uint32_t index_for(std::uint32_t                     p,
                                      const std::vector<std::uint32_t>& positions)
    {
      std::vector<index>& indexes {pred_data_[p].indexes};
      for (std::uint32_t k {0}; k < indexes.size(); ++k) {
        if (indexes[k].positions == positions) {
          return k;
        }
      }
      index ix {.positions = positions, .keys = {}, .heads = {}, .next = {}, .used = 0};
      // The objective is planned once atoms exist: index those already derived.
      for (std::uint32_t k {0}; k < pred_data_[p].atoms.size(); ++k) {
        ix.link(key(atoms_[pred_data_[p].atoms[k]].term, positions), k);
      }
      indexes.push_back(std::move(ix));
      return static_cast<std::uint32_t>(indexes.size() - 1);
    }

    // -- Terms ----------------------------------------------------------------------------------------------------

    static constexpr bool checked(std::int64_t& out,
                                  term_op       op,
                                  std::int64_t  a,
                                  std::int64_t  b)
    {
      constexpr std::int64_t high {std::numeric_limits<std::int64_t>::max()};
      constexpr std::int64_t low  {std::numeric_limits<std::int64_t>::min()};
      switch (op) {
        case term_op::add:
          if ((b > 0 && a > high - b) || (b < 0 && a < low - b)) {
            return false;
          }
          out = a + b;
          return true;
        case term_op::subtract:
          if ((b < 0 && a > high + b) || (b > 0 && a < low + b)) {
            return false;
          }
          out = a - b;
          return true;
        case term_op::multiply: {
            bool overflow {false};
            if (a > 0) {
              overflow = b > 0 ? a > high / b : b < low / a;
            }
            else if (a < 0) {
              overflow = b > 0 ? a < low / b : b < high / a;
            }
            if (overflow) {
              return false;
            }
            out = a * b;
            return true;
          }
        case term_op::divide:
        case term_op::remainder:
          if (b == 0 || (a == low && b == -1)) {
            return false;
          }
          out = op == term_op::divide ? a / b : a % b;
          return true;
        default: { // power
            if (b < 0) {
              // clingo truncates every negative power to 0, even `1 ** -2`.
              if (a == 0) {
                return false;
              }
              out = 0;
              return true;
            }
            std::int64_t result {1};
            std::int64_t base   {a};
            for (std::int64_t e {b}; e > 0; e /= 2) {
              if (e % 2 == 1 && !checked(result, term_op::multiply, result, base)) {
                return false;
              }
              if (e > 1 && !checked(base, term_op::multiply, base, base)) {
                return false;
              }
            }
            out = result;
            return true;
          }
      }
    }

    // The values of term `root` under the binding: one unless an interval occurs; none when undefined.
    constexpr bool evaluate(std::uint32_t        root,
                            std::vector<symbol>& out)
    {
      out.clear();
      const term_node& top {terms_[root]};
      if (!top.multiple) {
        const symbol v {value(root)};
        out.push_back(v);
        return v != no_symbol;
      }
      // Post-order over the term's nodes, each a set of values (a singleton unless an interval occurs).
      std::vector<std::vector<symbol>>& stack {value_stack_};
      std::size_t                       depth {0};
      const std::uint32_t               first {root + 1 - top.size};
      for (std::uint32_t n {first}; n <= root; ++n) {
        const term_node& t {terms_[n]};
        if (stack.size() <= depth) {
          stack.resize(depth + 1);
        }
        std::vector<symbol>& slot {stack[depth]};
        if (t.op == term_op::value || t.op == term_op::variable) {
          slot.assign(1, t.op == term_op::value ? t.value : binding_[t.variable]);
          ++depth;
          continue;
        }
        const std::size_t   base  {depth - t.arity};
        std::vector<symbol> result;
        const bool          empty {std::any_of(stack.begin() + static_cast<std::ptrdiff_t>(base), stack.begin() + static_cast<std::ptrdiff_t>(depth), [](const std::vector<symbol>& v) {
                                                 return v.empty();
                                               })};
        if (empty) {
          // An empty interval below: no value.
        }
        else if (t.op == term_op::function) {
          // Every combination of the arguments' values.
          std::vector<std::size_t> pick(t.arity, 0);
          std::vector<symbol>      args(t.arity);
          for (;;) {
            for (std::uint32_t k {0}; k < t.arity; ++k) {
              args[k] = stack[base + k][pick[k]];
            }
            room(result.size());
            result.push_back(symbols_.function(symbols_.name(t.value), args));
            std::uint32_t k {t.arity};
            while (k > 0 && ++pick[k - 1] == stack[base + k - 1].size()) {
              pick[k - 1] = 0;
              --k;
            }
            if (k == 0) {
              break;
            }
          }
        }
        else if (t.arity == 1) {
          // Each value on its own: an undefined one drops out, as in clingo.
          for (const symbol s : stack[base]) {
            item x {.s = s, .v = 0};
            if (symbols_.integer(s, x.v)) {
              x.s = no_symbol;
            }
            if (unary(t.op, x)) {
              result.push_back(interned(x));
            }
          }
        }
        else {
          for (const symbol a : stack[base]) {
            for (const symbol b : stack[base + 1]) {
              item x {};
              item y {};
              if (!symbols_.integer(a, x.v) || !symbols_.integer(b, y.v)) {
                continue;
              }
              if (t.op != term_op::interval) {
                if (checked(x.v, t.op, x.v, y.v)) {
                  room(result.size());
                  result.push_back(symbols_.number(x.v));
                }
                continue;
              }
              for (std::int64_t v {x.v}; v <= y.v; ++v) {
                room(result.size());
                result.push_back(symbols_.number(v));
                if (v == std::numeric_limits<std::int64_t>::max()) {
                  break;
                }
              }
            }
          }
        }
        stack[base] = std::move(result);
        depth       = base + 1;
      }
      out = stack.front();
      // An empty interval leaves no value: the instance vanishes.
      return !out.empty();
    }

    // The value of a term without intervals: an integer not yet interned (`s` no_symbol), or a symbol.
    struct item
    {
      symbol       s {no_symbol};
      std::int64_t v {0};
    };

    [[nodiscard]] constexpr symbol interned(const item& x)
    {
      return x.s == no_symbol ? symbols_.number(x.v) : x.s;
    }

    // The value of `root` (no interval in it) into `out`, integers kept as such: false when undefined.
    constexpr bool single(std::uint32_t root,
                          item&         out)
    {
      const auto leaf = [&](const term_node& t) {
                          const symbol v {t.op == term_op::value ? t.value : binding_[t.variable]};
                          item         x {.s = v, .v = 0};
                          if (symbols_.integer(v, x.v)) {
                            x.s = no_symbol;
                          }
                          return x;
                        };
      const term_node& top {terms_[root]};
      if (top.size == 1) {
        out = leaf(top);
        return true;
      }
      std::vector<item>& stack  {items_};
      stack.clear();
      const std::uint32_t first {root + 1 - top.size};
      for (std::uint32_t n {first}; n <= root; ++n) {
        const term_node& t {terms_[n]};
        if (t.op == term_op::value || t.op == term_op::variable) {
          stack.push_back(leaf(t));
          continue;
        }
        const std::size_t base {stack.size() - t.arity};
        if (t.op == term_op::function) {
          std::vector<symbol>& args {item_args_};
          args.clear();
          for (std::size_t k {base}; k < stack.size(); ++k) {
            args.push_back(interned(stack[k]));
          }
          const symbol f {symbols_.function(symbols_.name(t.value), args)};
          stack.resize(base);
          stack.push_back({.s = f, .v = 0});
          continue;
        }
        if (t.arity == 1) {
          if (!unary(t.op, stack[base])) {
            return false;
          }
          continue;
        }
        const item y {stack.back()};
        stack.pop_back();
        item& x      {stack.back()};
        if (x.s != no_symbol || y.s != no_symbol || !checked(x.v, t.op, x.v, y.v)) {
          return false;
        }
      }
      out = stack.front();
      return true;
    }

    // `-x` or `|x|` in place: false when undefined.
    constexpr bool unary(term_op op,
                         item&   x)
    {
      if (x.s != no_symbol) {
        x.s = symbolic_negation(op, x.s);
        return x.s != no_symbol;
      }
      if (x.v == std::numeric_limits<std::int64_t>::min()) {
        return false;
      }
      x.v = op == term_op::negate || x.v < 0 ? -x.v : x.v;
      return true;
    }

    // `-t` of a constant or function term `s` (`-a`, `-f(1)`, `-(1,2)`, undone by a second minus), or no_symbol.
    constexpr symbol symbolic_negation(term_op op,
                                       symbol  s)
    {
      const symbol_kind kind  {symbols_.kind(s)};
      const bool        named {kind == symbol_kind::function || (kind == symbol_kind::constant && !symbols_.name(s).empty())};
      if (op != term_op::negate || !named) {
        return no_symbol;
      }
      const std::string_view        name    {symbols_.name(s)};
      const std::string             flipped {name.starts_with('-') ? std::string {name.substr(1)} : "-" + std::string {name}};
      const std::span<const symbol> view    {symbols_.arguments(s)};
      const std::vector<symbol>     args(view.begin(), view.end()); // the store may grow under `view`
      return symbols_.function(flipped, args);
    }

    // The single value of `root` (no interval in it), or no_symbol when undefined.
    constexpr symbol value(std::uint32_t root)
    {
      item v {};
      if (!single(root, v)) {
        return no_symbol;
      }
      return interned(v);
    }

    // Matches `root` against `s`, binding unbound variables (recorded on the trail).
    constexpr bool match(std::uint32_t root,
                         symbol        s)
    {
      if (terms_[root].op == term_op::variable) {
        symbol& b {binding_[terms_[root].variable]};
        if (b == no_symbol) {
          b = s;
          trail_.push_back(terms_[root].variable);
          return true;
        }
        return b == s;
      }
      std::vector<std::pair<std::uint32_t, symbol>>& stack    {match_stack_};
      std::vector<std::pair<std::uint32_t, symbol>>& deferred {deferred_};
      stack.clear();
      stack.emplace_back(root, s);
      deferred.clear();
      while (!stack.empty()) {
        const auto [n, v] {stack.back()};
        stack.pop_back();
        const term_node& t {terms_[n]};
        if (t.op == term_op::value) {
          if (t.value != v) {
            return false;
          }
        }
        else if (t.op == term_op::variable) {
          symbol& b {binding_[t.variable]};
          if (b == no_symbol) {
            b = v;
            trail_.push_back(t.variable);
          }
          else if (b != v) {
            return false;
          }
        }
        else if (t.op == term_op::function) {
          if (symbols_.kind(v) != symbol_kind::function || symbols_.name_id(v) != symbols_.name_id(t.value)
              || symbols_.arguments(v).size() != t.arity) {
            return false;
          }
          const std::span<const symbol> args  {symbols_.arguments(v)};
          std::uint32_t                 child {n};
          for (std::uint32_t k {t.arity}; k > 0; --k) {
            child = child - 1;
            stack.emplace_back(child, args[k - 1]);
            child = child - terms_[child].size + 1;
          }
        }
        else {
          deferred.emplace_back(n, v);
        }
      }
      // A linear term over an unbound variable binds it (`X+1` against 3 gives X = 2), as in clingo; the others
      // are evaluated once every variable is bound.
      for (const auto& [n, v] : deferred) {
        const std::uint32_t x {invertible(n)};
        if (x != no_symbol && binding_[x] == no_symbol && !invert(n, v)) {
          return false;
        }
      }
      return std::ranges::all_of(deferred, [&](const std::pair<std::uint32_t, symbol>& d) {
                                   return value(d.first) == d.second;
                                 });
    }

    // The variable of `root` when it is linear in it and may be solved for (clingo's: unary minus, `+` and `-` with
    // a ground operand, `*` by a ground factor but a literal zero), or no_symbol.
    [[nodiscard]] constexpr std::uint32_t invertible(std::uint32_t root) const
    {
      std::uint32_t n {root};
      while (terms_[n].op != term_op::variable) {
        const term_node& t      {terms_[n]};
        const bool       linear {t.op == term_op::negate || t.op == term_op::add || t.op == term_op::subtract || t.op == term_op::multiply};
        if (t.multiple || !linear) {
          return no_symbol;
        }
        if (t.op == term_op::negate) {
          n = n - 1;
          continue;
        }
        const std::uint32_t right {n - 1};
        const std::uint32_t left  {right - terms_[right].size};
        if (terms_[left].ground == terms_[right].ground) {
          return no_symbol;
        }
        const std::uint32_t constant {terms_[left].ground ? left : right};
        if (t.op == term_op::multiply && zero_literal(constant)) {
          return no_symbol;
        }
        n = constant == left ? right : left;
      }
      return terms_[n].variable; // `root` is an operator: a variable alone is matched, never deferred
    }

    // Whether the ground term `n` is written as the integer zero: clingo solves `X*c` for any other factor.
    [[nodiscard]] constexpr bool zero_literal(std::uint32_t n) const
    {
      const term_node& v {terms_[n]}; // the parser folds `-0` into an integer
      return v.op == term_op::value && symbols_.kind(v.value) == symbol_kind::number && symbols_.value(v.value) == 0;
    }

    // Solves the invertible term `root` = `s` for its variable and binds it: false when no integer solves it.
    constexpr bool invert(std::uint32_t root,
                          symbol        s)
    {
      std::int64_t target {0};
      if (!symbols_.integer(s, target)) {
        return false;
      }
      std::uint32_t n {root};
      while (terms_[n].op != term_op::variable) {
        const term_node& t {terms_[n]};
        if (t.op == term_op::negate) {
          if (target == std::numeric_limits<std::int64_t>::min()) {
            return false;
          }
          target = -target;
          n      = n - 1;
          continue;
        }
        const std::uint32_t right    {n - 1};
        const std::uint32_t left     {right - terms_[right].size};
        const bool          on_left  {!terms_[left].ground};
        std::int64_t        constant {0};
        if (!symbols_.integer(value(on_left ? right : left), constant)) {
          return false;
        }
        bool solved {false};
        if (t.op == term_op::add) {
          solved = checked(target, term_op::subtract, target, constant);           // x + c = t
        }
        else if (t.op == term_op::subtract) {
          solved = on_left ? checked(target, term_op::add, target, constant)       // x - c = t
                           : checked(target, term_op::subtract, constant, target); // c - x = t
        }
        else {
          // x * c = t; -2^63 / -1 overflows
          solved = constant != 0 && (constant != -1 || target != std::numeric_limits<std::int64_t>::min()) && target % constant == 0;
          target = solved ? target / constant : target;
        }
        if (!solved) {
          return false;
        }
        n = on_left ? left : right;
      }
      binding_[terms_[n].variable] = symbols_.number(target);
      trail_.push_back(terms_[n].variable);
      return true;
    }

    constexpr void undo(std::size_t mark)
    {
      while (trail_.size() > mark) {
        binding_[trail_.back()] = no_symbol;
        trail_.pop_back();
      }
    }

    // -- Atoms ----------------------------------------------------------------------------------------------------

    constexpr symbol atom_term(std::uint32_t           p,
                               std::span<const symbol> args)
    {
      const predicate& pred {predicates_[p]};
      return symbols_.function(pred.negated ? "-" + pred.name : pred.name, args);
    }

    // Refuses to make one more thing beside `size` others past the limit.
    constexpr void room(std::uint64_t size) const
    {
      if (size >= options_.max_size) {
        throw std::length_error("logical::asp: the grounding exceeds its size limit (is it finite?)");
      }
    }

    // Counts one more thing kept. Every endless grounding makes atoms, so the limit ends it.
    constexpr void grow()
    {
      room(size_);
      ++size_;
    }

    constexpr void add_raw(raw_rule rule)
    {
      grow();
      raw_.push_back(std::move(rule));
    }

    // The atom `term` of predicate `p`, created (as impossible) if new.
    constexpr std::uint32_t atom_id(std::uint32_t p,
                                    symbol        term)
    {
      const std::uint32_t found {find_atom(term)};
      if (found != no_symbol) {
        return found;
      }
      grow();
      const auto a {static_cast<std::uint32_t>(atoms_.size())};
      atoms_.push_back({.term = term, .predicate = p, .position = 0, .state = status::none});
      atom_table_.insert(term, a);
      return a;
    }

    [[nodiscard]] constexpr std::uint32_t find_atom(symbol term) const
    {
      return atom_table_.find(term, [&](std::uint32_t a) {
                                return atoms_[a].term == term;
                              });
    }

    [[nodiscard]] constexpr std::uint64_t key(symbol                            atom,
                                              const std::vector<std::uint32_t>& positions) const
    {
      const std::span<const symbol> args {symbols_.arguments(atom)};
      std::uint64_t                 h    {0x51ED270B27A4F0C3ULL};
      for (const std::uint32_t p : positions) {
        h = detail::mix(h, args[p]);
      }
      return h | 1U; // never 0, the empty slot (a collision is rejected by matching)
    }

    // Makes atom `a` possible (and certain when `certain`).
    constexpr void derive(std::uint32_t a,
                          bool          certain)
    {
      atom_entry& e {atoms_[a]};
      if (e.state == status::none) {
        predicate_data& d {pred_data_[e.predicate]};
        e.position = static_cast<std::uint32_t>(d.atoms.size());
        d.atoms.push_back(a);
        for (index& ix : d.indexes) {
          ix.link(key(e.term, ix.positions), e.position);
        }
        e.state = status::possible;
      }
      if (certain) {
        atoms_[a].state = status::certain;
      }
    }

    // -- Instantiation --------------------------------------------------------------------------------------------

    constexpr void ground_rule_once(std::uint32_t k)
    {
      const prepared_rule&     r                           {rules_[k]};
      const std::vector<range> ranges(r.body.size(), range {});
      binding_.assign(r.variables, no_symbol);
      trail_.clear();
      const auto found = [&](const std::vector<frame>& frames) {
                           emit(r, r.plans.front(), frames);
                         };
      for (join j {}; next_match(r.body, r.plans.front(), ranges, j);) {
        found(j.frames);
      }
    }

    constexpr void ground_component(const std::vector<std::uint32_t>& component)
    {
      std::vector<std::uint32_t> rules;
      const std::uint32_t        c {pred_data_[component.front()].component};
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        if (rules_[k].component == c) {
          rules.push_back(k);
        }
      }
      std::vector<std::uint32_t> low(predicates_.size(), 0);
      std::vector<std::uint32_t> high(predicates_.size(), 0);
      const auto                 snapshot = [&] {
                                              bool grew {false};
                                              for (const std::uint32_t p : component) {
                                                low[p]  = high[p];
                                                high[p] = static_cast<std::uint32_t>(pred_data_[p].atoms.size());
                                                grew    = grew || high[p] > low[p];
                                              }
                                              return grew;
                                            };
      // Round 0: the rules without recursive literals, once.
      for (const std::uint32_t k : rules) {
        if (rules_[k].recursive.empty()) {
          ground_rule_once(k);
        }
      }
      // Rounds: each recursive literal in turn over the delta, the earlier ones over the old atoms, the later
      // ones over old and delta; the first delta is every atom present.
      while (snapshot()) {
        for (const std::uint32_t k : rules) {
          const prepared_rule& r {rules_[k]};
          for (std::size_t i {0}; i < r.recursive.size(); ++i) {
            std::vector<range> ranges(r.body.size(), range {});
            for (std::size_t j {0}; j < r.recursive.size(); ++j) {
              const std::uint32_t p  {r.body[r.recursive[j]].atom.predicate};
              range&              rg {ranges[r.recursive[j]]};
              rg.low  = j == i ? low[p] : 0;
              rg.high = j < i ? low[p] : high[p];
            }
            if (ranges[r.recursive[i]].low < ranges[r.recursive[i]].high) {
              binding_.assign(r.variables, no_symbol);
              trail_.clear();
              const query& plan {r.plans[1 + i]};
              const auto   found = [&](const std::vector<frame>& frames) {
                                     emit(r, plan, frames);
                                   };
              for (join j {}; next_match(r.body, plan, ranges, j);) {
                found(j.frames);
              }
            }
          }
        }
      }
      for (const std::uint32_t p : component) {
        pred_data_[p].grounded = true;
      }
      // The aggregates over the component, now that its atoms are known.
      for (pending& d : pending_) {
        binding_ = std::move(d.binding);
        trail_.clear();
        raw_aggregate g {};
        if (!build_aggregate(*d.literal, *d.plans, no_symbol, g)) {
          g = {.function = aggregate_function::count, .elements = empty_set(), .guards = {{.op = comparison::greater_equal, .bound = 1}}};
        }
        aggregates_[d.aggregate] = std::move(g);
      }
      pending_.clear();
    }

    // The index of an empty element set.
    constexpr std::uint32_t empty_set()
    {
      element_sets_.emplace_back();
      ranks_.emplace_back();
      return static_cast<std::uint32_t>(element_sets_.size() - 1);
    }

    // The state of a join: one frame per step of its plan.
    struct join
    {
      std::vector<frame> frames;
      std::size_t        depth {0};
      bool               begun {false};
    };

    /*!
     * The next way `literals` hold by `plan` (positive literals restricted to their ranges), from the binding before
     * the first call: true with the binding and `j.frames` set, false when there is none left (the binding restored).
     */
    constexpr bool next_match(const std::vector<literal_syntax>& literals,
                              const query&                       plan,
                              const std::vector<range>&          ranges,
                              join&                              j)
    {
      const std::size_t steps {plan.steps.size()};
      if (!j.begun) {
        j.begun = true;
        j.frames.assign(steps, frame {});
        j.depth = 0;
        if (steps == 0) {
          return true;
        }
      }
      else if (steps == 0) {
        return false;
      }
      else {
        j.depth = steps - 1; // the last step's next way
      }
      for (;;) {
        if (stop_requested(options_.stop)) {
          throw std::runtime_error("logical::asp: grounding stopped");
        }
        frame& f {j.frames[j.depth]};
        if (!f.started) {
          f.started = true;
          f.trail   = trail_.size();
          f.cursor  = no_symbol;
        }
        if (advance(literals, plan, plan.steps[j.depth], ranges, f)) {
          ++j.depth;
          if (j.depth == steps) {
            return true;
          }
          j.frames[j.depth].started = false;
          continue;
        }
        undo(f.trail);
        f.started = false;
        if (j.depth == 0) {
          return false;
        }
        --j.depth;
      }
    }

    // The next way step `s` holds (binding variables), or false when there is none left.
    constexpr bool advance(const std::vector<literal_syntax>& literals,
                           const query&                       plan,
                           const step&                        s,
                           const std::vector<range>&          ranges,
                           frame&                             f)
    {
      undo(f.trail);
      const literal_syntax& l {literals[s.literal]};
      switch (s.kind) {
        case step_kind::test:
          if (f.cursor != no_symbol) {
            return false;
          }
          f.cursor = 0;
          return compare(l);
        case step_kind::assign: {
            const std::uint32_t pattern {s.pattern_left ? l.left : l.right};
            if (f.cursor == no_symbol) {
              if (!evaluate(s.pattern_left ? l.right : l.left, f.values)) {
                return false;
              }
              f.cursor = 0;
            }
            while (f.cursor < f.values.size()) {
              const symbol v {f.values[f.cursor]};
              ++f.cursor;
              if (match(pattern, v)) {
                return true;
              }
              undo(f.trail);
            }
            return false;
          }
        case step_kind::negative:
          if (f.cursor != no_symbol) {
            return false;
          }
          f.cursor = 0;
          return negative(l, f);
        case step_kind::aggregate:
        case step_kind::conditional: {
            if (f.cursor == no_symbol) {
              f.cursor = 0;
              if (s.deferred) {
                // Its elements are not all known yet: a placeholder, filled in when the component is complete.
                aggregates_.push_back({.function = aggregate_function::count, .elements = 0, .guards = {}});
                const auto id {static_cast<std::uint32_t>(aggregates_.size() - 1)};
                pending_.push_back({.aggregate = id, .literal = &l, .plans = &plan.nested[s.literal], .binding = binding_});
                f.outcomes.assign(1, {no_symbol, id});
              }
              else {
                nested(l, plan.nested[s.literal], s, f);
              }
            }
            while (f.cursor < f.outcomes.size()) {
              const auto [v, agg] {f.outcomes[f.cursor]};
              ++f.cursor;
              if (s.assigned != no_symbol) {
                binding_[s.assigned] = v;
                trail_.push_back(s.assigned);
              }
              f.aggregate = agg;
              f.keep      = agg != no_symbol;
              return true;
            }
            return false;
          }
        case step_kind::lookup: {
            if (f.cursor != no_symbol) {
              return false;
            }
            f.cursor = 0;
            const symbol term {ground_atom(l.atom)};
            if (term == no_symbol) {
              return false;
            }
            const std::uint32_t a {find_atom(term)};
            if (a == no_symbol || atoms_[a].state == status::none) {
              return false;
            }
            const range& rg {ranges[s.literal]};
            if (atoms_[a].position < rg.low || atoms_[a].position >= rg.high) {
              return false;
            }
            f.atom = a;
            f.keep = atoms_[a].state != status::certain;
            return true;
          }
        default: { // match
            const predicate_data& d    {pred_data_[l.atom.predicate]};
            const range&          rg   {ranges[s.literal]};
            const std::uint32_t   high {std::min<std::uint32_t>(rg.high, static_cast<std::uint32_t>(d.atoms.size()))};
            if (f.cursor == no_symbol) {
              if (s.index == no_symbol) {
                f.cursor = high; // scan from the newest down
              }
              else {
                const index& ix {d.indexes[s.index]};
                f.cursor = ix.newest(probe_key(l.atom, ix.positions));
              }
            }
            while (f.cursor > 0) {
              const std::uint32_t position {f.cursor - 1};
              f.cursor = s.index == no_symbol ? position : d.indexes[s.index].next[position];
              if (position >= high) {
                continue;
              }
              if (position < rg.low) {
                f.cursor = 0; // positions only decrease from here
                return false;
              }
              const std::uint32_t           a    {d.atoms[position]};
              const std::span<const symbol> args {symbols_.arguments(atoms_[a].term)};
              bool                          ok   {true};
              for (std::size_t i {0}; i < l.atom.arguments.size() && ok; ++i) {
                ok = match(l.atom.arguments[i], args[i]);
              }
              if (ok) {
                f.atom = a;
                f.keep = atoms_[a].state != status::certain;
                return true;
              }
              undo(f.trail);
            }
            return false;
          }
      }
    }

    // The hash of the bound arguments at `positions` of a body atom (0 never: it marks an empty slot).
    constexpr std::uint64_t probe_key(const atom_syntax&                atom,
                                      const std::vector<std::uint32_t>& positions)
    {
      std::uint64_t h {0x51ED270B27A4F0C3ULL};
      for (const std::uint32_t p : positions) {
        const symbol v {value(atom.arguments[p])};
        if (v == no_symbol) {
          return 1; // undefined: no atom has it (a miss, or a collision that matching rejects)
        }
        h = detail::mix(h, v);
      }
      return h | 1U; // never 0, the empty slot (a collision is rejected by matching)
    }

    // The ground atom of `atom` under the binding, or no_symbol when an argument is undefined.
    constexpr symbol ground_atom(const atom_syntax& atom)
    {
      std::vector<symbol> args;
      args.reserve(atom.arguments.size());
      for (const std::uint32_t root : atom.arguments) {
        const symbol v {value(root)};
        if (v == no_symbol) {
          return no_symbol;
        }
        args.push_back(v);
      }
      return atom_term(atom.predicate, args);
    }

    [[nodiscard]] constexpr bool holds(symbol     a,
                                       comparison op,
                                       symbol     b) const
    {
      if (op == comparison::equal || op == comparison::not_equal) {
        return (a == b) == (op == comparison::equal); // interned: equal terms, equal symbols
      }
      return holds(symbols_.compare(a, b), op);
    }

    [[nodiscard]] static constexpr bool holds(std::strong_ordering order,
                                              comparison           op) noexcept
    {
      switch (op) {
        case comparison::equal:
          return order == 0;
        case comparison::not_equal:
          return order != 0;
        case comparison::less:
          return order < 0;
        case comparison::less_equal:
          return order <= 0;
        case comparison::greater:
          return order > 0;
        default:
          return order >= 0;
      }
    }

    constexpr bool compare(const literal_syntax& l)
    {
      item a {};
      item b {};
      if (!single(l.left, a) || !single(l.right, b)) {
        return false;
      }
      if (a.s == no_symbol && b.s == no_symbol) {
        return holds(a.v <=> b.v, l.op);
      }
      return holds(interned(a), l.op, interned(b));
    }

    // `not a` or `not not a` with `a` ground: false, true (dropped), or kept in the body.
    constexpr bool negative(const literal_syntax& l,
                            frame&                f)
    {
      const symbol term {ground_atom(l.atom)};
      if (term == no_symbol) {
        return false;
      }
      const bool          done  {pred_data_[l.atom.predicate].grounded};
      const std::uint32_t found {find_atom(term)};
      const status        state {found == no_symbol ? status::none : atoms_[found].state};
      const bool          twice {l.sign == literal_sign::double_negative};
      if (state == status::certain) {
        f.keep = false;
        return twice;
      }
      if (state == status::none && done) {
        f.keep = false;
        return !twice;
      }
      f.atom = found == no_symbol ? atom_id(l.atom.predicate, term) : found;
      f.keep = true;
      return true;
    }

    // The ground body of a join's frames: the literals and aggregates kept.
    [[nodiscard]] static constexpr raw_body body_of(const std::vector<literal_syntax>& literals,
                                                    const query&                       plan,
                                                    const std::vector<frame>&          frames)
    {
      raw_body b;
      for (std::size_t k {0}; k < plan.steps.size(); ++k) {
        const step&  s {plan.steps[k]};
        const frame& f {frames[k]};
        if (!f.keep) {
          continue;
        }
        // Only atoms and aggregates are kept (assignments and tests never are).
        if (s.kind == step_kind::aggregate || s.kind == step_kind::conditional) {
          b.aggregates.emplace_back(f.aggregate, s.kind == step_kind::aggregate && literals[s.literal].sign == literal_sign::negative);
        }
        else {
          b.literals.emplace_back(f.atom, literals[s.literal].sign);
        }
      }
      return b;
    }

    // -- Aggregates -----------------------------------------------------------------------------------------------

    // The truth of a condition: yes (every literal decided true), no (one decided false), or unknown.
    [[nodiscard]] constexpr truth condition_truth(const raw_body& b) const
    {
      truth t {truth::yes};
      for (const auto& [a, sign] : b.literals) {
        const status state {atoms_[a].state};
        if (sign == literal_sign::negative) {
          if (state == status::certain) {
            return truth::no;
          }
          if (state == status::possible) {
            t = truth::unknown;
          }
        }
        else {
          if (state == status::none) {
            return truth::no;
          }
          if (state == status::possible) {
            t = truth::unknown;
          }
        }
      }
      return t;
    }

    static constexpr std::int64_t saturated(std::int64_t a,
                                            std::int64_t b) noexcept
    {
      std::int64_t out {0};
      if (checked(out, term_op::add, a, b)) {
        return out;
      }
      return b > 0 ? std::numeric_limits<std::int64_t>::max() : std::numeric_limits<std::int64_t>::min();
    }

    // The least and greatest values aggregate `g` can take.
    [[nodiscard]] constexpr std::pair<std::int64_t, std::int64_t> value_range(const raw_aggregate& g) const
    {
      constexpr std::int64_t top           {std::numeric_limits<std::int64_t>::max()};
      constexpr std::int64_t bottom        {std::numeric_limits<std::int64_t>::min()};
      std::int64_t           low           {0};
      std::int64_t           high          {0};
      bool                   any_certain   {false};
      bool                   any_possible  {false};
      std::int64_t           certain_best  {0};
      std::int64_t           possible_best {0};
      for (const raw_element& e : element_sets_[g.elements]) {
        truth t {truth::no};
        for (const raw_body& c : e.conditions) {
          const truth ct {condition_truth(c)};
          if (ct == truth::yes) {
            t = truth::yes;
            break;
          }
          if (ct == truth::unknown) {
            t = truth::unknown;
          }
        }
        if (t == truth::no) {
          continue;
        }
        std::int64_t w {g.function == aggregate_function::count ? 1 : e.weight};
        if (g.function == aggregate_function::sum_plus && w < 0) {
          w = 0;
        }
        if (g.function == aggregate_function::min || g.function == aggregate_function::max) {
          const bool better_possible {!any_possible || (g.function == aggregate_function::max ? w > possible_best : w < possible_best)};
          if (better_possible) {
            possible_best = w;
          }
          any_possible = true;
          if (t == truth::yes) {
            const bool better_certain {!any_certain || (g.function == aggregate_function::max ? w > certain_best : w < certain_best)};
            if (better_certain) {
              certain_best = w;
            }
            any_certain = true;
          }
          continue;
        }
        if (t == truth::yes) {
          low  = saturated(low, w);
          high = saturated(high, w);
        }
        else if (w < 0) {
          low = saturated(low, w);
        }
        else {
          high = saturated(high, w);
        }
      }
      if (g.function == aggregate_function::max) {
        // The value lies between the best certain weight (#inf if none) and the best possible one.
        low  = any_certain ? certain_best : bottom;
        high = any_possible ? possible_best : bottom;
      }
      else if (g.function == aggregate_function::min) {
        low  = any_possible ? possible_best : top;
        high = any_certain ? certain_best : top;
      }
      return {low, high};
    }

    // Whether aggregate `g` holds: decided by the range of its value, or unknown.
    [[nodiscard]] constexpr truth aggregate_truth(const raw_aggregate& g) const
    {
      const auto [low, high] {value_range(g)};
      truth all {truth::yes};
      for (const ground_guard& guard : g.guards) {
        truth              t {truth::unknown};
        const std::int64_t v {guard.bound};
        switch (guard.op) {
          case comparison::greater_equal:
            if (low >= v) {
              t = truth::yes;
            }
            else if (high < v) {
              t = truth::no;
            }
            break;
          case comparison::less_equal:
            if (high <= v) {
              t = truth::yes;
            }
            else if (low > v) {
              t = truth::no;
            }
            break;
          case comparison::equal:
            if (low == v && high == v) {
              t = truth::yes;
            }
            else if (v < low || v > high) {
              t = truth::no;
            }
            break;
          default: // not_equal
            if (low == v && high == v) {
              t = truth::no;
            }
            else if (v < low || v > high) {
              t = truth::yes;
            }
            break;
        }
        if (t == truth::no) {
          return truth::no;
        }
        if (t == truth::unknown) {
          all = truth::unknown;
        }
      }
      return all;
    }

    // A guard `value op bound` normalised to >=, <=, =, != (or decided: `decided` set to its truth).
    [[nodiscard]] constexpr bool normalise_guard(comparison                 op,
                                                 symbol                     bound,
                                                 std::vector<ground_guard>& out,
                                                 const std::vector<symbol>* ranks = nullptr) const
    {
      constexpr std::int64_t top    {std::numeric_limits<std::int64_t>::max()};
      constexpr std::int64_t bottom {std::numeric_limits<std::int64_t>::min()};
      std::int64_t           v      {0};
      const symbol_kind      kind   {symbols_.kind(bound)};
      if (ranks != nullptr && kind != symbol_kind::infimum && kind != symbol_kind::supremum) {
        // Weighed by rank: a bound equal to the k-th weight is 2k, one between the (k-1)-th and the k-th is 2k - 1.
        const auto at {std::ranges::lower_bound(*ranks, bound, [&](symbol a, symbol b) {
                                                  return symbols_.compare(a, b) < 0;
                                                })};
        v = 2 * static_cast<std::int64_t>(at - ranks->begin());
        if (at == ranks->end() || *at != bound) {
          v -= 1;
        }
      }
      else if (kind == symbol_kind::number) {
        v = symbols_.value(bound);
      }
      else if (kind == symbol_kind::infimum || kind == symbol_kind::supremum) {
        v = kind == symbol_kind::infimum ? bottom : top;
      }
      else {
        // A constant, string or function: above every number and #inf, below #sup (the value of an empty #min).
        switch (op) {
          case comparison::less:
          case comparison::less_equal:
            out.push_back({.op = comparison::less_equal, .bound = top - 1});
            return true;
          case comparison::greater:
          case comparison::greater_equal:
            out.push_back({.op = comparison::greater_equal, .bound = top});
            return true;
          case comparison::equal:
            return false;
          default:
            return true;
        }
      }
      switch (op) {
        case comparison::less:
          if (v == bottom) {
            return false;
          }
          out.push_back({.op = comparison::less_equal, .bound = v - 1});
          return true;
        case comparison::greater:
          if (v == top) {
            return false;
          }
          out.push_back({.op = comparison::greater_equal, .bound = v + 1});
          return true;
        default:
          out.push_back({.op = op, .bound = v});
          return true;
      }
    }

    // The elements of an aggregate (or of a conditional literal, as a count of its violations) under the binding.
    constexpr std::uint32_t ground_elements(const literal_syntax& l,
                                            const query&          plans)
    {
      std::vector<raw_element> elements;
      detail::id_table         by_tuple;
      const auto               add = [&](symbol tuple, std::int64_t weight, raw_body condition) {
                                       add_element(elements, by_tuple, tuple, weight, std::move(condition));
                                     };
      if (l.kind == literal_kind::conditional) {
        // `L : C` fails exactly when some instance of C holds with L false: count those instances.
        const std::vector<range> ranges(l.condition.size(), range {});
        std::uint32_t            instance {0};
        const auto               found = [&](const std::vector<frame>& frames) {
                                           raw_body     condition {body_of(l.condition, plans.nested.front(), frames)};
                                           const symbol term      {ground_atom(l.atom)};
                                           // An undefined L never holds (`not L` neither, as in clingo).
                                           if (term != no_symbol) {
                                             const std::uint32_t a {atom_id(l.atom.predicate, term)};
                                             condition.literals.emplace_back(a, l.sign == literal_sign::negative ? literal_sign::positive : literal_sign::negative);
                                           }
                                           add(symbols_.number(instance), 1, std::move(condition));
                                           ++instance;
                                         };
        for (join j {}; next_match(l.condition, plans.nested.front(), ranges, j);) {
          found(j.frames);
        }
      }
      else {
        for (std::size_t k {0}; k < l.aggregate.elements.size(); ++k) {
          const aggregate_element_syntax& e {l.aggregate.elements[k]};
          const std::vector<range>        ranges(e.condition.size(), range {});
          const auto                      found = [&](const std::vector<frame>& frames) {
                                                    symbol              tuple {no_symbol};
                                                    std::vector<symbol> terms;
                                                    if (e.literal_tuple) {
                                                      // Defined: the literal is the first conjunct, just matched.
                                                      tuple = ground_atom(e.condition.front().atom);
                                                      if (e.condition.front().sign != literal_sign::positive) {
                                                        terms.push_back(symbols_.constant(e.condition.front().sign == literal_sign::negative ? "not" : "not not"));
                                                        terms.push_back(tuple);
                                                        tuple = symbols_.function("", terms);
                                                      }
                                                    }
                                                    else {
                                                      for (const std::uint32_t t : e.terms) {
                                                        const symbol v {value(t)};
                                                        if (v == no_symbol) {
                                                          return;
                                                        }
                                                        terms.push_back(v);
                                                      }
                                                      tuple = symbols_.function("", terms);
                                                    }
                                                    std::int64_t weight   {1};
                                                    const auto   function {l.aggregate.function};
                                                    if (function != aggregate_function::count) {
                                                      if (terms.empty()) {
                                                        return; // gringo ignores an element without a tuple
                                                      }
                                                      if (symbols_.kind(terms.front()) == symbol_kind::number) {
                                                        weight = symbols_.value(terms.front());
                                                      }
                                                      else if (function != aggregate_function::min && function != aggregate_function::max) {
                                                        return; // gringo ignores a #sum element whose weight is not an integer
                                                      }
                                                    }
                                                    add(tuple, weight, body_of(e.condition, plans.nested[k], frames));
                                                  };
          for (join j {}; next_match(e.condition, plans.nested[k], ranges, j);) {
            found(j.frames);
          }
        }
      }
      element_sets_.push_back(std::move(elements));
      ranks_.emplace_back();
      const auto set {static_cast<std::uint32_t>(element_sets_.size() - 1)};
      if (l.kind != literal_kind::conditional
          && (l.aggregate.function == aggregate_function::min || l.aggregate.function == aggregate_function::max)) {
        rank_weights(set); // every integer, an int64's extremes included, apart from #inf and #sup
      }
      return set;
    }

    // #min and #max compare their weights alone, in the order of symbols: their sets are weighed by rank, the k-th
    // least distinct weight `2k` (#inf and #sup the extremes of an int64), so that the integer machinery applies
    // unchanged to constants, strings and functions, and no integer, an int64's extremes included, is taken for #inf
    // or #sup; `ranks_[set]` keeps the weights in order, to map guards and values.
    constexpr void rank_weights(std::uint32_t set)
    {
      std::vector<raw_element>& elements {element_sets_[set]};
      std::vector<symbol>       order;
      for (const raw_element& e : elements) {
        const symbol      w    {symbols_.arguments(e.tuple).front()};
        const symbol_kind kind {symbols_.kind(w)};
        if (kind != symbol_kind::infimum && kind != symbol_kind::supremum) {
          order.push_back(w);
        }
      }
      const auto less = [&](symbol a, symbol b) {
                          return symbols_.compare(a, b) < 0;
                        };
      std::ranges::sort(order, less);
      order.erase(std::ranges::unique(order).begin(), order.end());
      for (raw_element& e : elements) {
        const symbol      w    {symbols_.arguments(e.tuple).front()};
        const symbol_kind kind {symbols_.kind(w)};
        if (kind == symbol_kind::infimum || kind == symbol_kind::supremum) {
          e.weight = kind == symbol_kind::infimum ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
        }
        else {
          e.weight = 2 * static_cast<std::int64_t>(std::ranges::lower_bound(order, w, less) - order.begin());
        }
      }
      ranks_[set] = {.ranked = true, .order = std::move(order)};
    }

    // The weights of a ranked element set in order (see rank_weights), or nullptr when it is weighed by integers.
    [[nodiscard]] constexpr const std::vector<symbol>* ranks_of(std::uint32_t set) const noexcept
    {
      return ranks_[set].ranked ? &ranks_[set].order : nullptr;
    }

    // Adds a condition to the element of `tuple` (created with `weight` if new).
    constexpr void add_element(std::vector<raw_element>& elements,
                               detail::id_table&         by_tuple,
                               symbol                    tuple,
                               std::int64_t              weight,
                               raw_body                  condition)
    {
      grow();
      const std::uint32_t found {by_tuple.find(tuple, [&](std::uint32_t k) {
                                                 return elements[k].tuple == tuple;
                                               })};
      if (found != no_symbol) {
        elements[found].conditions.push_back(std::move(condition));
        return;
      }
      by_tuple.insert(tuple, static_cast<std::uint32_t>(elements.size()));
      elements.push_back({.tuple = tuple, .weight = weight, .conditions = {std::move(condition)}});
    }

    /*!
     * Grounds aggregate or conditional literal `l` under the binding into `g`, but for the `=` guard binding
     * `assigned`. False when it never holds: a guard bound out of reach (`g.elements` set), or undefined
     * (`g.elements` no_symbol: the rule instance vanishes, even under `not`).
     */
    constexpr bool build_aggregate(const literal_syntax&     l,
                                   const query&              plans,
                                   std::uint32_t             assigned,
                                   raw_aggregate&            g,
                                   std::vector<std::size_t>* late = nullptr)
    {
      g = {.function = l.kind == literal_kind::conditional ? aggregate_function::count : l.aggregate.function, .elements = no_symbol, .guards = {}, .conditional = l.kind == literal_kind::conditional};
      // The elements first: they rank the weights of #min and #max that a guard is then mapped onto.
      const std::uint32_t set {ground_elements(l, plans)};
      if (l.kind == literal_kind::conditional) {
        g.guards.push_back({.op = comparison::less_equal, .bound = 0});
      }
      else {
        for (std::size_t k {0}; k < l.aggregate.guards.size(); ++k) {
          const guard_syntax&              guard     {l.aggregate.guards[k]};
          const std::vector<std::uint32_t> variables {all_variables(guard.term)};
          if (late != nullptr && std::ranges::find(variables, assigned) != variables.end()) {
            // `X = #agg{...}` itself, or another guard over X: settled for each value X takes.
            const term_node& t {terms_[guard.term]};
            if (t.op != term_op::variable || guard.op != comparison::equal) {
              late->push_back(k);
            }
            continue;
          }
          const symbol bound {value(guard.term)};
          if (bound == no_symbol) {
            return false;
          }
          if (!normalise_guard(guard.op, bound, g.guards, ranks_of(set))) {
            g.elements = empty_set();
            return false;
          }
        }
      }
      g.elements = set;
      return true;
    }

    // Grounds the aggregate or conditional literal of step `s`: its outcomes (value bound, aggregate kept).
    constexpr void nested(const literal_syntax& l,
                          const query&          plans,
                          const step&           s,
                          frame&                f)
    {
      f.outcomes.clear();
      raw_aggregate            g {};
      std::vector<std::size_t> late;
      if (!build_aggregate(l, plans, s.assigned, g, s.assigned == no_symbol ? nullptr : &late)) {
        if (l.sign == literal_sign::negative && g.elements != no_symbol) {
          f.outcomes.emplace_back(no_symbol, no_symbol); // `not` of an aggregate that never holds
        }
        return;
      }
      const std::uint32_t set {g.elements};
      const bool          negated {l.kind == literal_kind::aggregate && l.sign == literal_sign::negative};
      const auto          settle = [&](symbol bound_value, raw_aggregate candidate) {
                                     const truth t {aggregate_truth(candidate)};
                                     if (t == truth::unknown) {
                                       aggregates_.push_back(std::move(candidate));
                                       f.outcomes.emplace_back(bound_value, static_cast<std::uint32_t>(aggregates_.size() - 1));
                                     }
                                     else if ((t == truth::yes) != negated) {
                                       f.outcomes.emplace_back(bound_value, no_symbol);
                                     }
                                   };
      if (s.assigned == no_symbol) {
        settle(no_symbol, std::move(g));
        return;
      }
      // An assignment: one outcome per value the aggregate can take.
      const auto [low, high] {value_range(g)};
      std::vector<std::int64_t> values;
      if (g.function == aggregate_function::min || g.function == aggregate_function::max) {
        for (const raw_element& e : element_sets_[set]) {
          values.push_back(e.weight);
        }
        values.push_back(g.function == aggregate_function::max ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max());
        std::ranges::sort(values);
        values.erase(std::ranges::unique(values).begin(), values.end());
        std::erase_if(values, [&](std::int64_t v) {
                        return v < low || v > high;
                      });
      }
      else {
        // The distance may exceed the signed range, and `high` be its end.
        const std::uint64_t distance {static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low)};
        if (distance > 1000000U) {
          throw std::invalid_argument("logical::asp: an assignment aggregate with too many possible values");
        }
        for (std::uint64_t k {0}; k <= distance; ++k) {
          values.push_back(low + static_cast<std::int64_t>(k));
        }
      }
      for (const std::int64_t v : values) {
        raw_aggregate candidate                {g};
        candidate.guards.push_back({.op = comparison::equal, .bound = v});
        symbol                     bound_value {symbols_.number(v)};
        const std::vector<symbol>* ranks       {ranks_of(set)};
        if ((g.function == aggregate_function::min && v == std::numeric_limits<std::int64_t>::max())
            || (g.function == aggregate_function::max && v == std::numeric_limits<std::int64_t>::min())) {
          bound_value = symbols_.extreme(g.function == aggregate_function::min);
        }
        else if (ranks != nullptr && (v == std::numeric_limits<std::int64_t>::min() || v == std::numeric_limits<std::int64_t>::max())) {
          bound_value = symbols_.extreme(v == std::numeric_limits<std::int64_t>::max()); // a weight #inf or #sup
        }
        else if (ranks != nullptr) {
          bound_value = (*ranks)[static_cast<std::size_t>(v / 2)];
        }
        binding_[s.assigned] = bound_value;
        bool defined {true};
        for (const std::size_t k : late) {
          const guard_syntax& guard {l.aggregate.guards[k]};
          const symbol        bound {value(guard.term)};
          if (bound == no_symbol || !normalise_guard(guard.op, bound, candidate.guards, ranks_of(set))) {
            defined = false;
          }
        }
        binding_[s.assigned] = no_symbol;
        if (defined) {
          settle(bound_value, std::move(candidate));
        }
      }
    }

    // -- Emission -------------------------------------------------------------------------------------------------

    // The atoms of head atom `h` (several over an interval), or none when an argument is undefined.
    constexpr std::vector<symbol> head_atoms(const atom_syntax& h)
    {
      std::vector<std::vector<symbol>> values(h.arguments.size());
      for (std::size_t a {0}; a < h.arguments.size(); ++a) {
        if (!evaluate(h.arguments[a], values[a])) {
          return {};
        }
      }
      std::vector<symbol>      out;
      std::vector<std::size_t> pick(h.arguments.size(), 0);
      std::vector<symbol>      args(h.arguments.size());
      for (;;) {
        for (std::size_t a {0}; a < args.size(); ++a) {
          args[a] = values[a][pick[a]];
        }
        room(out.size());
        out.push_back(atom_term(h.predicate, args));
        std::size_t a {args.size()};
        while (a > 0 && ++pick[a - 1] == values[a - 1].size()) {
          pick[a - 1] = 0;
          --a;
        }
        if (a == 0) {
          return out;
        }
      }
    }

    constexpr void emit(const prepared_rule&      r,
                        const query&              plan,
                        const std::vector<frame>& frames)
    {
      raw_body body {body_of(r.body, plan, frames)};
      if (r.choice) {
        emit_choice(r, std::move(body));
        return;
      }
      if (r.head.empty()) {
        add_raw({.choice = false, .head = {}, .body = std::move(body)});
        return;
      }
      std::vector<std::pair<std::uint32_t, symbol>> heads;
      for (const atom_syntax& h : r.head) {
        for (const symbol term : head_atoms(h)) {
          heads.emplace_back(h.predicate, term);
        }
      }
      if (heads.empty()) {
        return;
      }
      const bool facts {body.literals.empty() && body.aggregates.empty()};
      if (r.head.size() == 1) {
        // A normal rule, one per head value.
        for (const auto& [p, term] : heads) {
          const std::uint32_t a {atom_id(p, term)};
          if (atoms_[a].state == status::certain) {
            continue;
          }
          derive(a, facts);
          if (!facts) {
            add_raw({.choice = false, .head = {a}, .body = body});
          }
        }
        return;
      }
      raw_rule g {.choice = false, .head = {}, .body = std::move(body)};
      for (const auto& [p, term] : heads) {
        const std::uint32_t a {atom_id(p, term)};
        derive(a, facts && heads.size() == 1);
        g.head.push_back(a);
      }
      if (!facts || heads.size() != 1) {
        add_raw(std::move(g));
      }
    }

    // `l { a : C ; ... } u :- body`: a choice rule per element instance, and the bounds as a constraint.
    constexpr void emit_choice(const prepared_rule& r,
                               raw_body             body)
    {
      // The bounds first: an undefined one drops the rule instance, one that never holds leaves a constraint.
      raw_aggregate g {.function = aggregate_function::count, .elements = 0, .guards = {}};
      for (const guard_syntax& guard : r.guards) {
        const symbol bound {value(guard.term)};
        if (bound == no_symbol) {
          return;
        }
        if (!normalise_guard(guard.op, bound, g.guards)) {
          add_raw({.choice = false, .head = {}, .body = std::move(body)});
          return;
        }
      }
      std::vector<raw_element> counted;
      detail::id_table         by_tuple;
      for (std::size_t k {0}; k < r.choices.size(); ++k) {
        const choice_element_syntax& e {r.choices[k]};
        const std::vector<range>     ranges(e.condition.size(), range {});
        const auto                   found = [&](const std::vector<frame>& frames) {
                                               const raw_body condition {body_of(e.condition, r.conditions[k], frames)};
                                               for (const symbol term : head_atoms(e.atom)) {
                                                 const std::uint32_t a {atom_id(e.atom.predicate, term)};
                                                 derive(a, false);
                                                 raw_body full         {body};
                                                 full.literals.insert(full.literals.end(), condition.literals.begin(), condition.literals.end());
                                                 add_raw({.choice = true, .head = {a}, .body = full});
                                                 if (!r.guards.empty()) {
                                                   raw_body chosen {condition};
                                                   chosen.literals.emplace_back(a, literal_sign::positive);
                                                   add_element(counted, by_tuple, term, 1, std::move(chosen));
                                                 }
                                               }
                                             };
        for (join j {}; next_match(e.condition, r.conditions[k], ranges, j);) {
          found(j.frames);
        }
      }
      if (r.guards.empty()) {
        return;
      }
      element_sets_.push_back(std::move(counted));
      ranks_.emplace_back();
      g.elements = static_cast<std::uint32_t>(element_sets_.size() - 1);
      const truth t {aggregate_truth(g)};
      if (t == truth::yes) {
        return;
      }
      if (t == truth::unknown) {
        aggregates_.push_back(std::move(g));
        body.aggregates.emplace_back(static_cast<std::uint32_t>(aggregates_.size() - 1), true);
      }
      add_raw({.choice = false, .head = {}, .body = std::move(body)});
    }

    // The objective: each statement's condition joined, its weight tuple evaluated.
    constexpr void ground_objective()
    {
      for (const minimize_syntax& m : objective_syntax_) {
        prepared_rule r {.head       = {},
                         .body       = m.condition,
                         .variables  = m.variables,
                         .names      = m.names,
                         .line       = m.line,
                         .choice     = false,
                         .choices    = {},
                         .guards     = {},
                         .plans      = {},
                         .recursive  = {},
                         .conditions = {},
                         .component  = no_symbol};
        extra_outside_.clear();
        extra_outside_ = all_variables(m.weight);
        if (m.priority != no_symbol) {
          for (const std::uint32_t v : all_variables(m.priority)) {
            extra_outside_.push_back(v);
          }
        }
        for (const std::uint32_t t : m.terms) {
          for (const std::uint32_t v : all_variables(t)) {
            extra_outside_.push_back(v);
          }
        }
        const query             plan  {make_plan(r.body, r.variables, std::vector<bool>(r.variables, false), no_symbol, r)};
        const std::vector<bool> bound {bound_after(r.body, r.variables)};
        for (const std::uint32_t v : extra_outside_) {
          if (!bound[v]) {
            unsafe(r.line, r.names, v);
          }
        }
        extra_outside_.clear();
        const std::vector<range> ranges(r.body.size(), range {});
        binding_.assign(r.variables, no_symbol);
        trail_.clear();
        const auto found = [&](const std::vector<frame>& frames) {
                             const symbol w {value(m.weight)};
                             const symbol p {m.priority == no_symbol ? symbols_.number(0) : value(m.priority)};
                             if (w == no_symbol || p == no_symbol || symbols_.kind(w) != symbol_kind::number || symbols_.kind(p) != symbol_kind::number) {
                               return; // gringo ignores a weight or priority that is not an integer
                             }
                             std::int64_t weight {symbols_.value(w)};
                             if (m.maximize) {
                               if (weight == std::numeric_limits<std::int64_t>::min()) {
                                 return;
                               }
                               weight = -weight;
                             }
                             std::vector<symbol> key {symbols_.number(weight), p};
                             for (const std::uint32_t t : m.terms) {
                               const symbol v {value(t)};
                               if (v == no_symbol) {
                                 return;
                               }
                               key.push_back(v);
                             }
                             const symbol        tuple     {symbols_.function("", key)};
                             raw_body            condition {body_of(r.body, plan, frames)};
                             const std::uint32_t known     {objective_table_.find(tuple, [&](std::uint32_t k) {
                                                                                    return raw_objective_[k].key == tuple;
                                                                                  })};
                             if (known != no_symbol) {
                               raw_objective_[known].conditions.push_back(std::move(condition));
                               return;
                             }
                             objective_table_.insert(tuple, static_cast<std::uint32_t>(raw_objective_.size()));
                             raw_objective_.push_back({.key = tuple, .weight = weight, .priority = symbols_.value(p), .conditions = {std::move(condition)}});
                           };
        for (join j {}; next_match(r.body, plan, ranges, j);) {
          found(j.frames);
        }
      }
    }

    // `:- p(t), -p(t).` for every pair of complementary atoms.
    constexpr void classical_negation()
    {
      const std::size_t count {atoms_.size()};
      for (std::uint32_t a {0}; a < count; ++a) {
        const atom_entry& e {atoms_[a]};
        if (e.state == status::none || !predicates_[e.predicate].negated) {
          continue;
        }
        const predicate&              pred     {predicates_[e.predicate]};
        const std::span<const symbol> args     {symbols_.arguments(e.term)};
        const symbol                  positive {symbols_.function(pred.name, std::vector<symbol> {args.begin(), args.end()})};
        const std::uint32_t           other    {find_atom(positive)};
        if (other != no_symbol && atoms_[other].state != status::none) {
          add_raw({.choice = false, .head = {}, .body = {.literals = {{a, literal_sign::positive}, {other, literal_sign::positive}}, .aggregates = {}}});
        }
      }
    }

    // -- Simplification and output --------------------------------------------------------------------------------

    constexpr ground_program finish()
    {
      // Certainty propagation: a rule whose remaining body holds makes its single head certain.
      const std::size_t                       n {atoms_.size()};
      std::vector<std::vector<std::uint32_t>> supports(n); // rules with a positive or `not not` literal on the atom
      std::vector<std::vector<std::uint32_t>> blockers(n); // rules with a `not` literal on the atom
      std::vector<std::uint32_t>              remaining(raw_.size(), 0);
      std::vector<bool>                       alive(raw_.size(), true);
      std::vector<std::uint32_t>              queue;
      bool                                    inconsistent {false};
      const auto                              ready = [&](std::uint32_t k) {
                                                        const raw_rule& g {raw_[k]};
                                                        if (g.head.empty()) {
                                                          inconsistent = true;
                                                        }
                                                        else if (g.head.size() == 1 && !g.choice) {
                                                          queue.push_back(g.head.front());
                                                        }
                                                      };
      for (std::uint32_t k {0}; k < raw_.size(); ++k) {
        for (const auto& [a, sign] : raw_[k].body.literals) {
          const status state {atoms_[a].state};
          if (sign == literal_sign::negative) {
            alive[k] = alive[k] && state != status::certain;
            if (state == status::possible) {
              blockers[a].push_back(k);
              ++remaining[k];
            }
          }
          else {
            alive[k] = alive[k] && state != status::none;
            if (state == status::possible) {
              supports[a].push_back(k);
              ++remaining[k];
            }
          }
        }
        // An aggregate decided by the atoms known so far drops out (true) or kills the rule (false).
        for (const auto& [x, negated] : raw_[k].body.aggregates) {
          const truth t {aggregate_truth(aggregates_[x])};
          if (t == truth::unknown) {
            ++remaining[k];
          }
          else if ((t == truth::yes) == negated) {
            alive[k] = false;
          }
        }
        if (alive[k] && remaining[k] == 0) {
          ready(k);
        }
      }
      while (!queue.empty()) {
        const std::uint32_t a {queue.back()};
        queue.pop_back();
        if (atoms_[a].state == status::certain) {
          continue;
        }
        atoms_[a].state = status::certain;
        for (const std::uint32_t k : supports[a]) {
          if (alive[k] && --remaining[k] == 0) {
            ready(k);
          }
        }
        for (const std::uint32_t k : blockers[a]) {
          alive[k] = false;
        }
      }
      ground_program             out;
      std::vector<std::uint32_t> number(n, no_symbol);
      std::vector<std::uint32_t> aggregate_number(aggregates_.size(), no_symbol);
      const auto                 id = [&](std::uint32_t a) {
                                        if (number[a] == no_symbol) {
                                          number[a] = static_cast<std::uint32_t>(out.atoms_.size());
                                          out.atoms_.push_back(atoms_[a].term);
                                          out.shown_.push_back(shown(atoms_[a].predicate));
                                        }
                                        return number[a];
                                      };
      // The output of a body: false when a literal or aggregate is now decided false.
      const auto convert = [&](const raw_body& b, ground_body& g) {
                             for (const auto& [a, sign] : b.literals) {
                               const status state {atoms_[a].state};
                               if (sign == literal_sign::negative ? state == status::certain : state == status::none) {
                                 return false;
                               }
                               if (state != status::possible) {
                                 continue; // certain positive literals hold; `not` on an impossible atom holds
                               }
                               if (sign == literal_sign::positive) {
                                 g.positive.push_back(id(a));
                               }
                               else if (sign == literal_sign::negative) {
                                 g.negative.push_back(id(a));
                               }
                               else {
                                 g.double_negative.push_back(id(a));
                               }
                             }
                             for (const auto& [x, negated] : b.aggregates) {
                               const truth t {aggregate_truth(aggregates_[x])};
                               if (t != truth::unknown) {
                                 if ((t == truth::yes) == negated) {
                                   return false;
                                 }
                                 continue;
                               }
                               (negated ? g.negated_aggregates : g.aggregates).push_back(x);
                             }
                             return true;
                           };
      std::vector<std::uint32_t> used; // raw aggregates referred to, in order of first use
      const auto                 remap = [&](std::vector<std::uint32_t>& list) {
                                           for (std::uint32_t& x : list) {
                                             if (aggregate_number[x] == no_symbol) {
                                               aggregate_number[x] = static_cast<std::uint32_t>(used.size());
                                               used.push_back(x);
                                             }
                                             x = aggregate_number[x];
                                           }
                                         };
      std::vector<std::uint32_t> head; // the lists of the rule being output, reused
      ground_body                lists;
      for (std::uint32_t k {0}; k < raw_.size() && !inconsistent; ++k) {
        const raw_rule& g {raw_[k]};
        if (!alive[k]) {
          continue;
        }
        head.clear();
        bool satisfied {false};
        for (const std::uint32_t a : g.head) {
          if (atoms_[a].state == status::certain) {
            satisfied = satisfied || !g.choice;
          }
          else {
            head.push_back(id(a));
          }
        }
        if (satisfied || (g.choice && head.empty())) {
          continue;
        }
        for (std::vector<std::uint32_t>* list : {&lists.positive, &lists.negative, &lists.double_negative, &lists.aggregates,
                                                 &lists.negated_aggregates}) {
          list->clear();
        }
        if (!convert(g.body, lists)) {
          continue;
        }
        if (head.empty() && lists.positive.empty() && lists.negative.empty() && lists.double_negative.empty()
            && lists.aggregates.empty() && lists.negated_aggregates.empty()) {
          inconsistent = true;
          break;
        }
        remap(lists.aggregates);
        remap(lists.negated_aggregates);
        out.add_rule(g.choice, head, lists);
      }
      for (const raw_minimize& m : raw_objective_) {
        ground_minimize term {.weight = m.weight, .priority = m.priority, .conditions = {}};
        for (const raw_body& c : m.conditions) {
          ground_body body;
          if (convert(c, body)) {
            remap(body.aggregates);
            remap(body.negated_aggregates);
            term.conditions.push_back(std::move(body));
          }
        }
        if (!term.conditions.empty() && term.weight != 0) {
          out.objective_.push_back(std::move(term));
        }
      }
      // The aggregates used, their elements' conditions over the output atoms.
      for (std::size_t k {0}; k < used.size(); ++k) {
        const raw_aggregate& g {aggregates_[used[k]]};
        ground_aggregate     a {.function = g.function, .elements = {}, .guards = g.guards, .conditional = g.conditional};
        for (const raw_element& e : element_sets_[g.elements]) {
          ground_element element {.weight = e.weight, .conditions = {}};
          for (const raw_body& c : e.conditions) {
            ground_body body;
            if (convert(c, body)) {
              element.conditions.push_back(std::move(body));
            }
          }
          a.elements.push_back(std::move(element)); // with no condition left, it never holds
        }
        out.aggregates_.push_back(std::move(a));
      }
      for (const atom_entry& e : atoms_) {
        if (e.state == status::certain) {
          out.facts_.push_back(e.term);
          if (shown(e.predicate)) {
            out.shown_facts_.push_back(e.term);
          }
        }
      }
      out.inconsistent_ = inconsistent;
      if (inconsistent) {
        out.atoms_.clear();
        out.shown_.clear();
        out.rule_atoms_.clear();
        out.extents_.clear();
        out.aggregates_.clear();
        out.objective_.clear();
      }
      out.symbols_ = std::move(symbols_);
      return out;
    }

    [[nodiscard]] constexpr bool shown(std::uint32_t p) const
    {
      if (predicates_[p].name.starts_with('#')) {
        return false;
      }
      return !show_selected_ || (p < shown_predicates_.size() && shown_predicates_[p]);
    }

    grounding_options                             options_;
    std::uint64_t                                 size_ {0}; // the atoms, rules and conditions kept
    symbol_store                                  symbols_;
    std::vector<term_node>                        terms_;
    std::vector<predicate>                        predicates_;
    std::vector<std::pair<std::string, symbol>>   constants_;
    std::vector<prepared_rule>                    rules_;
    std::vector<minimize_syntax>                  objective_syntax_;
    std::vector<predicate_data>                   pred_data_;
    std::vector<atom_entry>                       atoms_;
    detail::id_table                              atom_table_;
    std::vector<raw_rule>                         raw_;
    std::vector<raw_aggregate>                    aggregates_;
    std::vector<std::vector<raw_element>>         element_sets_;
    struct ranking
    {
      bool                ranked {false};
      std::vector<symbol> order;
    };
    std::vector<ranking>                          ranks_; // parallel to element_sets_: whether weighed by rank, the order
    std::vector<raw_minimize>                     raw_objective_;
    std::vector<pending>                          pending_;
    detail::id_table                              objective_table_;
    std::vector<std::uint32_t>                    extra_outside_;
    std::vector<symbol>                           binding_;
    std::vector<std::uint32_t>                    trail_;
    std::vector<std::vector<symbol>>              value_stack_;
    std::vector<symbol>                           scratch_;
    std::vector<item>                             items_;
    std::vector<symbol>                           item_args_;
    std::vector<std::pair<std::uint32_t, symbol>> match_stack_;
    std::vector<std::pair<std::uint32_t, symbol>> deferred_;
    std::vector<bool>                             shown_predicates_;
    bool                                          show_selected_ {false};
  };

  /*!
   * \brief The ground program of `p`, within the limits of `options`.
   * \throws std::invalid_argument As `grounder::grounder`.
   * \throws std::length_error, std::runtime_error As `grounder::run`.
   */
  [[nodiscard]] constexpr ground_program ground(const program&           p,
                                                const grounding_options& options = {})
  {
    grounder g {p, options};
    return g.run();
  }
} // namespace logical::asp

#endif // LOGICAL_ASP_GROUND_HPP

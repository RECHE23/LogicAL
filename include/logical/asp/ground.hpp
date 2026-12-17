/*!
 * \file ground.hpp
 * \brief The grounder: from a non-ground `program` to a `ground_program`, the rules instantiated over the atoms that
 *        can be derived, simplified by the atoms known to hold.
 *
 *        Predicates are grounded by strongly connected components of their dependency graph (every body literal,
 *        positive or negated, is an edge; the atoms of a disjunctive head share a component), lowest first; inside a
 *        component, rules are joined by semi-naive iteration over the atoms derived so far, so that each body
 *        instance is met once. Each atom is *possible* (in some rule head instantiated) and possibly *certain*
 *        (derived by a rule whose body holds in every answer set): a positive literal on a certain atom is dropped
 *        from its rule, a negated one drops the rule, and a negated literal on an atom of a lower component that is
 *        not possible is dropped. A stratified program thus grounds to facts alone. Arithmetic that is undefined
 *        (division by zero, overflow, a non-integer operand) makes its rule instance vanish, as in gringo.
 */
#ifndef LOGICAL_ASP_GROUND_HPP
#define LOGICAL_ASP_GROUND_HPP

#include "../graph/basic_graph.hpp"
#include "../graph/traversal.hpp"
#include "symbol.hpp"
#include "syntax.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace logical::asp {

  //! \brief A ground rule over the atoms of a `ground_program`, by index.
  struct ground_rule
  {
    bool                       choice {false};  //!< A choice rule `{h1; ...; hn} :- body` rather than a disjunction.
    std::vector<std::uint32_t> head;            //!< The head atoms; none (and not a choice) for an integrity constraint.
    std::vector<std::uint32_t> positive;        //!< The atoms that must hold.
    std::vector<std::uint32_t> negative;        //!< The atoms under `not`.
    std::vector<std::uint32_t> double_negative; //!< The atoms under `not not` (they must hold, but give no support).
  };

  /*!
   * \brief A ground program: the atoms that are true for sure (facts), the undecided atoms, and the rules over the
   *        latter.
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
      return shown_.at(a);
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

    //! \brief The rules.
    [[nodiscard]] constexpr const std::vector<ground_rule>& rules() const noexcept
    {
      return rules_;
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

    symbol_store             symbols_;
    std::vector<symbol>      atoms_;
    std::vector<bool>        shown_;
    std::vector<symbol>      facts_;
    std::vector<symbol>      shown_facts_;
    std::vector<ground_rule> rules_;
    bool                     inconsistent_ {false};
  };

  /*!
   * \brief Grounds a program (see the file's description); one use.
   */
  class grounder
  {
  public:

    /*!
     * \brief A grounder of `p`.
     * \throws std::invalid_argument On an unsafe rule (a variable that no positive literal, `X = t` or interval
     *         binds), an interval outside a head or an `X = a..b`, or anonymous variables outside atoms.
     */
    constexpr explicit grounder(const program& p) : symbols_ {p.symbols()}, terms_ {p.terms()}, predicates_ {p.predicates()},
                                                    constants_ {p.constants()}, show_selected_ {p.show_selected()}
    {
      for (term_node& t : terms_) {
        if (t.op == term_op::value && symbols_.kind(t.value) == symbol_kind::constant) {
          for (const auto& [name, value] : constants_) {
            if (symbols_.name(t.value) == name) {
              t.value = value;
            }
          }
        }
      }
      for (const rule_syntax& r : p.rules()) {
        prepare(r);
      }
      for (const std::uint32_t s : p.shown()) {
        if (s >= shown_predicates_.size()) {
          shown_predicates_.resize(s + 1, false);
        }
        shown_predicates_[s] = true;
      }
    }

    //! \brief Grounds the program.
    constexpr ground_program run()
    {
      pred_data_.resize(predicates_.size());
      for (prepared_rule& r : rules_) {
        plan(r);
      }
      const std::vector<std::vector<std::uint32_t>> order {components()};
      for (const std::vector<std::uint32_t>& component : order) {
        ground_component(component);
      }
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        if (rules_[k].head.empty()) {
          const std::vector<range> ranges(rules_[k].body.size(), range {});
          instantiate(k, rules_[k].plans.front(), ranges);
        }
      }
      classical_negation();
      return finish();
    }

  private:

    enum class status : std::uint8_t
    {
      none,
      possible,
      certain,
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
      match,    // a positive literal: scan or index lookup, then match
      lookup,   // a positive literal with every argument bound
      assign,   // X = t (pattern side unbound), possibly over an interval
      test,     // a comparison with both sides bound
      negative, // not a / not not a, every argument bound
    };

    struct step
    {
      step_kind     kind         {step_kind::test};
      std::uint32_t literal      {0};         // body literal index
      std::uint32_t index        {no_symbol}; // for match: the predicate index used, or no_symbol for a scan
      bool          pattern_left {false};     // for assign: the left side is the pattern
    };
    struct prepared_rule
    {
      std::vector<atom_syntax>       head;
      std::vector<literal_syntax>    body;
      std::uint32_t                  variables {0};
      std::vector<std::string>       names;
      std::size_t                    line      {0};
      std::vector<std::vector<step>> plans;     // [0]: no literal first; [1 + i]: recursive literal i first
      std::vector<std::uint32_t>     recursive; // the body literals on predicates of the head's component
    };
    struct range
    {
      std::uint32_t low  {0};
      std::uint32_t high {std::numeric_limits<std::uint32_t>::max()};
    };
    struct raw_rule
    {
      bool                                                choice {false};
      std::vector<std::uint32_t>                          head;
      std::vector<std::pair<std::uint32_t, literal_sign>> body;
    };

    // -- Preparation ----------------------------------------------------------------------------------------------

    [[noreturn]] static void unsafe(const prepared_rule& r,
                                    std::uint32_t        variable)
    {
      throw std::invalid_argument("line " + std::to_string(r.line) + ": unsafe variable "
                                  + (r.names[variable] == "_" ? std::string {"_ (anonymous)"} : r.names[variable]));
    }

    [[noreturn]] static void refuse(const prepared_rule& r,
                                    const std::string&   what)
    {
      throw std::invalid_argument("line " + std::to_string(r.line) + ": " + what);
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

    [[nodiscard]] constexpr bool anonymous(const prepared_rule& r,
                                           std::uint32_t        variable) const
    {
      return r.names[variable] == "_";
    }

    constexpr void prepare(const rule_syntax& source)
    {
      prepared_rule r {.head = source.head, .body = {}, .variables = source.variables, .names = source.names, .line = source.line, .plans = {}, .recursive = {}};
      for (const atom_syntax& h : r.head) {
        for (const std::uint32_t a : h.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            if (anonymous(r, v)) {
              refuse(r, "an anonymous variable in a head");
            }
          }
        }
      }
      for (const literal_syntax& l : source.body) {
        if (l.is_comparison) {
          for (const std::uint32_t side : {l.left, l.right}) {
            for (const std::uint32_t v : all_variables(side)) {
              if (anonymous(r, v)) {
                refuse(r, "an anonymous variable in a comparison");
              }
            }
          }
          const bool assignment {l.op == comparison::equal && !terms_[l.left].multiple};
          if ((terms_[l.left].multiple) || (terms_[l.right].multiple && !assignment)) {
            refuse(r, "an interval in a body outside 'X = a..b'");
          }
          r.body.push_back(l);
          continue;
        }
        for (const std::uint32_t a : l.atom.arguments) {
          if (terms_[a].multiple) {
            refuse(r, "an interval in a body atom");
          }
        }
        if (l.sign == literal_sign::positive) {
          r.body.push_back(l);
          continue;
        }
        // `not p(X, _)`: the anonymous variables are projected away by an auxiliary predicate.
        std::vector<std::uint32_t> named;
        bool                       projected {false};
        for (const std::uint32_t a : l.atom.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            if (anonymous(r, v)) {
              projected = true;
            }
            else if (std::ranges::find(named, v) == named.end()) {
              named.push_back(v);
            }
          }
        }
        if (!projected) {
          r.body.push_back(l);
          continue;
        }
        const auto aux {static_cast<std::uint32_t>(predicates_.size())};
        predicates_.push_back({.name = "#p" + std::to_string(aux), .arity = static_cast<std::uint32_t>(named.size()), .negated = false});
        atom_syntax projection {.predicate = aux, .arguments = {}};
        for (const std::uint32_t v : named) {
          terms_.push_back({.op = term_op::variable, .size = 1, .arity = 0, .value = no_symbol, .variable = v, .ground = false});
          projection.arguments.push_back(static_cast<std::uint32_t>(terms_.size() - 1));
        }
        literal_syntax positive {l};
        positive.sign           = literal_sign::positive;
        rules_.push_back({.head = {projection}, .body = {positive}, .variables = r.variables, .names = r.names, .line = r.line, .plans = {}, .recursive = {}});
        literal_syntax replaced {l};
        replaced.atom = projection;
        r.body.push_back(std::move(replaced));
      }
      rules_.push_back(std::move(r));
    }

    // -- Components -----------------------------------------------------------------------------------------------

    constexpr std::vector<std::vector<std::uint32_t>> components()
    {
      std::vector<graph::edge> arcs;
      for (const prepared_rule& r : rules_) {
        for (std::size_t h {0}; h < r.head.size(); ++h) {
          for (const literal_syntax& l : r.body) {
            if (!l.is_comparison) {
              arcs.emplace_back(r.head[h].predicate, l.atom.predicate);
            }
          }
          if (h > 0) {
            arcs.emplace_back(r.head[h - 1].predicate, r.head[h].predicate);
            arcs.emplace_back(r.head[h].predicate, r.head[h - 1].predicate);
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
        if (r.head.empty()) {
          continue;
        }
        const std::uint32_t c {pred_data_[r.head.front().predicate].component};
        for (std::uint32_t k {0}; k < r.body.size(); ++k) {
          if (!r.body[k].is_comparison && r.body[k].sign == literal_sign::positive && pred_data_[r.body[k].atom.predicate].component == c) {
            r.recursive.push_back(k);
          }
        }
        for (const std::uint32_t k : r.recursive) {
          r.plans.push_back(make_plan(r, k));
        }
      }
      return order;
    }

    // -- Planning -------------------------------------------------------------------------------------------------

    constexpr void plan(prepared_rule& r)
    {
      r.plans.clear();
      r.plans.push_back(make_plan(r, no_symbol));
    }

    // The order of evaluation of `r`'s body, `first` (a body literal, or no_symbol) first.
    constexpr std::vector<step> make_plan(prepared_rule& r,
                                          std::uint32_t  first)
    {
      std::vector<bool>  bound(r.variables, false);
      std::vector<bool>  done(r.body.size(), false);
      std::vector<step>  plan;
      const auto         all_bound = [&](std::uint32_t root) {
                                       return std::ranges::all_of(all_variables(root), [&](std::uint32_t v) {
                                                                    return bound[v];
                                                                  });
                                     };
      const auto         bind = [&](std::uint32_t root) {
                                  std::vector<std::uint32_t> binding;
                                  std::vector<std::uint32_t> arithmetic;
                                  variables_of(root, binding, arithmetic);
                                  for (const std::uint32_t v : binding) {
                                    bound[v] = true;
                                  }
                                };
      // Whether a positive literal may be matched now: the variables under its arithmetic are bound before or by
      // its own plain occurrences.
      const auto         matchable = [&](const literal_syntax& l) {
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
      const auto         add_match = [&](std::uint32_t k) {
                                       const literal_syntax&      l {r.body[k]};
                                       std::vector<std::uint32_t> positions;
                                       for (std::uint32_t a {0}; a < l.atom.arguments.size(); ++a) {
                                         if (all_bound(l.atom.arguments[a])) {
                                           positions.push_back(a);
                                         }
                                       }
                                       step s {.kind = step_kind::match, .literal = k};
                                       if (positions.size() == l.atom.arguments.size()) {
                                         s.kind = step_kind::lookup;
                                       }
                                       else if (!positions.empty()) {
                                         s.index = index_for(l.atom.predicate, positions);
                                       }
                                       plan.push_back(s);
                                       for (const std::uint32_t a : l.atom.arguments) {
                                         bind(a);
                                       }
                                       done[k] = true;
                                     };
      if (first != no_symbol) {
        add_match(first);
      }
      for (;;) {
        // 1. Tests whose variables are all bound.
        bool progress {false};
        for (std::uint32_t k {0}; k < r.body.size(); ++k) {
          const literal_syntax& l {r.body[k]};
          if (done[k]) {
            continue;
          }
          if (l.is_comparison && all_bound(l.left) && all_bound(l.right) && !terms_[l.right].multiple) {
            plan.push_back({.kind = step_kind::test, .literal = k});
            done[k]               = true;
            progress              = true;
          }
          else if (!l.is_comparison && l.sign != literal_sign::positive
                   && std::ranges::all_of(l.atom.arguments, [&](std::uint32_t a) {
                                            return all_bound(a);
                                          })) {
            plan.push_back({.kind = step_kind::negative, .literal = k});
            done[k]               = true;
            progress              = true;
          }
        }
        if (progress) {
          continue;
        }
        // 2. Assignments `pattern = t` with t bound.
        for (std::uint32_t k {0}; k < r.body.size() && !progress; ++k) {
          const literal_syntax& l {r.body[k]};
          if (done[k] || !l.is_comparison || l.op != comparison::equal) {
            continue;
          }
          for (const bool left : {true, false}) {
            const std::uint32_t        pattern {left ? l.left : l.right};
            const std::uint32_t        value   {left ? l.right : l.left};
            std::vector<std::uint32_t> binding;
            std::vector<std::uint32_t> arithmetic;
            variables_of(pattern, binding, arithmetic);
            const bool usable {all_bound(value) && !terms_[pattern].multiple && std::ranges::all_of(arithmetic, [&](std::uint32_t v) {
                                                                                                      return bound[v];
                                                                                                    })};
            if (usable) {
              plan.push_back({.kind = step_kind::assign, .literal = k, .pattern_left = left});
              bind(pattern);
              done[k]  = true;
              progress = true;
              break;
            }
          }
        }
        if (progress) {
          continue;
        }
        // 3. The positive literal with the most bound arguments.
        std::uint32_t best       {no_symbol};
        std::size_t   best_bound {0};
        for (std::uint32_t k {0}; k < r.body.size(); ++k) {
          const literal_syntax& l {r.body[k]};
          if (done[k] || l.is_comparison || l.sign != literal_sign::positive || !matchable(l)) {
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
          break;
        }
        add_match(best);
      }
      for (std::uint32_t k {0}; k < r.body.size(); ++k) {
        if (!done[k]) {
          const literal_syntax& l {r.body[k]};
          for (const std::uint32_t root : l.is_comparison ? std::vector<std::uint32_t> {l.left, l.right} : l.atom.arguments) {
            for (const std::uint32_t v : all_variables(root)) {
              if (!bound[v]) {
                unsafe(r, v);
              }
            }
          }
        }
      }
      for (const atom_syntax& h : r.head) {
        for (const std::uint32_t a : h.arguments) {
          for (const std::uint32_t v : all_variables(a)) {
            if (!bound[v]) {
              unsafe(r, v);
            }
          }
        }
      }
      return plan;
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
      indexes.push_back({.positions = positions, .keys = {}, .heads = {}, .next = {}, .used = 0});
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
        case term_op::add: {
            if ((b > 0 && a > high - b) || (b < 0 && a < low - b)) {
              return false;
            }
            out = a + b;
            return true;
          }
        case term_op::subtract: {
            if ((b < 0 && a > high + b) || (b > 0 && a < low + b)) {
              return false;
            }
            out = a - b;
            return true;
          }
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
        case term_op::remainder: {
            if (b == 0 || (a == low && b == -1)) {
              return false;
            }
            out = op == term_op::divide ? a / b : a % b;
            return true;
          }
        default: { // power
            if (b < 0) {
              if (a == 0) {
                return false;
              }
              if (a == 1) {
                out = 1;
              }
              else if (a == -1) {
                out = b % 2 == 0 ? 1 : -1;
              }
              else {
                out = 0;
              }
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
      if (top.op == term_op::value) {
        out.push_back(top.value);
        return true;
      }
      if (top.op == term_op::variable) {
        out.push_back(binding_[top.variable]);
        return true;
      }
      // Post-order over the term's nodes, each a set of values (a singleton unless an interval occurs).
      std::vector<std::vector<symbol>>&  stack {value_stack_};
      std::size_t                        depth {0};
      const std::uint32_t                first {root + 1 - top.size};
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
          for (const symbol s : stack[base]) {
            if (symbols_.kind(s) != symbol_kind::number) {
              return false;
            }
            const std::int64_t v {symbols_.value(s)};
            if (v == std::numeric_limits<std::int64_t>::min()) {
              return false;
            }
            const bool flip {t.op == term_op::negate || v < 0};
            result.push_back(symbols_.number(flip ? -v : v));
          }
        }
        else {
          for (const symbol a : stack[base]) {
            for (const symbol b : stack[base + 1]) {
              if (symbols_.kind(a) != symbol_kind::number || symbols_.kind(b) != symbol_kind::number) {
                return false;
              }
              const std::int64_t x {symbols_.value(a)};
              const std::int64_t y {symbols_.value(b)};
              if (t.op == term_op::interval) {
                for (std::int64_t v {x}; v <= y; ++v) {
                  result.push_back(symbols_.number(v));
                  if (v == std::numeric_limits<std::int64_t>::max()) {
                    break;
                  }
                }
                continue;
              }
              std::int64_t v {0};
              if (!checked(v, t.op, x, y)) {
                return false;
              }
              result.push_back(symbols_.number(v));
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

    // The single value of `root` (no interval in it), or no_symbol when undefined.
    constexpr symbol value(std::uint32_t root)
    {
      std::vector<symbol>& values {scratch_};
      if (!evaluate(root, values)) {
        return no_symbol;
      }
      return values.front();
    }

    // Matches `root` against `s`, binding unbound variables (recorded on the trail).
    constexpr bool match(std::uint32_t root,
                         symbol        s)
    {
      std::vector<std::pair<std::uint32_t, symbol>>& stack    {match_stack_};
      std::vector<std::pair<std::uint32_t, symbol>>& deferred {deferred_};
      stack.assign(1, {root, s});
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
      for (std::size_t k {0}; k < deferred.size(); ++k) {
        const auto [n, v] {deferred[k]};
        if (value(n) != v) {
          return false;
        }
      }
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

    // The atom `term` of predicate `p`, created (as impossible) if new.
    constexpr std::uint32_t atom_id(std::uint32_t p,
                                    symbol        term)
    {
      const std::uint32_t found {atom_table_.find(term, [&](std::uint32_t a) {
                                                    return atoms_[a].term == term;
                                                  })};
      if (found != no_symbol) {
        return found;
      }
      const auto a {static_cast<std::uint32_t>(atoms_.size())};
      atoms_.push_back({.term = term, .predicate = p});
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
      return h == 0 ? 1 : h;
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

    constexpr void ground_component(const std::vector<std::uint32_t>& component)
    {
      std::vector<std::uint32_t> rules;
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        const prepared_rule& r {rules_[k]};
        if (!r.head.empty() && std::ranges::find(component, r.head.front().predicate) != component.end()) {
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
      // Round 0: rules without recursive literals once; recursive ones see the atoms present (facts derived so
      // far count as the first delta).
      static_cast<void>(snapshot());
      for (const std::uint32_t k : rules) {
        if (rules_[k].recursive.empty()) {
          const std::vector<range> ranges(rules_[k].body.size(), range {});
          instantiate(k, rules_[k].plans.front(), ranges);
        }
      }
      // Rounds: each recursive literal in turn over the delta, the earlier ones over the old atoms, the later
      // ones over old and delta.
      for (const std::uint32_t p : component) {
        low[p]  = 0;
        high[p] = 0;
      }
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
              instantiate(k, rules_[k].plans[1 + i], ranges);
            }
          }
        }
      }
      for (const std::uint32_t p : component) {
        pred_data_[p].grounded = true;
      }
    }

    struct frame
    {
      std::size_t         trail   {0};
      std::uint32_t       cursor  {0};         // match: next position + 1 to try; assign: next value
      bool                started {false};
      std::uint32_t       atom    {no_symbol}; // the atom met, for the body
      bool                keep    {false};     // the literal stays in the ground body
      std::vector<symbol> values;
    };

    // Every instance of rule `k` by `plan`, each positive literal restricted to its range.
    constexpr void instantiate(std::uint32_t             k,
                               const std::vector<step>&  plan,
                               const std::vector<range>& ranges)
    {
      const prepared_rule& r {rules_[k]};
      binding_.assign(r.variables, no_symbol);
      trail_.clear();
      std::vector<frame> frames(plan.size());
      std::size_t        depth {0};
      for (;;) {
        if (depth == plan.size()) {
          emit(r, plan, frames);
          if (depth == 0) {
            return;
          }
          --depth;
          continue;
        }
        frame& f {frames[depth]};
        if (!f.started) {
          f.started = true;
          f.trail   = trail_.size();
          f.cursor  = no_symbol;
        }
        if (advance(r, plan[depth], ranges, f)) {
          ++depth;
          if (depth < plan.size()) {
            frames[depth].started = false;
          }
          continue;
        }
        undo(f.trail);
        f.started = false;
        if (depth == 0) {
          return;
        }
        --depth;
      }
    }

    // The next way step `s` holds (binding variables), or false when there is none left.
    constexpr bool advance(const prepared_rule&      r,
                           const step&               s,
                           const std::vector<range>& ranges,
                           frame&                    f)
    {
      undo(f.trail);
      const literal_syntax& l {r.body[s.literal]};
      switch (s.kind) {
        case step_kind::test: {
            if (f.cursor != no_symbol) {
              return false;
            }
            f.cursor = 0;
            return compare(l);
          }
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
        case step_kind::negative: {
            if (f.cursor != no_symbol) {
              return false;
            }
            f.cursor = 0;
            return negative(l, f);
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
              if (s.index == no_symbol) {
                f.cursor = position;
              }
              else {
                f.cursor = d.indexes[s.index].next[position];
              }
              if (position >= high) {
                continue;
              }
              if (position < rg.low) {
                if (s.index == no_symbol) {
                  return false;
                }
                f.cursor = 0; // chains run newest first: everything further is older still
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
      return h == 0 ? 1 : h;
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

    constexpr bool compare(const literal_syntax& l)
    {
      const symbol a {value(l.left)};
      const symbol b {value(l.right)};
      if (a == no_symbol || b == no_symbol) {
        return false;
      }
      switch (l.op) {
        case comparison::equal: {
            return a == b;
          }
        case comparison::not_equal: {
            return a != b;
          }
        case comparison::less: {
            return symbols_.compare(a, b) < 0;
          }
        case comparison::less_equal: {
            return symbols_.compare(a, b) <= 0;
          }
        case comparison::greater: {
            return symbols_.compare(a, b) > 0;
          }
        default: {
            return symbols_.compare(a, b) >= 0;
          }
      }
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

    constexpr void emit(const prepared_rule&      r,
                        const std::vector<step>&  plan,
                        const std::vector<frame>& frames)
    {
      raw_rule g;
      for (std::size_t k {0}; k < plan.size(); ++k) {
        const step& s {plan[k]};
        if ((s.kind == step_kind::match || s.kind == step_kind::lookup || s.kind == step_kind::negative) && frames[k].keep) {
          g.body.emplace_back(frames[k].atom, r.body[s.literal].sign);
        }
      }
      if (r.head.empty()) {
        raw_.push_back(std::move(g));
        return;
      }
      // Heads: each atom's values (several over an interval).
      std::vector<std::pair<std::uint32_t, symbol>> heads;
      for (const atom_syntax& h : r.head) {
        // Every combination of the arguments' values.
        std::vector<std::vector<symbol>> values(h.arguments.size());
        for (std::size_t a {0}; a < h.arguments.size(); ++a) {
          if (!evaluate(h.arguments[a], values[a])) {
            if (r.head.size() == 1) {
              return;
            }
            values.clear();
            break;
          }
        }
        if (values.size() != h.arguments.size()) {
          continue;
        }
        std::vector<std::size_t> pick(h.arguments.size(), 0);
        std::vector<symbol>      args(h.arguments.size());
        for (;;) {
          for (std::size_t a {0}; a < args.size(); ++a) {
            args[a] = values[a][pick[a]];
          }
          heads.emplace_back(h.predicate, atom_term(h.predicate, args));
          std::size_t a {args.size()};
          while (a > 0 && ++pick[a - 1] == values[a - 1].size()) {
            pick[a - 1] = 0;
            --a;
          }
          if (a == 0) {
            break;
          }
        }
      }
      if (heads.empty()) {
        return;
      }
      const bool facts {g.body.empty()};
      if (r.head.size() == 1) {
        // A normal rule, one per head value.
        for (const auto& [p, term] : heads) {
          const std::uint32_t a {atom_id(p, term)};
          if (atoms_[a].state == status::certain) {
            continue;
          }
          derive(a, facts);
          if (!facts) {
            raw_.push_back({.choice = false, .head = {a}, .body = g.body});
          }
        }
        return;
      }
      for (const auto& [p, term] : heads) {
        const std::uint32_t a {atom_id(p, term)};
        derive(a, facts && heads.size() == 1);
        g.head.push_back(a);
      }
      if (!facts || heads.size() != 1) {
        raw_.push_back(std::move(g));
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
          raw_.push_back({.choice = false, .head = {}, .body = {{a, literal_sign::positive}, {other, literal_sign::positive}}});
        }
      }
    }

    // -- Simplification and output --------------------------------------------------------------------------------

    constexpr ground_program finish()
    {
      // Certainty propagation: a rule whose remaining body holds makes its single head certain.
      const std::size_t                       n {atoms_.size()};
      std::vector<std::vector<std::uint32_t>> supports(n);  // rules with a positive or `not not` literal on the atom
      std::vector<std::vector<std::uint32_t>> blockers(n);  // rules with a `not` literal on the atom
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
        for (const auto& [a, sign] : raw_[k].body) {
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
        if (alive[k] && remaining[k] == 0) {
          ready(k);
        }
      }
      // A `not` literal on a possible atom blocks for good (atoms are not made impossible here).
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
      ground_program out;
      out.inconsistent_ = inconsistent;
      std::vector<std::uint32_t> number(n, no_symbol);
      const auto                 id = [&](std::uint32_t a) {
                                        if (number[a] == no_symbol) {
                                          number[a] = static_cast<std::uint32_t>(out.atoms_.size());
                                          out.atoms_.push_back(atoms_[a].term);
                                          out.shown_.push_back(shown(atoms_[a].predicate));
                                        }
                                        return number[a];
                                      };
      for (std::uint32_t k {0}; k < raw_.size() && !inconsistent; ++k) {
        const raw_rule& g {raw_[k]};
        if (!alive[k]) {
          continue;
        }
        ground_rule rule {.choice = g.choice, .head = {}, .positive = {}, .negative = {}, .double_negative = {}};
        bool        satisfied {false};
        for (const std::uint32_t a : g.head) {
          if (atoms_[a].state == status::certain) {
            satisfied = satisfied || !g.choice;
          }
          else {
            rule.head.push_back(id(a));
          }
        }
        if (satisfied || (g.choice && rule.head.empty())) {
          continue;
        }
        for (const auto& [a, sign] : g.body) {
          if (atoms_[a].state != status::possible) {
            continue; // certain positive literals hold; `not` on an impossible atom holds
          }
          if (sign == literal_sign::positive) {
            rule.positive.push_back(id(a));
          }
          else if (sign == literal_sign::negative) {
            rule.negative.push_back(id(a));
          }
          else {
            rule.double_negative.push_back(id(a));
          }
        }
        out.rules_.push_back(std::move(rule));
      }
      for (const atom_entry& e : atoms_) {
        if (e.state == status::certain) {
          out.facts_.push_back(e.term);
          if (shown(e.predicate)) {
            out.shown_facts_.push_back(e.term);
          }
        }
      }
      if (inconsistent) {
        out.atoms_.clear();
        out.shown_.clear();
        out.rules_.clear();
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

    symbol_store                                       symbols_;
    std::vector<term_node>                             terms_;
    std::vector<predicate>                             predicates_;
    std::vector<std::pair<std::string, symbol>>        constants_;
    std::vector<prepared_rule>                         rules_;
    std::vector<predicate_data>                        pred_data_;
    std::vector<atom_entry>                            atoms_;
    detail::id_table                                   atom_table_;
    std::vector<raw_rule>                              raw_;
    std::vector<symbol>                                binding_;
    std::vector<std::uint32_t>                         trail_;
    std::vector<std::vector<symbol>>                   value_stack_;
    std::vector<symbol>                                scratch_;
    std::vector<std::pair<std::uint32_t, symbol>>      match_stack_;
    std::vector<std::pair<std::uint32_t, symbol>>      deferred_;
    std::vector<bool>                                  shown_predicates_;
    bool                                               show_selected_ {false};
  };

  /*!
   * \brief The ground program of `p`.
   * \throws std::invalid_argument As `grounder::grounder`.
   */
  [[nodiscard]] constexpr ground_program ground(const program& p)
  {
    grounder g {p};
    return g.run();
  }
} // namespace logical::asp

#endif // LOGICAL_ASP_GROUND_HPP

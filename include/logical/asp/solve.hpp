/*!
 * \file solve.hpp
 * \brief Answer sets of a ground program, by CDCL on its completion with loop nogoods added lazily.
 *
 *        The completion (Clark's) gives each atom one variable and each distinct rule body one variable defined as
 *        the conjunction of its literals; a rule makes its body imply its head, and an atom implies the disjunction
 *        of the bodies of its rules. Head-cycle-free disjunctive rules are shifted into normal rules first. When
 *        the positive dependency graph of the atoms has cycles, a model of the completion may rest on atoms that
 *        support each other only: each model found is checked for such an *unfounded set* (the true atoms of a
 *        cycle that no rule derives from outside it), and when there is one, its loop nogoods (an atom of the set
 *        needs a rule body external to the set) are added and the search goes on, keeping what it has learnt.
 *        Answer sets are enumerated by blocking each one found.
 */
#ifndef LOGICAL_ASP_SOLVE_HPP
#define LOGICAL_ASP_SOLVE_HPP

#include "../core/stop.hpp"
#include "../graph/basic_graph.hpp"
#include "../graph/traversal.hpp"
#include "../sat/literal.hpp"
#include "../sat/solver.hpp"
#include "ground.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace logical::asp {

  using ::logical::stop_flag;
  using sat::status;

  //! \brief Counters of an `answer_set_solver`.
  struct answer_set_statistics
  {
    std::uint64_t answers      {0}; //!< Answer sets found.
    std::uint64_t models       {0}; //!< Models of the completion found (answer sets and rejected ones).
    std::uint64_t loop_nogoods {0}; //!< Loop nogood clauses added.
  };

  /*!
   * \brief Finds the answer sets of a ground program one after the other.
   */
  class answer_set_solver
  {
  public:

    /*!
     * \brief A solver of `program`.
     * \param program The ground program (copied).
     * \param options The options of the underlying SAT solver.
     * \throws std::invalid_argument When a disjunctive rule is not head-cycle-free (two of its head atoms depend
     *         positively on each other), which this solver does not handle yet.
     */
    constexpr explicit answer_set_solver(ground_program             program,
                                         const sat::solver_options& options = {})
      : program_ {std::move(program)}, sat_ {options}
    {
      build();
    }

    /*!
     * \brief Looks for an answer set not found before.
     * \param stop A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \return `satisfiable` with `answer()` set; `unsatisfiable` when there is no (further) answer set; `unknown`
     *         when stopped.
     */
    constexpr status next(stop_flag stop = nullptr)
    {
      if (exhausted_) {
        return status::unsatisfiable;
      }
      if (found_) {
        block();
        found_ = false;
        if (exhausted_) {
          return status::unsatisfiable;
        }
      }
      for (;;) {
        const status s {sat_.solve(std::span<const sat::literal> {}, sat::unlimited, stop)};
        if (s != status::satisfiable) {
          exhausted_ = s == status::unsatisfiable;
          return s;
        }
        ++stats_.models;
        if (founded()) {
          ++stats_.answers;
          found_ = true;
          return status::satisfiable;
        }
      }
    }

    //! \brief Whether atom `a` (of the ground program) holds in the answer set found last.
    [[nodiscard]] constexpr bool holds(std::uint32_t a) const
    {
      return sat_.model().at(a);
    }

    //! \brief The shown atoms of the answer set found last, as text, sorted.
    [[nodiscard]] constexpr std::vector<std::string> answer() const
    {
      std::vector<std::string> out;
      for (const symbol s : program_.shown_facts()) {
        out.push_back(program_.to_string(s));
      }
      for (std::uint32_t a {0}; a < program_.atom_count(); ++a) {
        if (program_.shown(a) && sat_.model().at(a)) {
          out.push_back(program_.to_string(program_.atom(a)));
        }
      }
      std::ranges::sort(out);
      return out;
    }

    //! \brief The counters.
    [[nodiscard]] constexpr const answer_set_statistics& stats() const noexcept
    {
      return stats_;
    }

    //! \brief Whether the program is tight (no positive cycle among its atoms): no unfounded set check needed.
    [[nodiscard]] constexpr bool tight() const noexcept
    {
      return cyclic_count_ == 0;
    }

  private:

    // A normal or choice rule after shifting: its head atoms, its body variable, its positive body atoms.
    struct rule
    {
      std::vector<std::uint32_t> head;
      sat::literal               body;
      std::vector<std::uint32_t> positive;
      bool                       choice {false};
    };

    // A (rule, head atom) pair of a cyclic atom, waiting for the rule's positive atoms of the atom's component.
    struct entry
    {
      std::uint32_t rule     {0};
      std::uint32_t head     {0};
      std::uint32_t internal {0}; // positive body atoms in the head's component
    };

    constexpr sat::literal fresh()
    {
      return sat::literal::positive(sat_.new_var());
    }

    // The variable of a body: one per distinct literal set; a single literal stands for itself.
    constexpr sat::literal body_literal(std::vector<sat::literal> literals)
    {
      std::ranges::sort(literals);
      literals.erase(std::ranges::unique(literals).begin(), literals.end());
      if (literals.empty()) {
        if (!has_true_) {
          true_     = fresh();
          has_true_ = true;
          sat_.add_clause({true_});
        }
        return true_;
      }
      if (literals.size() == 1) {
        return literals.front();
      }
      std::uint64_t h {0x2545F4914F6CDD1DULL};
      for (const sat::literal l : literals) {
        h = detail::mix(h, (std::uint64_t {l.var()} << 1U) | (l.sign() ? 1U : 0U));
      }
      const std::uint32_t found {body_table_.find(h, [&](std::uint32_t k) {
                                                    return bodies_[k] == literals;
                                                  })};
      if (found != no_symbol) {
        return body_vars_[found];
      }
      const sat::literal        b   {fresh()};
      std::vector<sat::literal> all {b};
      for (const sat::literal l : literals) {
        sat_.add_clause({~b, l});
        all.push_back(~l);
      }
      sat_.add_clause(all);
      body_table_.insert(h, static_cast<std::uint32_t>(bodies_.size()));
      bodies_.push_back(literals);
      body_vars_.push_back(b);
      return b;
    }

    constexpr void build()
    {
      const std::uint32_t n {static_cast<std::uint32_t>(program_.atom_count())};
      if (program_.inconsistent()) {
        exhausted_ = true;
        return;
      }
      for (std::uint32_t a {0}; a < n; ++a) {
        static_cast<void>(sat_.new_var());
      }
      // Positive dependency graph: head atom -> positive body atom.
      std::vector<graph::edge> arcs;
      for (const ground_rule& r : program_.rules()) {
        for (const std::uint32_t h : r.head) {
          for (const std::uint32_t p : r.positive) {
            arcs.emplace_back(h, p);
          }
        }
      }
      const graph::digraph       g   {n, arcs};
      const graph::components    scc {graph::strongly_connected_components(g)};
      std::vector<std::uint32_t> size(scc.count, 0);
      for (std::uint32_t a {0}; a < n; ++a) {
        ++size[scc.label[a]];
      }
      component_.assign(n, no_symbol);
      for (std::uint32_t a {0}; a < n; ++a) {
        if (size[scc.label[a]] > 1) {
          component_[a] = scc.label[a];
          ++cyclic_count_;
        }
      }
      // A rule `a :- a, ...` never supports `a`: it is left out of the atom's supports below.
      for (const ground_rule& r : program_.rules()) {
        std::vector<sat::literal> literals;
        literals.reserve(r.positive.size() + r.double_negative.size() + r.negative.size());
        for (const std::uint32_t p : r.positive) {
          literals.push_back(sat::literal::positive(p));
        }
        for (const std::uint32_t p : r.double_negative) {
          literals.push_back(sat::literal::positive(p));
        }
        for (const std::uint32_t p : r.negative) {
          literals.push_back(sat::literal::negative(p));
        }
        if (r.head.empty() && !r.choice) {
          sat_.add_clause(negated(body_literal(literals)));
          continue;
        }
        if (r.choice || r.head.size() == 1) {
          add_rule(r.head, literals, r.positive, r.choice);
          continue;
        }
        // Disjunction: refuse if not head-cycle-free, else shift.
        for (std::size_t i {0}; i < r.head.size(); ++i) {
          for (std::size_t j {i + 1}; j < r.head.size(); ++j) {
            if (component_[r.head[i]] != no_symbol && component_[r.head[i]] == component_[r.head[j]]) {
              throw std::invalid_argument("logical::asp: a disjunctive rule is not head-cycle-free");
            }
          }
        }
        std::vector<sat::literal> clause {~body_literal(literals)};
        for (const std::uint32_t h : r.head) {
          clause.push_back(sat::literal::positive(h));
        }
        sat_.add_clause(clause);
        for (const std::uint32_t h : r.head) {
          std::vector<sat::literal> shifted {literals};
          for (const std::uint32_t o : r.head) {
            if (o != h) {
              shifted.push_back(sat::literal::negative(o));
            }
          }
          add_rule({h}, shifted, r.positive, false, false);
        }
      }
      // Support: an atom needs one of its rules' bodies.
      std::vector<std::vector<sat::literal>> supports(n);
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        for (const std::uint32_t h : rules_[k].head) {
          if (std::ranges::find(rules_[k].positive, h) == rules_[k].positive.end()) {
            supports[h].push_back(rules_[k].body);
          }
        }
      }
      for (std::uint32_t a {0}; a < n; ++a) {
        std::vector<sat::literal> clause {sat::literal::negative(a)};
        clause.insert(clause.end(), supports[a].begin(), supports[a].end());
        sat_.add_clause(clause);
        sat_.freeze(a); // blocking clauses and loop nogoods name atoms
      }
      // Unfounded set bookkeeping.
      watches_.assign(n, {});
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        const rule& r {rules_[k]};
        for (const std::uint32_t h : r.head) {
          if (component_[h] == no_symbol) {
            continue;
          }
          sat_.freeze(r.body.var());
          entry e {.rule = k, .head = h, .internal = 0};
          for (const std::uint32_t p : r.positive) {
            if (component_[p] == component_[h]) {
              ++e.internal;
            }
          }
          const auto id {static_cast<std::uint32_t>(entries_.size())};
          entries_.push_back(e);
          for (const std::uint32_t p : r.positive) {
            if (component_[p] == component_[h]) {
              watches_[p].push_back(id);
            }
          }
          by_head_.resize(n);
          by_head_[h].push_back(k);
        }
      }
      by_head_.resize(n);
    }

    static constexpr std::vector<sat::literal> negated(sat::literal l)
    {
      return {~l};
    }

    constexpr void add_rule(const std::vector<std::uint32_t>& head,
                            std::vector<sat::literal>         literals,
                            const std::vector<std::uint32_t>& positive,
                            bool                              choice,
                            bool                              implies = true)
    {
      const sat::literal b {body_literal(std::move(literals))};
      if (!choice && implies) {
        sat_.add_clause({~b, sat::literal::positive(head.front())});
      }
      rules_.push_back({.head = head, .body = b, .positive = positive, .choice = choice});
    }

    // Whether the model is an answer set; when not, adds loop nogoods for its unfounded sets.
    constexpr bool founded()
    {
      if (cyclic_count_ == 0) {
        return true;
      }
      const std::vector<bool>& model {sat_.model()};
      const auto               value = [&](sat::literal l) {
                                         return model[l.var()] != l.sign();
                                       };
      const std::size_t          n {program_.atom_count()};
      std::vector<std::uint32_t> count(entries_.size(), 0);
      std::vector<bool>          active(entries_.size(), false);
      std::vector<bool>          found(n, false);
      std::vector<std::uint32_t> queue;
      for (std::uint32_t e {0}; e < entries_.size(); ++e) {
        const entry& x {entries_[e]};
        if (!model[x.head] || !value(rules_[x.rule].body)) {
          continue;
        }
        active[e] = true;
        count[e]  = x.internal;
        if (x.internal == 0 && !found[x.head]) {
          found[x.head] = true;
          queue.push_back(x.head);
        }
      }
      while (!queue.empty()) {
        const std::uint32_t p {queue.back()};
        queue.pop_back();
        for (const std::uint32_t e : watches_[p]) {
          if (active[e] && --count[e] == 0 && !found[entries_[e].head]) {
            found[entries_[e].head] = true;
            queue.push_back(entries_[e].head);
          }
        }
      }
      // The unfounded atoms, by component.
      std::vector<std::vector<std::uint32_t>> parts;
      std::vector<std::uint32_t>              part_of(n, no_symbol);
      std::vector<std::uint32_t>              part_index;
      for (std::uint32_t a {0}; a < n; ++a) {
        if (component_[a] == no_symbol || !model[a] || found[a]) {
          continue;
        }
        std::uint32_t k {0};
        while (k < part_index.size() && part_index[k] != component_[a]) {
          ++k;
        }
        if (k == part_index.size()) {
          part_index.push_back(component_[a]);
          parts.emplace_back();
        }
        parts[k].push_back(a);
        part_of[a] = k;
      }
      for (std::uint32_t k {0}; k < parts.size(); ++k) {
        const std::vector<std::uint32_t>& u {parts[k]};
        std::vector<sat::literal>         external;
        for (const std::uint32_t a : u) {
          for (const std::uint32_t r : by_head_[a]) {
            const bool inside {std::ranges::any_of(rules_[r].positive, [&](std::uint32_t p) {
                                                     return part_of[p] == k;
                                                   })};
            if (!inside) {
              external.push_back(rules_[r].body);
            }
          }
        }
        std::ranges::sort(external);
        external.erase(std::ranges::unique(external).begin(), external.end());
        for (const std::uint32_t a : u) {
          std::vector<sat::literal> clause {sat::literal::negative(a)};
          clause.insert(clause.end(), external.begin(), external.end());
          sat_.add_clause(clause);
          ++stats_.loop_nogoods;
        }
      }
      return parts.empty();
    }

    // Excludes the answer set found last.
    constexpr void block()
    {
      std::vector<sat::literal> clause;
      for (std::uint32_t a {0}; a < program_.atom_count(); ++a) {
        clause.push_back(sat::literal::make(a, sat_.model()[a]));
      }
      if (clause.empty() || !sat_.add_clause(clause)) {
        exhausted_ = true;
      }
    }

    ground_program                          program_;
    sat::solver                             sat_;
    std::vector<rule>                       rules_;
    std::vector<std::vector<sat::literal>>  bodies_;
    std::vector<sat::literal>               body_vars_;
    detail::id_table                        body_table_;
    sat::literal                            true_         {};
    bool                                    has_true_     {false};
    std::vector<std::uint32_t>              component_;
    std::uint32_t                           cyclic_count_ {0};
    std::vector<entry>                      entries_;
    std::vector<std::vector<std::uint32_t>> watches_;
    std::vector<std::vector<std::uint32_t>> by_head_;
    answer_set_statistics                   stats_;
    bool                                    found_     {false};
    bool                                    exhausted_ {false};
  };
} // namespace logical::asp

#endif // LOGICAL_ASP_SOLVE_HPP

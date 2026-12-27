/*!
 * \file solve.hpp
 * \brief Answer sets of a ground program, by CDCL on its completion with unfounded set propagation.
 *
 *        The completion (Clark's) gives each atom one variable and each distinct rule body one variable defined as
 *        the conjunction of its literals; a rule makes its body imply its head, and an atom implies the disjunction
 *        of the bodies of its rules. Head-cycle-free disjunctive rules are shifted into normal rules first. When
 *        the positive dependency graph of the atoms has cycles, a model of the completion may rest on atoms that
 *        support each other only, an *unfounded set* (atoms of a cycle that no rule derives from outside it). A
 *        propagator inside the search keeps a source rule for each such atom, one whose body is not false and that
 *        rests on atoms with a source, acyclically (as clasp does); the atoms left without one are an unfounded
 *        set, and each gets its loop nogood (it needs a rule body external to the set), unit by then. Every full
 *        assignment is checked, so the models found are the answer sets.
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
#include <limits>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace logical::asp {

  using ::logical::stop_flag;
  using sat::status;

  //! \brief Counters of an `answer_set_solver`.
  struct answer_set_statistics
  {
    std::uint64_t answers      {0}; //!< Answer sets found.
    std::uint64_t models       {0}; //!< Models of the completion found: the answer sets, as the search refutes
                                    //!< unfounded sets before an assignment is complete.
    std::uint64_t loop_nogoods {0}; //!< Loop nogoods the unfounded set propagator added.
    std::uint64_t cores        {0}; //!< Unsatisfiable cores the core-guided optimisation relaxed.
  };

  /*!
   * \brief How `answer_set_solver::minimise` looks for an optimum.
   */
  enum class optimisation : std::uint8_t
  {
    linear,      //!< Each answer set found bounds the next one's cost below its own (clasp's `bb`).
    core_guided, //!< Unsatisfiable cores of the cost terms assumed false raise a lower bound (OLL, clasp's `oll`).
  };

  /*!
   * \brief The default options of the SAT solver under `answer_set_solver`: the SAT defaults (focused and stable
   *        modes, Glucose restarts) without the ProbSAT walk at stable-mode rephasing and without congruence
   *        closure. On `benchmarks/bench_asp_compare.py`'s problems this takes a quarter of the time of Luby
   *        restarts (unit 60, as clasp's ASP configurations use), thirty times less on the pigeonhole; the walk, over
   *        the completion's body variables, costs the n-queens up to twenty times more conflicts. Congruence closure
   *        finds the AND gates of rule bodies, which the solver already shares by their literals: on the smallest
   *        instances of the 2015 and 2017 ASP competitions it solved two fewer within a minute, and on a program of
   *        700 000 rules (QualitativeSpatialReasoning) it took 4 of its 19 s.
   */
  [[nodiscard]] constexpr sat::solver_options answer_set_options() noexcept
  {
    sat::solver_options o {};
    o.walk       = false;
    o.congruence = false;
    return o;
  }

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
     * \param stop    A pointer to an atomic<bool> stop flag polled during the translation to SAT, or nullptr.
     * \throws std::invalid_argument When a disjunctive rule is not head-cycle-free (two of its head atoms depend
     *         positively on each other), which this solver does not handle yet.
     * \throws std::runtime_error When `stop` is raised during the translation.
     */
    constexpr explicit answer_set_solver(ground_program             program,
                                         const sat::solver_options& options = answer_set_options(),
                                         stop_flag                  stop    = nullptr)
      : program_ {std::move(program)}, sat_ {options}
    {
      build(stop);
      if (cyclic_count_ != 0) {
        static_cast<void>(resource(unsourced_, nullptr));
      }
    }

    /*!
     * \brief Looks for an answer set not found before.
     * \param stop          A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \param max_conflicts The conflict budget of this call, or `sat::unlimited`.
     * \return `satisfiable` with `answer()` set; `unsatisfiable` when there is no (further) answer set; `unknown`
     *         when stopped or out of budget (a later call carries on the search).
     */
    constexpr status next(stop_flag     stop          = nullptr,
                          std::uint64_t max_conflicts = sat::unlimited)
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
      std::uint64_t budget {max_conflicts};
      const status  s      {search({}, stop, budget)};
      exhausted_ = s == status::unsatisfiable;
      found_     = s == status::satisfiable;
      return s;
    }

    /*!
     * \brief Looks for an optimal answer set: the least cost at the highest priority, then at the next, and so on
     *        (lexicographically).
     *
     *        Without an objective it finds one answer set. Each improving answer set replaces `answer()`. Use it
     *        once, instead of `next`. The linear search improves an answer set until no cheaper one exists; the
     *        core-guided search assumes the cost terms false, the heaviest first, and relaxes each unsatisfiable core
     *        it meets with a cardinality constraint. Neither wins everywhere: on the three smallest instances of each
     *        optimisation family of the 2015 and 2017 ASP competitions (30, a minute each), the linear search solved
     *        15 and the core-guided one 20, CrossingMinimization in a hundredth of a second instead of up to 19 s,
     *        but not MarkovNL, which the linear search solves in 5 to 17 s.
     * \param stop A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \param max_conflicts The conflict budget of the whole optimisation, or `sat::unlimited`.
     * \param strategy The search for each priority's optimum.
     * \return `satisfiable` with an optimal `answer()` and `costs()`; `unsatisfiable` when there is no answer set;
     *         `unknown` when stopped or out of budget (`answer()` and `costs()` then hold the best answer set found,
     *         if any).
     */
    constexpr status minimise(stop_flag     stop          = nullptr,
                              std::uint64_t max_conflicts = sat::unlimited,
                              optimisation  strategy      = optimisation::linear)
    {
      std::uint64_t budget {max_conflicts};
      if (exhausted_) {
        return status::unsatisfiable;
      }
      const status first {search({}, stop, budget)};
      if (first != status::satisfiable) {
        exhausted_ = first == status::unsatisfiable;
        return first;
      }
      if (strategy == optimisation::core_guided) {
        return minimise_cores(stop, budget);
      }
      for (std::size_t level {0}; level < levels_.size(); ++level) {
        for (;;) {
          const sat::literal                    a           {fresh()};
          const std::vector<sat::literal>       assumptions {a};
          bound(level, costs_[level] - 1, &a);
          const status s                                    {search(assumptions, stop, budget)};
          sat_.add_clause({~a}); // retire the trial bound
          if (s == status::unknown) {
            return s;
          }
          if (s == status::unsatisfiable) {
            break;
          }
        }
        // The best cost at this level is optimal: keep it for good, then go down a level.
        bound(level, costs_[level], nullptr);
      }
      optimal_ = true;
      return status::satisfiable;
    }

    //! \brief The costs of the answer set found last, from the highest priority down (empty without objective).
    [[nodiscard]] constexpr const std::vector<std::int64_t>& costs() const noexcept
    {
      return costs_;
    }

    //! \brief The priorities of the objective, highest first (as `costs()` lists them).
    [[nodiscard]] constexpr const std::vector<std::int64_t>& priorities() const noexcept
    {
      return levels_;
    }

    //! \brief Whether `minimise` proved the answer set it found optimal.
    [[nodiscard]] constexpr bool optimal() const noexcept
    {
      return optimal_;
    }

    //! \brief Whether atom `a` (of the ground program) holds in the answer set found last.
    [[nodiscard]] constexpr bool holds(std::uint32_t a) const
    {
      return detail::bit_at(model_, a);
    }

    //! \brief The shown atoms of the answer set found last, as text, sorted.
    [[nodiscard]] constexpr std::vector<std::string> answer() const
    {
      std::vector<std::string> out;
      for (const symbol s : program_.shown_facts()) {
        out.push_back(program_.to_string(s));
      }
      for (std::uint32_t a {0}; a < program_.atom_count(); ++a) {
        if (program_.shown(a) && model_[a]) {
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

    //! \brief The counters of the underlying SAT solver.
    [[nodiscard]] constexpr const sat::statistics& sat_statistics() const noexcept
    {
      return sat_.stats();
    }

    //! \brief Whether the program is tight (no positive cycle among its atoms): no unfounded set check needed.
    [[nodiscard]] constexpr bool tight() const noexcept
    {
      return cyclic_count_ == 0;
    }

  private:

    // A normal or choice rule after shifting: its head atoms, its body variable, its positive body atoms.
    // A rule of the completion: a ground rule (`source`), or one head of a shifted disjunction, by reference.
    struct rule
    {
      std::uint32_t source {0};         // its ground rule, whose positive body it has
      std::uint32_t head   {no_symbol}; // its one head atom, or `no_symbol` for every head of `source` (a choice)
      sat::literal  body   {};
    };

    // The head atoms of `r`.
    [[nodiscard]] constexpr std::span<const std::uint32_t> heads_of(const rule& r) const
    {
      if (r.head == no_symbol) {
        return program_.rules()[r.source].head;
      }
      return {&r.head, 1};
    }

    // The positive body atoms of `r`.
    [[nodiscard]] constexpr std::span<const std::uint32_t> positive_of(const rule& r) const
    {
      return program_.rules()[r.source].positive;
    }

    // A (rule, head atom) pair of a cyclic atom: a possible source of the atom.
    struct entry
    {
      std::uint32_t rule  {0};
      std::uint32_t head  {0};
      sat::literal  body  {};
      std::uint32_t begin {0}; // the rule's positive atoms of the head's component: internal_[begin, end)
      std::uint32_t end   {0};
    };

    constexpr sat::literal fresh()
    {
      return sat::literal::positive(sat_.new_var());
    }

    // Models of the completion under `assumptions` until one is an answer set (loop nogoods added on the way), or
    // `unknown` once the conflicts of the calls have used up `budget` (decreased by them unless `sat::unlimited`).
    constexpr status search(const std::vector<sat::literal>& assumptions,
                            stop_flag                        stop,
                            std::uint64_t&                   budget)
    {
      for (;;) {
        if (budget == 0) {
          return status::unknown;
        }
        const std::uint64_t  used  {sat_.stats().conflicts};
        // The SAT solver backtracks between calls without a propagator to tell: the trail is read again.
        seen_   = 0;
        rescan_ = true;
        unfounded_propagator check {this};
        const status         s     {sat_.solve(std::span<const sat::literal> {assumptions}, budget, stop, cyclic_count_ == 0 ? nullptr : &check)};
        if (budget != sat::unlimited) {
          budget -= sat_.stats().conflicts - used;
        }
        if (s != status::satisfiable) {
          return s;
        }
        // The propagator saw the full assignment: a model of the completion without an unfounded set.
        ++stats_.models;
        ++stats_.answers;
        const std::vector<bool>& m {sat_.model()};
        model_.assign(m.begin(), m.begin() + static_cast<std::ptrdiff_t>(program_.atom_count()));
        costs_.assign(levels_.size(), 0);
        for (const auto& [level, weight, l] : objective_) {
          if (m[l.var()] != l.sign()) {
            costs_[level] += weight;
          }
        }
        return status::satisfiable;
      }
    }

    // The literal that holds exactly when every literal of `literals` holds.
    constexpr sat::literal all_of(std::vector<sat::literal> literals)
    {
      return body_literal(std::move(literals));
    }

    // The literal that holds exactly when some literal of `literals` holds.
    constexpr sat::literal any_of(std::vector<sat::literal> literals)
    {
      for (sat::literal& l : literals) {
        l = ~l;
      }
      return ~body_literal(std::move(literals));
    }

    constexpr sat::literal constant(bool value)
    {
      const sat::literal t {body_literal({})};
      return value ? t : ~t;
    }

    // The lists of a body, of a ground rule or of a `ground_body`.
    struct body_view
    {
      std::span<const std::uint32_t> positive;
      std::span<const std::uint32_t> negative;
      std::span<const std::uint32_t> double_negative;
      std::span<const std::uint32_t> aggregates;
      std::span<const std::uint32_t> negated_aggregates;
    };

    // The literals of a ground body (atoms and aggregates).
    constexpr std::vector<sat::literal> literals_of(const ground_body& b)
    {
      return literals_of(body_view {.positive           = b.positive,
                                    .negative           = b.negative,
                                    .double_negative    = b.double_negative,
                                    .aggregates         = b.aggregates,
                                    .negated_aggregates = b.negated_aggregates});
    }

    // The literals of a body's lists.
    constexpr std::vector<sat::literal> literals_of(const body_view& b)
    {
      std::vector<sat::literal> out;
      out.reserve(b.positive.size() + b.double_negative.size() + b.negative.size() + b.aggregates.size() + b.negated_aggregates.size());
      for (const std::uint32_t p : b.positive) {
        out.push_back(sat::literal::positive(p));
      }
      for (const std::uint32_t p : b.double_negative) {
        out.push_back(sat::literal::positive(p));
      }
      for (const std::uint32_t p : b.negative) {
        out.push_back(sat::literal::negative(p));
      }
      for (const std::uint32_t x : b.aggregates) {
        out.push_back(aggregate_literal(x));
      }
      for (const std::uint32_t x : b.negated_aggregates) {
        out.push_back(~aggregate_literal(x));
      }
      return out;
    }

    static constexpr std::uint64_t add_checked(std::uint64_t a,
                                               std::uint64_t b)
    {
      if (b > std::numeric_limits<std::uint64_t>::max() / 4 || a > (std::numeric_limits<std::uint64_t>::max() / 4) - b) {
        throw std::overflow_error("logical::asp: aggregate or objective weights too large");
      }
      return a + b;
    }

    static constexpr std::uint64_t magnitude(std::int64_t w) noexcept
    {
      return w < 0 ? 0U - static_cast<std::uint64_t>(w) : static_cast<std::uint64_t>(w);
    }

    // `sum c_i * l_i >= degree`, natively, or for at most one of few literals false (coefficient 1, the others at
    // the degree), as the clauses `B or a or b` for each pair of them: cheaper on a pigeonhole's holes or a choice of
    // exactly one.
    constexpr void add_row(std::span<const std::pair<std::uint64_t, sat::literal>> terms,
                           std::uint64_t                                           degree)
    {
      std::vector<sat::literal> big;
      std::vector<sat::literal> rest;
      for (const auto& [c, l] : terms) {
        if (c >= degree) {
          big.push_back(l);
        }
        else if (c == 1U) {
          rest.push_back(l);
        }
      }
      if (big.size() + rest.size() != terms.size() || rest.size() != degree + 1 || rest.size() > pairwise_limit) {
        sat_.add_pb(terms, degree);
        return;
      }
      std::vector<sat::literal> clause;
      for (std::size_t i {0}; i < rest.size(); ++i) {
        for (std::size_t j {i + 1}; j < rest.size(); ++j) {
          clause.assign(big.begin(), big.end());
          clause.push_back(rest[i]);
          clause.push_back(rest[j]);
          sat_.add_clause(clause);
        }
      }
    }

    // The most literals an at-most-one row is written as pairwise clauses for (120 clauses at most).
    static constexpr std::size_t pairwise_limit {16};

    // The literal that holds exactly when `sum w_i * l_i >= k`, by two native constraints.
    constexpr sat::literal at_least(const std::vector<std::pair<std::int64_t, sat::literal>>& terms,
                                    std::int64_t                                              k)
    {
      // A negative weight: w * l = |w| * ~l - |w|, so the degree grows by |w|.
      std::vector<std::pair<std::uint64_t, sat::literal>> positive;
      positive.reserve(terms.size() + 1);
      std::uint64_t shift {0};
      std::uint64_t total {0};
      for (const auto& [w, l] : terms) {
        if (w == 0) {
          continue;
        }
        const std::uint64_t m {magnitude(w)};
        positive.emplace_back(m, w > 0 ? l : ~l);
        total = add_checked(total, m);
        if (w < 0) {
          shift = add_checked(shift, m);
        }
      }
      const std::uint64_t mk {magnitude(k)};
      if (k < 0 && mk >= shift) {
        return constant(true);
      }
      const std::uint64_t degree {k < 0 ? shift - mk : add_checked(shift, mk)};
      if (degree == 0) {
        return constant(true);
      }
      if (degree > total) {
        return constant(false);
      }
      const sat::literal                                  r       {fresh()};
      std::vector<std::pair<std::uint64_t, sat::literal>> forward {positive};
      forward.emplace_back(degree, ~r);
      add_row(forward, degree);
      // not r -> sum <= degree - 1, that is: the complements sum to at least total - degree + 1.
      const std::uint64_t                                 back {total - degree + 1};
      std::vector<std::pair<std::uint64_t, sat::literal>> backward;
      backward.reserve(positive.size() + 1);
      for (const auto& [c, l] : positive) {
        backward.emplace_back(c, ~l);
      }
      backward.emplace_back(back, r);
      add_row(backward, back);
      return r;
    }

    // The literal of `value >= v` for a #min or #max aggregate over `terms` (weight, condition).
    constexpr sat::literal extreme_at_least(aggregate_function                                        function,
                                            const std::vector<std::pair<std::int64_t, sat::literal>>& terms,
                                            std::int64_t                                              v)
    {
      std::vector<sat::literal> picked;
      if (function == aggregate_function::max) {
        // #max >= v: some element of weight >= v holds (#inf when empty, below every v but #inf itself).
        if (v == std::numeric_limits<std::int64_t>::min()) {
          return constant(true);
        }
        for (const auto& [w, l] : terms) {
          if (w >= v) {
            picked.push_back(l);
          }
        }
        return any_of(picked);
      }
      // #min >= v: no element below v holds (#sup when empty).
      for (const auto& [w, l] : terms) {
        if (w < v) {
          picked.push_back(~l);
        }
      }
      return all_of(picked);
    }

    // The literal of ground aggregate `x`, created on first use.
    constexpr sat::literal aggregate_literal(std::uint32_t x)
    {
      if (aggregate_literals_.size() <= x) {
        aggregate_literals_.resize(x + 1, std::pair<bool, sat::literal> {false, sat::literal {}});
      }
      if (aggregate_literals_[x].first) {
        return aggregate_literals_[x].second;
      }
      const ground_aggregate&                            g {program_.aggregates()[x]};
      std::vector<std::pair<std::int64_t, sat::literal>> terms;
      terms.reserve(g.elements.size());
      for (const ground_element& e : g.elements) {
        if (g.function == aggregate_function::sum_plus && e.weight < 0) {
          continue;
        }
        std::vector<sat::literal> conditions;
        conditions.reserve(e.conditions.size());
        for (const ground_body& c : e.conditions) {
          conditions.push_back(all_of(literals_of(c)));
        }
        terms.emplace_back(g.function == aggregate_function::count ? 1 : e.weight, any_of(conditions));
      }
      const bool extreme {g.function == aggregate_function::min || g.function == aggregate_function::max};
      const auto ge = [&](std::int64_t v) {
                        return extreme ? extreme_at_least(g.function, terms, v) : at_least(terms, v);
                      };
      const auto le = [&](std::int64_t v) {
                        return v == std::numeric_limits<std::int64_t>::max() ? constant(true) : ~ge(v + 1);
                      };
      std::vector<sat::literal> guards;
      for (const ground_guard& guard : g.guards) {
        switch (guard.op) {
          case comparison::greater_equal:
            guards.push_back(ge(guard.bound));
            break;
          case comparison::less_equal:
            guards.push_back(le(guard.bound));
            break;
          case comparison::equal:
            guards.push_back(all_of({ge(guard.bound), le(guard.bound)}));
            break;
          default:
            guards.push_back(~all_of({ge(guard.bound), le(guard.bound)}));
            break;
        }
      }
      const sat::literal l {all_of(guards)};
      aggregate_literals_[x] = {true, l};
      return l;
    }

    // The core-guided search (OLL) for each priority's optimum in turn, after a first answer set: every term's cost
    // avoided is assumed; a core of these assumptions costs at least its least weight, which each of its members
    // loses, and the members' penalties then get one more soft bound, at most one of them, raised by one whenever
    // that bound is in a core in turn. An answer set under all the assumptions is optimal.
    // The same OLL as `sat::maxsat_solver` (sat/maxsat.hpp), which also trims, minimises and exhausts its cores; the
    // two are apart because a core here comes from `search`, which checks stability, not from the SAT solver alone. A
    // change to the relaxation in one belongs in the other.
    constexpr status minimise_cores(stop_flag      stop,
                                    std::uint64_t& budget)
    {
      struct soft
      {
        sat::literal  keep;   // assumed; false costs `weight`
        std::uint64_t weight;
        std::size_t   sum;    // the sum it bounds, or `none` for the objective's own terms
        std::size_t   bound;  // at most `bound` of that sum's penalties hold
      };
      constexpr std::size_t none {std::numeric_limits<std::size_t>::max()};
      for (std::size_t level {0}; level < levels_.size(); ++level) {
        // The literals whose truth avoids a cost (`l` for a negative weight on `l`, else `~l`), merged by variable:
        // of `l` and `~l`, one is false, so only the difference of their weights is at stake.
        std::vector<std::pair<sat::literal, std::uint64_t>> kept;
        for (const auto& [l, weight, literal] : objective_) {
          if (l == level) {
            kept.emplace_back(weight > 0 ? ~literal : literal, magnitude(weight));
          }
        }
        std::ranges::sort(kept, {}, [](const auto& k) { return k.first.code; });
        std::vector<soft>        softs;
        std::vector<std::size_t> slot; // each kept literal's soft, by code
        const auto               add = [&](sat::literal keep, std::uint64_t weight, std::size_t sum, std::size_t bound) {
                                         // Every literal kept is above those before: the objective's, then fresh.
                                         slot.resize(std::size_t {keep.code} + 1U, none);
                                         slot[keep.code]        = softs.size();
                                         softs.push_back({.keep = keep, .weight = weight, .sum = sum, .bound = bound});
                                       };
        for (std::size_t k {0}; k < kept.size();) {
          const sat::literal l   {kept[k].first};
          std::uint64_t      on  {0};
          std::uint64_t      off {0};
          for (; k < kept.size() && kept[k].first.var() == l.var(); ++k) {
            if (kept[k].first == l) {
              on = add_checked(on, kept[k].second);
            }
            else {
              off = add_checked(off, kept[k].second);
            }
          }
          if (on > off) {
            add(l, on - off, none, 0);
          }
          else if (off > on) {
            add(~l, off - on, none, 0);
          }
        }
        std::vector<std::vector<sat::literal>> sums; // the penalties of each core relaxed
        std::vector<sat::literal>              assumptions;
        // Stratified: only the softs at least `floor` heavy are assumed, and the floor goes down to the next weight
        // whenever they all hold. An answer set found on the way is kept when cheaper than the best so far.
        const auto heaviest_below = [&](std::uint64_t limit) {
                                      std::uint64_t w {0};
                                      for (const soft& s : softs) {
                                        if (s.weight < limit) {
                                          w = std::max(w, s.weight);
                                        }
                                      }
                                      return w;
                                    };
        std::vector<bool>         best_model {model_};
        std::vector<std::int64_t> best_costs {costs_};
        std::uint64_t             floor      {heaviest_below(std::numeric_limits<std::uint64_t>::max())};
        for (;;) {
          assumptions.clear();
          for (const soft& s : softs) {
            if (s.weight != 0 && s.weight >= floor) {
              assumptions.push_back(s.keep);
            }
          }
          const status s {search(assumptions, stop, budget)};
          if (s == status::unknown) {
            model_ = best_model;
            costs_ = best_costs;
            return s;
          }
          if (s == status::satisfiable) {
            if (costs_ < best_costs) { // the levels above are fixed: ties at this one go to the levels below
              best_model = model_;
              best_costs = costs_;
            }
            floor = heaviest_below(floor);
            if (floor == 0) {
              model_ = best_model;
              costs_ = best_costs;
              break;
            }
            continue;
          }
          // Never empty: the bounds kept so far hold in an answer set found before.
          const std::vector<sat::literal> core {sat_.core()};
          ++stats_.cores;
          std::uint64_t least                  {std::numeric_limits<std::uint64_t>::max()};
          for (const sat::literal l : core) {
            least = std::min(least, softs[slot[l.code]].weight);
          }
          std::vector<sat::literal> penalties;
          penalties.reserve(core.size());
          for (const sat::literal l : core) {
            const std::size_t i {slot[l.code]};
            softs[i].weight -= least;
            penalties.push_back(~l);
            const std::size_t sum  {softs[i].sum};
            const std::size_t next {softs[i].bound + 1U};
            if (sum != none && next < sums[sum].size()) {
              add(at_most(sums[sum], next), least, sum, next);
            }
          }
          if (penalties.size() > 1) {
            sums.push_back(std::move(penalties));
            add(at_most(sums.back(), 1), least, sums.size() - 1U, 1);
          }
        }
        // The answer set found is optimal at this level: keep its cost for good, then go down a level.
        bound(level, costs_[level], nullptr);
      }
      optimal_ = true;
      return status::satisfiable;
    }

    // A literal that, when true, keeps at most `k` (below their number) of `literals` true.
    constexpr sat::literal at_most(const std::vector<sat::literal>& literals,
                                   std::size_t                      k)
    {
      const sat::literal                                  r      {fresh()};
      const std::uint64_t                                 degree {literals.size() - k};
      std::vector<std::pair<std::uint64_t, sat::literal>> terms;
      terms.reserve(literals.size() + 1);
      for (const sat::literal l : literals) {
        terms.emplace_back(1, ~l);
      }
      terms.emplace_back(degree, ~r);
      add_row(terms, degree);
      return r;
    }

    // Adds `cost(level) <= limit`, under the activation literal `*a` when given.
    constexpr void bound(std::size_t         level,
                         std::int64_t        limit,
                         const sat::literal* a)
    {
      std::vector<std::pair<std::int64_t, sat::literal>> terms;
      for (const auto& [l, weight, literal] : objective_) {
        if (l == level) {
          terms.emplace_back(-weight, literal);
        }
      }
      // cost <= limit, that is -cost >= -limit.
      const sat::literal holds {at_least(terms, -limit)};
      if (a == nullptr) {
        sat_.add_clause({holds});
      }
      else {
        sat_.add_clause({~*a, holds});
      }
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

    // Throws once `stop` is raised, looked at every 1024 rules of the translation.
    static constexpr void poll(stop_flag     stop,
                               std::uint32_t k)
    {
      if ((k & 1023U) == 1023U && stop_requested(stop)) {
        throw std::runtime_error("logical::asp: translation stopped");
      }
    }

    constexpr void build(stop_flag stop)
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
      // The atoms an aggregate's conditions hold positively count as positive dependencies, whatever its bounds (an
      // over-approximation); those under `not` do not, an answer set fixing them. `L : C` counts the instances of C
      // where L is false: its L, negative there, supports the rule, and every atom of it counts.
      std::vector<std::vector<std::uint32_t>> through(program_.rules().size());
      for (std::uint32_t k {0}; k < program_.rules().size(); ++k) {
        poll(stop, k);
        const ground_rule& r {program_.rules()[k]};
        for (const std::uint32_t x : r.aggregates) {
          for (const ground_element& e : program_.aggregates()[x].elements) {
            for (const ground_body& c : e.conditions) {
              through[k].insert(through[k].end(), c.positive.begin(), c.positive.end());
              if (program_.aggregates()[x].conditional) {
                through[k].insert(through[k].end(), c.negative.begin(), c.negative.end());
                through[k].insert(through[k].end(), c.double_negative.begin(), c.double_negative.end());
              }
            }
          }
        }
        for (const std::uint32_t h : r.head) {
          for (const std::uint32_t p : r.positive) {
            arcs.emplace_back(h, p);
          }
          for (const std::uint32_t p : through[k]) {
            arcs.emplace_back(h, p);
          }
        }
      }
      const graph::digraph       g   {n, std::move(arcs)};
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
      for (std::uint32_t k {0}; k < program_.rules().size(); ++k) {
        poll(stop, k);
        for (const std::uint32_t h : program_.rules()[k].head) {
          for (const std::uint32_t p : through[k]) {
            if (p == h || (component_[h] != no_symbol && component_[h] == component_[p])) {
              throw std::invalid_argument("logical::asp: an aggregate or conditional literal in a positive cycle is not supported yet");
            }
          }
        }
      }
      through = std::vector<std::vector<std::uint32_t>> {}; // freed: the translation below is the memory peak
      // Disjunctions without a cyclic head (nor a head in their positive body), with the body variable of each.
      std::vector<std::pair<std::uint32_t, sat::literal>> grouped;
      // A rule `a :- a, ...` never supports `a`: it is left out of the atom's supports below.
      for (std::uint32_t k {0}; k < program_.rules().size(); ++k) {
        poll(stop, k);
        const ground_rule&              r        {program_.rules()[k]};
        const std::vector<sat::literal> literals {literals_of(body_view {.positive           = r.positive,
                                                                         .negative           = r.negative,
                                                                         .double_negative    = r.double_negative,
                                                                         .aggregates         = r.aggregates,
                                                                         .negated_aggregates = r.negated_aggregates})};
        if (r.head.empty()) { // a constraint (the grounder leaves out choice rules without atoms): one clause
          std::vector<sat::literal> clause {literals};
          for (sat::literal& l : clause) {
            l = ~l;
          }
          sat_.add_clause(clause);
          continue;
        }
        if (r.choice || r.head.size() == 1) {
          add_rule(k, r.choice ? no_symbol : r.head.front(), literals, r.choice);
          continue;
        }
        // Disjunction. Without a cyclic head, which no loop nogood names, it shares its shifting with the
        // disjunctions of the same heads, below. Otherwise: refuse if not head-cycle-free, else shift.
        if (std::ranges::none_of(r.head, [&](std::uint32_t h) {
                                   return component_[h] != no_symbol || std::ranges::find(r.positive, h) != r.positive.end();
                                 })) {
          grouped.emplace_back(k, body_literal(literals));
          continue;
        }
        for (std::size_t i {0}; i < r.head.size(); ++i) {
          for (std::size_t j {i + 1}; j < r.head.size(); ++j) {
            if (component_[r.head[i]] != no_symbol && component_[r.head[i]] == component_[r.head[j]]) {
              throw std::invalid_argument("logical::asp: a disjunctive rule is not head-cycle-free");
            }
          }
        }
        const sat::literal        body   {body_literal(literals)};
        std::vector<sat::literal> clause {~body};
        for (const std::uint32_t h : r.head) {
          clause.push_back(sat::literal::positive(h));
        }
        sat_.add_clause(clause);
        // Each head's shifted body is the body's literal and the other heads false: not the body's literals again.
        for (const std::uint32_t h : r.head) {
          std::vector<sat::literal> shifted {body};
          for (const std::uint32_t o : r.head) {
            if (o != h) {
              shifted.push_back(sat::literal::negative(o));
            }
          }
          add_rule(k, h, shifted, false, false);
        }
      }
      shift_grouped(grouped, stop);
      grouped = std::vector<std::pair<std::uint32_t, sat::literal>> {};
      // Support: an atom needs one of its rules' bodies.
      std::vector<std::vector<sat::literal>> supports(n);
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        const std::span<const std::uint32_t> positive {positive_of(rules_[k])};
        for (const std::uint32_t h : heads_of(rules_[k])) {
          if (std::ranges::find(positive, h) == positive.end()) {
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
      supports = std::vector<std::vector<sat::literal>> {};
      // The objective: one literal per term, its priority's rank (highest first) as level.
      for (const ground_minimize& m : program_.objective()) {
        levels_.push_back(m.priority);
      }
      std::ranges::sort(levels_, std::ranges::greater {});
      levels_.erase(std::ranges::unique(levels_).begin(), levels_.end());
      // Every cost stays within 2^62 in magnitude, so `cost - 1` and `-weight` never overflow.
      std::vector<std::uint64_t> spread(levels_.size(), 0);
      for (const ground_minimize& m : program_.objective()) {
        std::vector<sat::literal> conditions;
        conditions.reserve(m.conditions.size());
        for (const ground_body& c : m.conditions) {
          conditions.push_back(all_of(literals_of(c)));
        }
        const auto         level {static_cast<std::size_t>(std::ranges::find(levels_, m.priority) - levels_.begin())};
        const sat::literal l     {any_of(conditions)};
        spread[level] = add_checked(spread[level], magnitude(m.weight));
        sat_.freeze(l.var()); // the cost bounds name it
        objective_.emplace_back(level, m.weight, l);
      }
      // Unfounded set bookkeeping.
      watches_.assign(n, {});
      for (std::uint32_t k {0}; k < rules_.size(); ++k) {
        const rule& r {rules_[k]};
        for (const std::uint32_t h : heads_of(r)) {
          if (component_[h] == no_symbol) {
            continue;
          }
          sat_.observe(r.body.var());
          const auto          id    {static_cast<std::uint32_t>(entries_.size())};
          const auto          begin {static_cast<std::uint32_t>(internal_.size())};
          for (const std::uint32_t p : positive_of(r)) {
            if (component_[p] == component_[h]) {
              watches_[p].push_back(id);
              internal_.push_back(p);
            }
          }
          entries_.push_back({.rule  = k,
                              .head  = h,
                              .body  = r.body,
                              .begin = begin,
                              .end   = static_cast<std::uint32_t>(internal_.size())});
          by_head_.resize(n);
          by_head_[h].push_back(k);
        }
      }
      by_head_.resize(n);
      // Source pointers: each cyclic atom's rule (entry) that supports it without a cycle, as far as the bodies not
      // false allow; the propagator keeps them up to date during the search.
      if (cyclic_count_ != 0) {
        of_head_.assign(n, {});
        by_body_.assign(std::size_t {2} *sat_.num_vars(), {});
        for (std::uint32_t e {0}; e < entries_.size(); ++e) {
          of_head_[entries_[e].head].push_back(e);
          by_body_[entries_[e].body.code].push_back(e);
        }
        source_.assign(n, no_symbol);
        listed_.assign(n, false);
        count_.assign(entries_.size(), 0);
        counted_.assign(entries_.size(), false);
        for (std::uint32_t a {0}; a < n; ++a) {
          if (component_[a] != no_symbol) {
            sat_.observe(a);
            unsourced_.push_back(a);
            listed_[a] = true;
          }
        }
        rescan_ = true;
      }
      // Shared bodies are looked up while translating only: a body met later gets a variable of its own.
      bodies_     = std::vector<std::vector<sat::literal>> {};
      body_vars_  = std::vector<sat::literal> {};
      body_table_ = detail::id_table {};
    }

    // The unfounded set propagator over the SAT search: a thin view on the solver, made for each call.
    class unfounded_propagator final : public sat::propagator
    {
    public:

      constexpr explicit unfounded_propagator(answer_set_solver* owner) noexcept : owner_ {owner}
      {}

      constexpr void propagate(const sat::solver&                      s,
                               std::vector<std::vector<sat::literal>>& lemmas) override
      {
        owner_->propagate_unfounded(s, lemmas);
      }

      constexpr void backtrack(std::size_t size) override
      {
        owner_->seen_   = std::min(owner_->seen_, size);
        owner_->rescan_ = true;
      }

    private:

      answer_set_solver* owner_;
    };

    // Takes the source away from `a`, and from every atom whose source rests on it.
    constexpr void lose_source(std::uint32_t a)
    {
      std::vector<std::uint32_t>& stack {stack_};
      stack.assign(1, a);
      source_[a] = no_symbol;
      while (!stack.empty()) {
        const std::uint32_t p {stack.back()};
        stack.pop_back();
        if (!listed_[p]) {
          listed_[p] = true;
          unsourced_.push_back(p);
        }
        fresh_.push_back(p);
        for (const std::uint32_t e : watches_[p]) {
          const std::uint32_t h {entries_[e].head};
          if (source_[h] == e) {
            source_[h] = no_symbol;
            stack.push_back(h);
          }
        }
      }
    }

    // Gives a source to the atoms of `candidates` that a rule whose body is not false supports from atoms with a
    // source (step by step, so that no source rests on a cycle); returns those left without one. Without a search
    // (`s` null), no body is false.
    constexpr std::vector<std::uint32_t> resource(const std::vector<std::uint32_t>& candidates,
                                                  const sat::solver               * s)
    {
      const auto is_false = [s](sat::literal l) {
                              return s != nullptr && s->value(l) < 0;
                            };
      std::vector<std::uint32_t>& ready   {ready_};
      std::vector<std::uint32_t>& touched {touched_};
      for (const std::uint32_t a : candidates) {
        for (const std::uint32_t e : of_head_[a]) {
          const entry& x {entries_[e]};
          if (is_false(x.body)) {
            continue;
          }
          std::uint32_t missing {0};
          for (std::uint32_t k {x.begin}; k < x.end; ++k) {
            missing += source_[internal_[k]] == no_symbol ? 1U : 0U;
          }
          count_[e]   = missing;
          counted_[e] = true;
          touched.push_back(e);
          if (missing == 0) {
            ready.push_back(e);
          }
        }
      }
      while (!ready.empty()) {
        const std::uint32_t e {ready.back()};
        ready.pop_back();
        const std::uint32_t h {entries_[e].head};
        if (source_[h] != no_symbol) {
          continue;
        }
        source_[h] = e;
        for (const std::uint32_t w : watches_[h]) {
          if (counted_[w] && --count_[w] == 0) {
            ready.push_back(w);
          }
        }
      }
      for (const std::uint32_t e : touched) {
        counted_[e] = false;
      }
      touched.clear();
      std::vector<std::uint32_t> left;
      for (const std::uint32_t a : candidates) {
        if (source_[a] == no_symbol) {
          left.push_back(a);
        }
      }
      return left;
    }

    // Keeps the sources up to date with the trail; the atoms left without one, unless false, are an unfounded set:
    // each gets its loop nogood (with every external body false, it is unit).
    constexpr void propagate_unfounded(const sat::solver&                      s,
                                       std::vector<std::vector<sat::literal>>& lemmas)
    {
      const std::span<const sat::literal> trail {s.trail()};
      for (std::size_t k {seen_}; k < trail.size(); ++k) {
        const std::size_t falsified {(~trail[k]).code};
        if (falsified >= by_body_.size()) {
          continue; // a variable made after the build: no rule body
        }
        for (const std::uint32_t e : by_body_[falsified]) {
          if (source_[entries_[e].head] == e) {
            lose_source(entries_[e].head);
          }
        }
      }
      seen_ = trail.size();
      // Checks that find nothing space the next ones out (twice as far each time, up to `check_interval_max`
      // fixpoints; losses are still recorded meanwhile), and a full trail is always checked.
      if (!s.complete() && waited_ < interval_) {
        ++waited_;
        return;
      }
      waited_ = 0;
      const auto is_false = [&](sat::literal l) {
                              return s.value(l) < 0;
                            };
      // Each atom is at most once in the pool: in `unsourced_` through `listed_`, in `fresh_` because an atom
      // loses its source once before the next call gives it one again.
      std::vector<std::uint32_t>        candidates;
      const std::vector<std::uint32_t>& pool {rescan_ ? unsourced_ : fresh_};
      for (const std::uint32_t a : pool) {
        if (source_[a] == no_symbol && !is_false(sat::literal::positive(a))) {
          candidates.push_back(a);
        }
      }
      rescan_ = false;
      fresh_.clear();
      std::erase_if(unsourced_, [&](std::uint32_t a) {
                      listed_[a] = source_[a] == no_symbol;
                      return !listed_[a];
                    });
      const std::vector<std::uint32_t> unfounded {resource(candidates, &s)};
      interval_ = unfounded.empty() ? std::min<std::uint32_t>((interval_ * 2U) + 1U, check_interval_max) : 0U;
      if (unfounded.empty()) {
        return;
      }
      // The loops of the unfounded atoms' support among themselves (rules whose body is not false): a loop that no
      // other supports has every external body false, so its nogoods are short and unit.
      std::vector<std::uint32_t>& local {local_};
      local.assign(program_.atom_count(), no_symbol);
      for (std::uint32_t k {0}; k < unfounded.size(); ++k) {
        local[unfounded[k]] = k;
      }
      std::vector<graph::edge> arcs;
      for (const std::uint32_t a : unfounded) {
        for (const std::uint32_t e : of_head_[a]) {
          if (is_false(entries_[e].body)) {
            continue;
          }
          for (const std::uint32_t p : positive_of(rules_[entries_[e].rule])) {
            if (local[p] != no_symbol) {
              arcs.emplace_back(local[p], local[a]);
            }
          }
        }
      }
      const graph::digraph    support {unfounded.size(), arcs};
      const graph::components pieces  {graph::strongly_connected_components(support)};
      std::vector<bool>       supported(pieces.count, false);
      for (const graph::edge& arc : arcs) {
        if (pieces.label[arc.source] != pieces.label[arc.target]) {
          supported[pieces.label[arc.target]] = true;
        }
      }
      std::vector<std::vector<std::uint32_t>> members(pieces.count);
      for (std::uint32_t k {0}; k < unfounded.size(); ++k) {
        members[pieces.label[k]].push_back(unfounded[k]);
        local[unfounded[k]] = pieces.label[k]; // from now on, each unfounded atom's piece
      }
      std::vector<sat::literal> external;
      for (std::uint32_t piece {0}; piece < pieces.count; ++piece) {
        if (supported[piece]) {
          // Refuted once the loops it rests on are false: checked again at the next call.
          fresh_.insert(fresh_.end(), members[piece].begin(), members[piece].end());
          continue;
        }
        external.clear();
        for (const std::uint32_t a : members[piece]) {
          for (const std::uint32_t r : by_head_[a]) {
            if (std::ranges::none_of(positive_of(rules_[r]), [&](std::uint32_t p) { return local[p] == piece; })) {
              external.push_back(rules_[r].body);
            }
          }
        }
        std::ranges::sort(external);
        external.erase(std::ranges::unique(external).begin(), external.end());
        for (const std::uint32_t a : members[piece]) {
          std::vector<sat::literal> lemma {sat::literal::negative(a)};
          lemma.insert(lemma.end(), external.begin(), external.end());
          lemmas.push_back(std::move(lemma));
          ++stats_.loop_nogoods;
        }
      }
    }

    // Adds rule `source` (its head `head`, or all its heads when `no_symbol`) with body `literals`; a rule but a
    // choice implies its head unless `implies` is false (a shifted head, which the disjunction's clause implies).
    // Shifts the disjunctions of `grouped` (rule, body literal), none with a cyclic head, once per distinct set of
    // heads, as clasp does: `H :- B1. H :- B2.` is `H :- d.` with `d` the disjunction of the bodies, so each head atom
    // of `H` gets one shifted body, `d` and the other heads false, whatever the number of rules (711 360
    // disjunctions, 10 374 distinct, in a QualitativeSpatialReasoning instance of the 2015 competition).
    constexpr void shift_grouped(const std::vector<std::pair<std::uint32_t, sat::literal>>& grouped,
                                 stop_flag                                                  stop)
    {
      std::vector<std::uint32_t> keys; // the sorted distinct heads of each disjunction, one after the other
      std::vector<std::uint32_t> ends; // where those of each end in `keys`
      ends.reserve(grouped.size());
      for (const auto& [k, body] : grouped) {
        const std::span<const std::uint32_t> heads {program_.rules()[k].head};
        const auto                           start {static_cast<std::ptrdiff_t>(keys.size())};
        keys.insert(keys.end(), heads.begin(), heads.end());
        std::ranges::sort(keys.begin() + start, keys.end());
        keys.erase(std::ranges::unique(keys.begin() + start, keys.end()).begin(), keys.end());
        ends.push_back(static_cast<std::uint32_t>(keys.size())); // at most the program's head atoms: 32 bits
      }
      const auto key = [&](std::uint32_t g) {
                         const std::uint32_t start {g == 0 ? 0U : ends[g - 1]};
                         return std::span<const std::uint32_t> {keys.data() + start, ends[g] - start};
                       };
      std::vector<std::uint32_t> order(grouped.size());
      for (std::uint32_t g {0}; g < order.size(); ++g) {
        order[g] = g;
      }
      std::ranges::sort(order, [&](std::uint32_t a, std::uint32_t b) {
                          return std::ranges::lexicographical_compare(key(a), key(b));
                        });
      std::vector<sat::literal> bodies;
      std::uint32_t             groups {0};
      for (std::size_t i {0}; i < order.size(); ++groups) {
        poll(stop, groups);
        const std::span<const std::uint32_t> heads {key(order[i])};
        bodies.clear();
        std::size_t j                              {i};
        for (; j < order.size() && std::ranges::equal(key(order[j]), heads); ++j) {
          bodies.push_back(grouped[order[j]].second);
        }
        const sat::literal        d      {bodies.size() == 1 ? bodies.front() : any_of(bodies)};
        std::vector<sat::literal> clause {~d};
        for (const std::uint32_t h : heads) {
          clause.push_back(sat::literal::positive(h));
        }
        sat_.add_clause(clause);
        for (const std::uint32_t h : heads) {
          std::vector<sat::literal> shifted {d};
          for (const std::uint32_t o : heads) {
            if (o != h) {
              shifted.push_back(sat::literal::negative(o));
            }
          }
          add_rule(grouped[order[i]].first, h, shifted, false, false);
        }
        i = j;
      }
    }

    constexpr void add_rule(std::uint32_t             source,
                            std::uint32_t             head,
                            std::vector<sat::literal> literals,
                            bool                      choice,
                            bool                      implies = true)
    {
      const sat::literal b {body_literal(std::move(literals))};
      if (!choice && implies) {
        sat_.add_clause({~b, sat::literal::positive(head)});
      }
      rules_.push_back({.source = source, .head = head, .body = b});
    }

    // Excludes the answer set found last.
    constexpr void block()
    {
      std::vector<sat::literal> clause;
      for (std::uint32_t a {0}; a < program_.atom_count(); ++a) {
        clause.push_back(sat::literal::make(a, model_[a]));
      }
      if (clause.empty() || !sat_.add_clause(clause)) {
        exhausted_ = true;
      }
    }

    ground_program                                                   program_;
    sat::solver                                                      sat_;
    std::vector<rule>                                                rules_;
    std::vector<std::vector<sat::literal>>                           bodies_;
    std::vector<sat::literal>                                        body_vars_;
    detail::id_table                                                 body_table_;
    sat::literal                                                     true_         {};
    bool                                                             has_true_     {false};
    std::vector<std::uint32_t>                                       component_;
    std::uint32_t                                                    cyclic_count_ {0};
    std::vector<entry>                                               entries_;
    std::vector<std::vector<std::uint32_t>>                          watches_;
    std::vector<std::vector<std::uint32_t>>                          by_head_;
    std::vector<std::vector<std::uint32_t>>                          of_head_;   // entries by head
    std::vector<std::vector<std::uint32_t>>                          by_body_;   // entries by body literal
    std::vector<std::uint32_t>                                       source_;    // entry, or no_symbol
    std::vector<std::uint32_t>                                       unsourced_; // atoms that lost theirs
    std::vector<bool>                                                listed_;    // in unsourced_
    std::vector<std::uint32_t>                                       fresh_;     // lost since the last call
    std::vector<std::uint32_t>                                       count_;
    std::vector<bool>                                                counted_;
    std::vector<std::uint32_t>                                       stack_;
    std::vector<std::uint32_t>                                       local_;
    std::vector<std::uint32_t>                                       internal_; // entries' internal atoms
    std::vector<std::uint32_t>                                       ready_;
    std::vector<std::uint32_t>                                       touched_;
    std::size_t                                                      seen_              {0};
    std::uint32_t                                                    interval_          {0}; // fixpoints between checks
    std::uint32_t                                                    waited_            {0};
    static constexpr std::uint32_t                                   check_interval_max {7};
    bool                                                             rescan_            {false};
    answer_set_statistics                                            stats_;
    std::vector<std::pair<bool, sat::literal>>                       aggregate_literals_;
    std::vector<std::int64_t>                                        levels_;
    std::vector<std::tuple<std::size_t, std::int64_t, sat::literal>> objective_;
    std::vector<std::int64_t>                                        costs_;
    std::vector<bool>                                                model_;
    bool                                                             optimal_   {false};
    bool                                                             found_     {false};
    bool                                                             exhausted_ {false};
  };
} // namespace logical::asp

#endif // LOGICAL_ASP_SOLVE_HPP

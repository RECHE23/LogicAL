/*!
 * \file maxsat.hpp
 * \brief Weighted partial MaxSAT: a WCNF value, strict MaxSAT-Evaluation input and output, and a header-only
 *        core-guided solver based on OLL/RC2.
 *
 *        Soft clauses are enforced temporarily with assumption literals. A core raises the lower bound by its
 *        minimum weight, splits heavier weights, and relaxes the core with a lazily extended threshold counter.
 *        Every model found supplies an upper bound by costing the original, unrelaxed formula.
 */
#ifndef LOGICAL_SAT_MAXSAT_HPP
#define LOGICAL_SAT_MAXSAT_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "cnf.hpp"
#include "dimacs.hpp"
#include "literal.hpp"
#include "solver.hpp"

namespace logical::sat {

  /*!
   * \brief A soft (weighted) clause.
   */
  struct soft_clause
  {
    clause        literals; //!< The clause's literals.
    std::uint64_t weight;   //!< The cost of falsifying the clause.

    [[nodiscard]] friend constexpr bool operator==(const soft_clause&,
                                                   const soft_clause&) = default;
  };

  /*!
   * \brief A weighted partial CNF formula.
   *
   *        Hard clauses must all hold; a model minimises the sum of the weights of falsified soft clauses.
   *        `num_vars` includes variables declared but unused. Adding a clause raises it when necessary.
   */
  class wcnf
  {
  public:

    //! \brief An empty formula.
    constexpr wcnf() = default;

    /*!
     * \brief A formula declaring `variables` variables.
     * \param variables The number of variables.
     * \throws std::length_error If `variables > max_variables`.
     */
    constexpr explicit wcnf(std::uint32_t variables) : num_vars_ {variables}
    {
      if (variables > max_variables) {
        throw std::length_error("logical::sat::wcnf: too many variables");
      }
    }

    //! \brief The declared number of variables.
    [[nodiscard]] constexpr std::uint32_t num_vars() const noexcept
    {
      return num_vars_;
    }

    //! \brief The hard clauses.
    [[nodiscard]] constexpr const std::vector<clause>& hard() const noexcept
    {
      return hard_;
    }

    //! \brief The soft clauses.
    [[nodiscard]] constexpr const std::vector<soft_clause>& soft() const noexcept
    {
      return soft_;
    }

    //! \brief The number of all clauses.
    [[nodiscard]] constexpr std::size_t num_clauses() const noexcept
    {
      return hard_.size() + soft_.size();
    }

    /*!
     * \brief Appends a hard clause.
     * \param literals The clause.
     * \throws std::length_error If a literal names a variable outside the supported range.
     */
    constexpr void add_hard(std::span<const literal> literals)
    {
      cover(literals);
      hard_.emplace_back(literals.begin(), literals.end());
    }

    //! \brief Appends a hard clause; initializer-list overload.
    constexpr void add_hard(std::initializer_list<literal> literals)
    {
      add_hard(std::span<const literal> {literals.begin(), literals.size()});
    }

    /*!
     * \brief Appends a soft clause.
     * \param literals The clause.
     * \param weight   The cost of falsifying it.
     * \throws std::invalid_argument If `weight` is zero.
     * \throws std::length_error If a literal names a variable outside the supported range.
     */
    constexpr void add_soft(std::span<const literal> literals,
                            std::uint64_t            weight)
    {
      if (weight == 0) {
        throw std::invalid_argument("logical::sat::wcnf::add_soft: weight must be positive");
      }
      cover(literals);
      soft_.push_back(soft_clause {
        .literals = clause(literals.begin(), literals.end()),
        .weight   = weight,
      });
    }

    //! \brief Appends a soft clause; initializer-list overload.
    constexpr void add_soft(std::initializer_list<literal>  literals,
                            std::uint64_t                   weight)
    {
      add_soft(std::span<const literal> {literals.begin(), literals.size()}, weight);
    }

    [[nodiscard]] friend constexpr bool operator==(const wcnf&,
                                                   const wcnf&) = default;

  private:

    constexpr void cover(std::span<const literal> literals)
    {
      for (const literal l : literals) {
        if (l.var() >= max_variables) {
          throw std::length_error("logical::sat::wcnf: variable out of range");
        }
        if (l.var() >= num_vars_) {
          num_vars_ = l.var() + 1;
        }
      }
    }

    std::uint32_t            num_vars_ {0};
    std::vector<clause>      hard_;
    std::vector<soft_clause> soft_;
  };

  /*!
   * \brief The options controlling RC2 refinements in `maxsat_solver`.
   */
  struct maxsat_options
  {
    bool           stratification  {true};     //!< Boolean-lexicographic, diversity-based weight strata.
    bool           exhaustion      {true};     //!< Exhaust a newly extracted core before returning to the main loop.
    bool           am1             {true};     //!< Detect and process at-most-one objective cliques at each stratum.
    std::uint64_t  am1_budget      {10000000}; //!< Propagation literals each AM1 detection spends (`0`: unlimited).
    std::size_t    trim            {5};        //!< Core-trimming rounds before minimisation (`0` disables trimming).
    bool           minimisation    {true};     //!< Deletion-based core minimisation, lightest literals first.
    std::uint64_t  minimise_budget {1000};     //!< Conflicts all the probes minimising one core may spend (as RC2).
    std::uint64_t  minimise_ticks  {10000000}; //!< Search ticks one core's probes may spend, or the finding call's.
    solver_options sat             {};         //!< Options of the underlying SAT solver.
  };

  /*!
   * \brief Work performed by `maxsat_solver`.
   */
  struct maxsat_statistics
  {
    std::size_t   sat_calls        {0}; //!< Calls to the incremental SAT solver.
    std::uint64_t sat_conflicts    {0}; //!< Total conflicts spent by those SAT calls.
    std::size_t   cores            {0}; //!< Cores processed by the main core-guided loop.
    std::size_t   core_literals    {0}; //!< Sum of the sizes of those cores.
    std::size_t   largest_core     {0}; //!< Size of the largest main core.
    std::size_t   minimised_cores  {0}; //!< Main cores on which minimisation removed a literal.
    std::size_t   exhaustion_steps {0}; //!< Bound proofs, including the original core, tested by exhaustion.
    std::size_t   hardened         {0}; //!< Objective literals fixed hard from an upper/lower gap.
    std::size_t   strata           {0}; //!< Weight strata entered.
    std::size_t   am1_constraints  {0}; //!< At-most-one cliques processed before the main loop.
    std::size_t   am1_literals     {0}; //!< Sum of literals in processed at-most-one cliques.
  };

  /*!
   * \brief The result of a MaxSAT solve.
   */
  enum class maxsat_status : std::uint8_t
  {
    optimal,       //!< The lower and upper bounds meet.
    satisfiable,   //!< A best model was found, but the resource budget or stop flag ended the proof.
    unsatisfiable, //!< The hard clauses have no model.
    unknown,       //!< The budget ended before any model was found.
  };

  /*!
   * \brief The cost of a WCNF model.
   * \throws std::overflow_error If the cost exceeds `uint64_t`.
   */
  [[nodiscard]] constexpr std::uint64_t maxsat_cost(const wcnf&              formula,
                                                    const std::vector<bool>& model)
  {
    std::uint64_t cost {0};
    for (const soft_clause& soft : formula.soft()) {
      bool satisfied {false};
      for (const literal l : soft.literals) {
        if (l.var() >= model.size()) {
          throw std::out_of_range("logical::sat::maxsat_cost: model is too short");
        }
        if (model[l.var()] != l.sign()) {
          satisfied = true;
          break;
        }
      }
      if (!satisfied) {
        if (std::numeric_limits<std::uint64_t>::max() - cost < soft.weight) {
          throw std::overflow_error("logical::sat::maxsat_cost: total weight exceeds uint64_t");
        }
        cost += soft.weight;
      }
    }
    return cost;
  }

  /*!
   * \brief A weighted partial MaxSAT solver using core-guided OLL/RC2.
   *
   *        Formula additions are accepted until the first `solve` call. Search may resume after an interrupted
   *        or budget-limited `solve`; clauses cannot be added afterwards. `model()` contains one truth value for each
   *        original WCNF variable, not for selector and counter variables.
   *
   *        `asp::answer_set_solver::minimise` with `optimisation::core_guided` runs the same relaxation without the
   *        core reduction (its cores come from the stability check): a change to the relaxation here belongs there too.
   */
  class maxsat_solver
  {
  public:

    //! \brief An empty solver with default options.
    constexpr maxsat_solver() : maxsat_solver {maxsat_options {}}
    {}

    /*!
     * \brief An empty solver with `options`.
     * \param options The core-guided and underlying SAT options.
     */
    constexpr explicit maxsat_solver(const maxsat_options& options) : options_ {options}, oracle_ {sat_options(options)}
    {
      if (options.minimisation && options.minimise_budget == 0) {
        throw std::invalid_argument("logical::sat::maxsat_solver: minimise_budget must be positive");
      }
    }

    /*!
     * \brief A solver initialised with `formula`.
     * \param formula The weighted partial formula.
     * \param options The core-guided and underlying SAT options.
     */
    constexpr explicit maxsat_solver(const wcnf&           formula,
                                     const maxsat_options& options = {}) : maxsat_solver {options}
    {
      original_ = formula;
    }

    /*!
     * \brief Adds a hard clause before the first solve.
     * \param literals The clause.
     * \throws std::logic_error If solving has already started.
     */
    constexpr void add_hard(std::span<const literal> literals)
    {
      require_building();
      original_.add_hard(literals);
    }

    //! \brief Adds a hard clause; initializer-list overload.
    constexpr void add_hard(std::initializer_list<literal> literals)
    {
      add_hard(std::span<const literal> {literals.begin(), literals.size()});
    }

    /*!
     * \brief Adds a soft clause before the first solve.
     * \param literals The clause.
     * \param weight   Its positive cost.
     * \throws std::logic_error If solving has already started.
     * \throws std::invalid_argument If `weight` is zero.
     */
    constexpr void add_soft(std::span<const literal> literals,
                            std::uint64_t            weight)
    {
      require_building();
      original_.add_soft(literals, weight);
    }

    //! \brief Adds a soft clause; initializer-list overload.
    constexpr void add_soft(std::initializer_list<literal>  literals,
                            std::uint64_t                   weight)
    {
      add_soft(std::span<const literal> {literals.begin(), literals.size()}, weight);
    }

    /*!
     * \brief Adds a hard pseudo-Boolean constraint `sum coefficient_i * literal_i >= degree` before the first solve,
     *        propagated natively by the SAT oracle (`solver::add_pb`).
     * \param terms  Its (coefficient, literal) terms.
     * \param degree Its degree.
     * \throws std::logic_error If solving has already started.
     */
    constexpr void add_hard_pb(std::span<const std::pair<std::uint64_t, literal>> terms,
                               std::uint64_t                                      degree)
    {
      require_building();
      hard_pb_.emplace_back(std::vector<std::pair<std::uint64_t, literal>> {terms.begin(), terms.end()}, degree);
    }

    /*!
     * \brief Computes a MaxSAT model, optionally stopping at a conflict budget or stop flag.
     * \param max_conflicts The total additional CDCL conflicts allowed, or `unlimited`.
     * \param stop          A flag polled by the SAT searches.
     * \return `optimal`, `unsatisfiable`, or the best known `satisfiable` / `unknown`.
     * \throws std::overflow_error If the formula's total weight or lower bound exceeds `uint64_t`.
     */
    [[nodiscard]] constexpr maxsat_status solve(std::uint64_t max_conflicts = unlimited,
                                                stop_flag     stop          = nullptr)
    {
      if (!started_) {
        initialise();
      }
      started_ = true;
      if (answer_ == maxsat_status::optimal || answer_ == maxsat_status::unsatisfiable) {
        return answer_;
      }
      const std::uint64_t conflict_start {oracle_.stats().conflicts};
      for (;;) {
        if (interrupted(conflict_start, max_conflicts, stop)) {
          return finish_interrupted();
        }
        harden_gap();
        const std::vector<literal> assumptions {active_assumptions()};
        if (assumptions.empty() && lower_bound_ >= upper_bound_ && has_model_) {
          model_  = best_model_;
          answer_ = maxsat_status::optimal;
          return answer_;
        }
        const std::uint64_t        remaining {conflict_remaining(conflict_start, max_conflicts)};
        const logical::sat::status result    {call_solver(assumptions, remaining, stop)};
        if (result == logical::sat::status::unsatisfiable) {
          const std::uint64_t  core_ticks    {last_call_ticks_};
          std::vector<literal> core          {oracle_.core()};
          if (options_.trim > 0 && core.size() > 1) {
            core = trim(core, conflict_start, max_conflicts, stop);
          }
          std::ranges::sort(core);
          const auto core_duplicates         {std::ranges::unique(core)};
          core.erase(core_duplicates.begin(), core_duplicates.end());
          const std::size_t    original_size {core.size()};
          if (options_.minimisation && core.size() > 1) {
            core = minimise(core, core_ticks, conflict_start, max_conflicts, stop);
          }
          std::ranges::sort(core);
          const auto duplicates {std::ranges::unique(core)};
          core.erase(duplicates.begin(), duplicates.end());
          if (core.empty()) {
            // An empty core refutes the hard clauses alone: found by this call, or by a trimming or minimisation
            // probe that reached a root-level conflict after the assumptions alone had produced a core.
            answer_ = maxsat_status::unsatisfiable;
            model_.clear();
            best_model_.clear();
            return answer_;
          }
          stats_.cores++;
          stats_.core_literals   += core.size();
          stats_.largest_core     = std::max(stats_.largest_core, core.size());
          stats_.minimised_cores += static_cast<std::size_t>(original_size > core.size());
          process_core(core, conflict_start, max_conflicts, stop);
          if (interrupted(conflict_start, max_conflicts, stop)) {
            return finish_interrupted();
          }
        }
        else if (result == logical::sat::status::satisfiable) {
          record_model(oracle_.model());
          // With every active assumption satisfied, the reformulated objective is the lower bound, so a model found
          // at the last stratum is optimal too: the bounds then meet.
          if (lower_bound_ == upper_bound_) {
            model_  = best_model_;
            answer_ = maxsat_status::optimal;
            return answer_;
          }
          harden_gap();
          advance_stratum();
          if (options_.am1) {
            adapt_am1();
          }
        }
        else {
          return finish_interrupted();
        }
      }
      return answer_;
    }

    /*!
     * \brief Offers a model of the hard constraints found elsewhere, kept when cheaper than the best one: a better
     *        upper bound lets the search harden more objective literals.
     * \param model One truth value per original variable (more are ignored).
     * \throws std::out_of_range If the model is shorter than the formula's variables.
     */
    constexpr void offer_model(const std::vector<bool>& model)
    {
      if (!started_) {
        initialise();
        started_ = true;
      }
      if (model.size() < original_.num_vars()) {
        throw std::out_of_range("logical::sat::maxsat_solver::offer_model: model is too short");
      }
      if (answer_ != maxsat_status::optimal && answer_ != maxsat_status::unsatisfiable) {
        record_model(model);
      }
    }

    //! \brief The best cost proved by `solve`; undefined if no model has been found.
    [[nodiscard]] constexpr std::uint64_t cost() const noexcept
    {
      return upper_bound_;
    }

    //! \brief The best model found, as one bool per original variable.
    [[nodiscard]] constexpr const std::vector<bool>& model() const noexcept
    {
      return model_;
    }

    //! \brief The proved cost lower bound.
    [[nodiscard]] constexpr std::uint64_t lower_bound() const noexcept
    {
      return lower_bound_;
    }

    //! \brief The original formula.
    [[nodiscard]] constexpr const wcnf& formula() const noexcept
    {
      return original_;
    }

    //! \brief Core-guided work counters.
    [[nodiscard]] constexpr const maxsat_statistics& stats() const noexcept
    {
      return stats_;
    }

    //! \brief The latest solve status.
    [[nodiscard]] constexpr maxsat_status status() const noexcept
    {
      return answer_;
    }

  private:

    struct counter
    {
      struct totalizer_node
      {
        std::size_t          left   {no_node};
        std::size_t          right  {no_node};
        std::uint32_t        leaves {0};
        bool                 leaf   {false};
        literal              value  {};
        std::vector<literal> outputs;
      };

      std::vector<literal>        inputs;
      std::vector<totalizer_node> nodes;
      std::vector<literal>        thresholds;
      std::size_t                 root         {no_node};
      std::size_t                 bound        {0};
      literal                     always_false {};
      std::size_t                 live_entry   {no_node};

      static constexpr std::size_t no_node     {~std::size_t {0}};
    };
    struct entry
    {
      literal                      assumption;
      std::uint64_t                weight;
      bool                         active {true};
      std::size_t                  sum    {no_sum};
      std::size_t                  bound  {0};
      static constexpr std::size_t no_sum {~std::size_t {0}};
    };

    static constexpr std::uint32_t no_entry {~std::uint32_t {0}};

    [[nodiscard]] static constexpr solver_options sat_options(const maxsat_options& options)
    {
      solver_options sat {options.sat};
      sat.preprocess = false;
      sat.inprocess  = false;
      return sat;
    }

    constexpr void require_building() const
    {
      if (started_) {
        throw std::logic_error("logical::sat::maxsat_solver: formula additions after solve are unsupported");
      }
    }

    constexpr void initialise()
    {
      const cnf hard {hard_formula()};
      if (!oracle_.add_cnf(hard)) {
        return;
      }
      for (const auto& [terms, degree] : hard_pb_) {
        if (!oracle_.add_pb(terms, degree)) {
          return;
        }
      }
      for (const soft_clause& c : original_.soft()) {
        literal assumption;
        if (c.literals.size() == 1) {
          assumption = c.literals.front();
        }
        else {
          assumption = literal::positive(oracle_.new_var());
          clause relaxed {c.literals};
          relaxed.push_back(~assumption);
          (void)oracle_.add_clause(relaxed);
        }
        (void)add_objective(assumption, c.weight);
      }
      std::uint64_t total {0};
      for (const entry& e : entries_) {
        if (std::numeric_limits<std::uint64_t>::max() - total < e.weight) {
          throw std::overflow_error("logical::sat::maxsat_solver: total soft weight exceeds uint64_t");
        }
        total += e.weight;
      }
      upper_bound_ = total;
      refresh_strata();
      stratum_       = choose_stratum(0);
      stats_.strata += static_cast<std::size_t>(stratum_ != 0);
      if (options_.am1) {
        adapt_am1();
      }
    }

    [[nodiscard]] constexpr cnf hard_formula() const
    {
      cnf formula {original_.num_vars()};
      for (const clause& c : original_.hard()) {
        formula.add_clause(c);
      }
      return formula;
    }

    [[nodiscard]] constexpr std::size_t add_objective(literal       assumption,
                                                      std::uint64_t weight,
                                                      std::size_t   sum   = entry::no_sum,
                                                      std::size_t   bound = 0)
    {
      const std::uint32_t existing {entry_index(assumption)};
      if (existing != no_entry) {
        entry& e {entries_[existing]};
        if (std::numeric_limits<std::uint64_t>::max() - e.weight < weight) {
          throw std::overflow_error("logical::sat::maxsat_solver: objective weight exceeds uint64_t");
        }
        e.weight        += weight;
        heaviest_added_  = std::max(heaviest_added_, e.weight);
        if (sum != entry::no_sum) {
          e.sum   = sum;
          e.bound = bound;
        }
        strata_dirty_       = true;
        return existing;
      }
      entries_.push_back(entry {
        .assumption = assumption,
        .weight     = weight,
        .active     = true,
        .sum        = sum,
        .bound      = bound,
      });
      const std::size_t index {entries_.size() - 1U};
      index_entry(index);
      active_pos_.push_back(active_entries_.size());
      active_entries_.push_back(index);
      heaviest_added_     = std::max(heaviest_added_, weight);
      strata_dirty_       = true;
      return index;
    }

    [[nodiscard]] constexpr std::uint64_t conflict_remaining(std::uint64_t start,
                                                             std::uint64_t budget) const
    {
      if (budget == unlimited) {
        return unlimited;
      }
      const std::uint64_t spent {oracle_.stats().conflicts - start};
      return spent >= budget ? 0 : budget - spent;
    }

    [[nodiscard]] constexpr bool budget_exhausted(std::uint64_t start,
                                                  std::uint64_t budget) const
    {
      return budget != unlimited && conflict_remaining(start, budget) == 0;
    }

    [[nodiscard]] constexpr bool interrupted(std::uint64_t start,
                                             std::uint64_t budget,
                                             stop_flag     stop) const
    {
      return budget_exhausted(start, budget) || stop_requested(stop);
    }

    [[nodiscard]] constexpr logical::sat::status call_solver(std::span<const literal> assumptions,
                                                             std::uint64_t            budget,
                                                             stop_flag                stop)
    {
      ++stats_.sat_calls;
      const std::uint64_t        before {oracle_.stats().conflicts};
      const std::uint64_t        ticks  {oracle_.stats().search_ticks};
      const logical::sat::status result {oracle_.solve(assumptions, budget, stop)};
      stats_.sat_conflicts += oracle_.stats().conflicts - before;
      last_call_ticks_      = oracle_.stats().search_ticks - ticks;
      return result;
    }

    [[nodiscard]] constexpr maxsat_status finish_interrupted()
    {
      if (has_model_) {
        model_  = best_model_;
        answer_ = maxsat_status::satisfiable;
      }
      else {
        model_.clear();
        answer_ = maxsat_status::unknown;
      }
      return answer_;
    }

    constexpr void record_model(const std::vector<bool>& full)
    {
      std::vector<bool>   model {full.begin(), full.begin() + static_cast<std::ptrdiff_t>(original_.num_vars())};
      const std::uint64_t cost  {maxsat_cost(original_, model)};
      if (cost < upper_bound_ || !has_model_) {
        upper_bound_  = cost;
        best_model_   = std::move(model);
        model_        = best_model_;
        has_model_    = true;
      }
    }

    [[nodiscard]] constexpr std::vector<literal> active_assumptions() const
    {
      // Heaviest first, as RC2 orders its selectors: the solver decides assumptions in order, so the first conflict,
      // and with it the core, tends to involve heavy literals and to raise the lower bound by a large weight.
      std::vector<std::size_t> chosen;
      chosen.reserve(active_entries_.size());
      for (const std::size_t idx : active_entries_) {
        if (!options_.stratification || entries_[idx].weight >= stratum_) {
          chosen.push_back(idx);
        }
      }
      std::ranges::sort(chosen, [this](const std::size_t a,
                                       const std::size_t b) {
                          return entries_[a].weight != entries_[b].weight ? entries_[a].weight > entries_[b].weight : a < b;
                        });
      std::vector<literal> assumptions;
      assumptions.reserve(chosen.size());
      for (const std::size_t idx : chosen) {
        assumptions.push_back(entries_[idx].assumption);
      }
      return assumptions;
    }

    constexpr void advance_stratum()
    {
      refresh_strata();
      // Strata are sorted by decreasing weight; the next one starts at the first weight below the current stratum.
      const auto          below {std::ranges::find_if(strata_weights_, [this](const std::uint64_t w) {
                                                        return w < stratum_;
                                                      })};
      const std::uint64_t next  {choose_stratum(static_cast<std::size_t>(below - strata_weights_.begin()))};
      stratum_ = next;
      ++stats_.strata;
    }

    constexpr void refresh_strata()
    {
      if (!options_.stratification) {
        strata_weights_.clear();
        strata_smaller_sum_.clear();
        strata_smaller_count_.clear();
        strata_dirty_ = false;
        return;
      }
      if (!strata_dirty_) {
        return;
      }
      std::vector<std::uint64_t> weights;
      weights.reserve(active_entries_.size());
      for (const std::size_t idx : active_entries_) {
        weights.push_back(entries_[idx].weight);
      }
      std::ranges::sort(weights, std::greater<std::uint64_t> {});
      strata_weights_.clear();
      strata_weight_sums_.clear();
      strata_weight_counts_.clear();
      for (const std::uint64_t w : weights) {
        if (strata_weights_.empty() || strata_weights_.back() != w) {
          strata_weights_.push_back(w);
          strata_weight_sums_.push_back(w);
          strata_weight_counts_.push_back(1);
        }
        else {
          strata_weight_sums_.back() += w;
          ++strata_weight_counts_.back();
        }
      }
      strata_smaller_sum_.assign(strata_weights_.size(), 0);
      strata_smaller_count_.assign(strata_weights_.size(), 0);
      std::uint64_t smaller_sum   {0};
      std::size_t   smaller_count {0};
      for (std::size_t i {strata_weights_.size()}; i != 0; --i) {
        const std::size_t k {i - 1};
        strata_smaller_sum_[k]   = smaller_sum;
        strata_smaller_count_[k] = smaller_count;
        smaller_sum             += strata_weight_sums_[k];
        smaller_count           += strata_weight_counts_[k];
      }
      strata_dirty_ = false;
    }

    [[nodiscard]] constexpr std::uint64_t choose_stratum(std::size_t start) const
    {
      if (start >= strata_weights_.size()) {
        return 0;
      }
      const std::size_t levels {strata_weights_.size()};
      std::size_t       end    {start};
      for (;;) {
        const std::uint64_t smaller_sum   {strata_smaller_sum_[end]};
        const std::size_t   smaller_count {strata_smaller_count_[end]};
        if (end + 1 == levels || strata_weights_[end] > smaller_sum) {
          break;
        }
        const std::size_t remaining_levels {levels - end - 1};
        if (smaller_count * 2U > remaining_levels * levels) {
          break;
        }
        ++end;
      }
      return strata_weights_[end];
    }

    constexpr void harden_gap()
    {
      const std::uint64_t gap {upper_bound_ - lower_bound_};
      // Weights only shrink after an entry is created, so a pass is needed only when the gap shrank or an entry
      // heavier than the gap appeared since the previous pass.
      if (gap >= last_harden_gap_ && heaviest_added_ <= gap) {
        return;
      }
      last_harden_gap_ = gap;
      heaviest_added_  = 0;
      std::vector<std::size_t> to_harden;
      for (const std::size_t idx : active_entries_) {
        if (entries_[idx].weight > gap) {
          to_harden.push_back(idx);
        }
      }
      for (const std::size_t idx : to_harden) {
        entry& e {entries_[idx]};
        (void)oracle_.add_clause(std::span<const literal> {&e.assumption, 1});
        deactivate_entry(idx);
        ++stats_.hardened;
      }
      compact_entries();
    }

    [[nodiscard]] static constexpr bool adjacent(const std::vector<std::vector<std::uint32_t>>& graph,
                                                 std::uint32_t                                  a,
                                                 std::uint32_t                                  b)
    {
      return std::ranges::binary_search(graph[a], b);
    }

    constexpr void process_am1_clique(const std::vector<std::size_t>& clique_entries)
    {
      const std::uint64_t k_minus_one {static_cast<std::uint64_t>(clique_entries.size() - 1U)};
      std::uint64_t       minimum     {std::numeric_limits<std::uint64_t>::max()};
      for (const std::size_t idx : clique_entries) {
        minimum = std::min(minimum, entries_[idx].weight);
      }
      raise_lower(k_minus_one * minimum);
      clause at_least_one;
      at_least_one.reserve(clique_entries.size() + 1U);
      for (const std::size_t idx : clique_entries) {
        entry& e {entries_[idx]};
        at_least_one.push_back(e.assumption);
        if (e.weight == minimum) {
          deactivate_entry(idx);
        }
        else {
          e.weight           -= minimum;
          strata_dirty_       = true;
        }
      }
      const literal relax {literal::positive(oracle_.new_var())};
      at_least_one.push_back(~relax);
      (void)oracle_.add_clause(at_least_one);
      (void)add_objective(relax, minimum);
      ++stats_.am1_constraints;
      stats_.am1_literals += clique_entries.size();
    }

    // As RC2, which runs `adapt_am1` at the start of each stratum: the vertices are the entries the stratum assumes,
    // and the hard clauses then include the heavier entries the gap has hardened, which may now exclude each other
    // (frb_wt-frb30-15-3: softs of weight 451 above the 450 of weight 1 are hard in effect; once hardened, the light
    // ones form 39 cliques). Cliques found again among the remaining weights stay sound: each transformation keeps the
    // cost of every assignment.
    constexpr void adapt_am1()
    {
      std::vector<std::size_t> vertices;
      for (const std::size_t idx : active_entries_) {
        if (!options_.stratification || entries_[idx].weight >= stratum_) {
          vertices.push_back(idx);
        }
      }
      if (vertices.size() < 2) {
        return;
      }
      std::vector<std::size_t> entry_to_vertex(entries_.size(), counter::no_node);
      for (std::size_t i {0}; i < vertices.size(); ++i) {
        entry_to_vertex[vertices[i]] = i;
      }
      std::vector<std::vector<std::uint32_t>> graph(vertices.size());
      std::vector<literal>                    implied;
      std::uint64_t                           budget_used {0};
      std::size_t                             built       {0};
      for (; built < vertices.size(); ++built) {
        if (options_.am1_budget != 0 && budget_used >= options_.am1_budget) {
          break;
        }
        const literal                assumption  {entries_[vertices[built]].assumption};
        const std::array<literal, 1> assumptions {assumption};
        if (!oracle_.propagate(assumptions, implied)) {
          continue;
        }
        budget_used += static_cast<std::uint64_t>(implied.size());
        for (const literal l : implied) {
          const literal       other {~l};
          const std::uint32_t idx   {entry_index(other)};
          if (idx == no_entry) {
            continue;
          }
          // `~a` cannot follow from `a` without a conflict, so no self-loop.
          const std::size_t vertex {entry_to_vertex[idx]};
          if (vertex == counter::no_node) {
            continue; // an entry outside the stratum, or inactive
          }
          graph[built].push_back(static_cast<std::uint32_t>(vertex));
          graph[vertex].push_back(static_cast<std::uint32_t>(built));
        }
      }
      vertices.resize(built);
      graph.resize(built);
      for (auto& neighbors : graph) {
        const auto kept {std::ranges::remove_if(neighbors,
                                                [built](const std::uint32_t n) {
                                                  return static_cast<std::size_t>(n) >= built;
                                                })};
        neighbors.erase(kept.begin(), kept.end());
        std::ranges::sort(neighbors);
        const auto duplicates {std::ranges::unique(neighbors)};
        neighbors.erase(duplicates.begin(), duplicates.end());
      }
      // Greedy cliques as RC2 (pysat's heapq): the remaining vertex of smallest remaining degree (ties: smaller literal)
      // seeds a clique grown with its neighbours by increasing degree. Low-degree vertices have few clique choices, so
      // serving them first leaves the dense part for later and covers more vertices (frb20-11-2: 28 cliques covering
      // all 220 softs, as RC2, instead of 42). A lazy heap keeps the seed search near-linear; vertices without
      // neighbours never seed a clique of two.
      struct seed_item
      {
        std::size_t   degree;
        std::uint32_t code;
        std::uint32_t vertex;
      };
      const auto lower = [](const seed_item& a,
                            const seed_item& b) {
                           return a.degree != b.degree ? a.degree > b.degree : a.code > b.code;
                         };
      std::vector<bool>        remaining(vertices.size(), true);
      std::vector<std::size_t> degree(vertices.size());
      std::vector<seed_item>   heap;
      for (std::size_t v {0}; v < vertices.size(); ++v) {
        degree[v] = graph[v].size();
        if (degree[v] != 0) {
          heap.push_back(seed_item {
            .degree = degree[v],
            .code   = entries_[vertices[v]].assumption.code,
            .vertex = static_cast<std::uint32_t>(v),
          });
        }
      }
      std::ranges::make_heap(heap, lower);
      while (!heap.empty()) {
        std::ranges::pop_heap(heap, lower);
        const seed_item top    {heap.back()};
        heap.pop_back();
        const std::size_t seed {top.vertex};
        if (!remaining[seed] || top.degree != degree[seed]) {
          continue; // stale: removed, or its degree fell since it was pushed
        }
        std::vector<std::uint32_t> candidates;
        for (const std::uint32_t n : graph[seed]) {
          if (remaining[n]) {
            candidates.push_back(n);
          }
        }
        std::ranges::sort(candidates, [&](const std::uint32_t a,
                                          const std::uint32_t b) {
                            if (degree[a] != degree[b]) {
                              return degree[a] < degree[b];
                            }
                            return entries_[vertices[a]].assumption.code < entries_[vertices[b]].assumption.code;
                          });
        std::vector<std::uint32_t> clique {static_cast<std::uint32_t>(seed)};
        for (const std::uint32_t candidate : candidates) {
          bool okay {true};
          for (const std::uint32_t in_clique : clique) {
            if (!adjacent(graph, candidate, in_clique)) {
              okay = false;
              break;
            }
          }
          if (okay) {
            clique.push_back(candidate);
          }
        }
        std::vector<std::size_t> clique_entries;
        clique_entries.reserve(clique.size());
        for (const std::uint32_t v : clique) {
          clique_entries.push_back(vertices[v]);
        }
        process_am1_clique(clique_entries);
        for (const std::uint32_t v : clique) {
          remaining[v] = false;
        }
        for (const std::uint32_t v : clique) {
          for (const std::uint32_t n : graph[v]) {
            if (remaining[n]) {
              --degree[n];
              if (degree[n] != 0) {
                heap.push_back(seed_item {
                  .degree = degree[n],
                  .code   = entries_[vertices[n]].assumption.code,
                  .vertex = n,
                });
                std::ranges::push_heap(heap, lower);
              }
            }
          }
        }
      }
      compact_entries();
      harden_gap();
    }

    [[nodiscard]] constexpr std::vector<literal> trim(std::vector<literal>  core,
                                                      std::uint64_t         start,
                                                      std::uint64_t         budget,
                                                      stop_flag             stop)
    {
      for (std::size_t round {0}; round < options_.trim; ++round) {
        const logical::sat::status result {call_solver(core, conflict_remaining(start, budget), stop)};
        if (result != logical::sat::status::unsatisfiable) {
          break;
        }
        const std::vector<literal> trimmed {oracle_.core()};
        if (trimmed.size() >= core.size()) {
          break;
        }
        core = trimmed;
      }
      return core;
    }

    // Deletion-based minimisation, as RC2's `minimize_core`: the probes of one core share `minimise_budget` conflicts.
    // Their search ticks are capped too, at the larger of `minimise_ticks` and the ticks of the call that found the
    // core: on huge plain formulas each probe is a full assignment with few conflicts, so a conflict budget alone lets
    // minimisation run unbounded (CircuitDebuggingProblems mrisc-debug: 1.6M softs, a core of 3443, 0.3 s a probe).
    [[nodiscard]] constexpr std::vector<literal> minimise(std::vector<literal>  core,
                                                          std::uint64_t         core_ticks,
                                                          std::uint64_t         start,
                                                          std::uint64_t         budget,
                                                          stop_flag             stop)
    {
      (void)stop;
      // Lightest first, as RC2: dropping a light literal keeps the core's minimum weight, so the bound it proves, high.
      std::ranges::sort(core, [this](const literal a,
                                     const literal b) {
                          const std::uint64_t wa {weight_of(a)};
                          const std::uint64_t wb {weight_of(b)};
                          return wa != wb ? wa < wb : a.code < b.code;
                        });
      const std::uint64_t tick_limit {std::max(options_.minimise_ticks, core_ticks)};
      const std::uint64_t conflicts  {oracle_.stats().conflicts};
      const std::uint64_t ticks      {oracle_.stats().search_ticks};
      std::size_t         i          {0};
      // The literals before `i` are necessary: each probe without one was satisfiable, so every subset of that probe
      // is too, and a later, smaller core still needs them. Unsatisfiable probes therefore keep the order and only drop
      // the literals outside the oracle's core.
      while (i < core.size()) {
        if (oracle_.stats().search_ticks - ticks >= tick_limit) {
          break;
        }
        // Below the budget: a decided probe stops before the conflict that would exhaust what it was given.
        const std::uint64_t  spent {oracle_.stats().conflicts - conflicts};
        std::vector<literal> probe {core};
        probe.erase(probe.begin() + static_cast<std::ptrdiff_t>(i));
        // Never zero: the SAT solver returns `unknown` at the conflict that exhausts its budget, so every decided
        // call before this probe left at least one conflict of the overall budget.
        const std::uint64_t        remaining {std::min(options_.minimise_budget - spent, conflict_remaining(start, budget))};
        const logical::sat::status result    {call_solver(probe, remaining, stop)};
        if (result == logical::sat::status::unsatisfiable) {
          std::vector<literal> in_core {oracle_.core()};
          std::ranges::sort(in_core);
          core.clear();
          for (const literal l : probe) {
            if (std::ranges::binary_search(in_core, l)) {
              core.push_back(l);
            }
          }
        }
        else {
          if (result != logical::sat::status::satisfiable) {
            break;
          }
          record_model(oracle_.model());
          ++i;
        }
      }
      return core;
    }

    constexpr void raise_lower(std::uint64_t amount)
    {
      lower_bound_ += amount;
    }

    constexpr void process_core(std::span<const literal> core,
                                std::uint64_t            start,
                                std::uint64_t            budget,
                                stop_flag                stop)
    {
      std::uint64_t minimum {std::numeric_limits<std::uint64_t>::max()};
      for (const literal l : core) {
        minimum = std::min(minimum, weight_of(l));
      }
      raise_lower(minimum);
      std::vector<literal>                                       relaxations;
      std::vector<std::tuple<literal, std::size_t, std::size_t>> advanced_sums;
      for (const literal l : core) {
        const std::uint32_t idx {entry_index_or_throw(l)};
        entry&              e   {entries_[idx]};
        if (e.weight == minimum) {
          deactivate_entry(idx);
        }
        else {
          e.weight     -= minimum;
          strata_dirty_ = true;
        }
        relaxations.push_back(~e.assumption);
        if (e.sum != entry::no_sum) {
          if (e.bound + 1 < counters_[e.sum].inputs.size()) {
            advanced_sums.emplace_back(~threshold(e.sum, e.bound + 1), e.sum, e.bound + 1);
          }
        }
      }
      for (const auto& [assumption, sum, bound] : advanced_sums) {
        (void)add_objective(assumption, minimum, sum, bound);
      }
      if (relaxations.size() == 1) {
        (void)oracle_.add_clause(std::span<const literal> {&relaxations.front(), 1});
        harden_gap();
        return;
      }
      const std::size_t sum     {counters_.size()};
      counter           fresh   {
        .inputs       = std::move(relaxations),
        .nodes        =         {},
        .thresholds   =         {},
        .root         = counter::no_node,
        .bound        = 0,
        .always_false = literal::positive(oracle_.new_var()),
      };
      fresh.thresholds.resize(fresh.inputs.size() + 1);
      fresh.thresholds.back() = fresh.always_false;
      build_totalizer(fresh);
      (void)oracle_.add_clause({~fresh.always_false});
      counters_.push_back(std::move(fresh));
      extend_sum(sum, 2);
      const literal assumption {~threshold(sum, 1)};
      counters_[sum].live_entry = add_objective(assumption, minimum, sum, 1);
      if (options_.exhaustion) {
        exhaust(sum, minimum, start, budget, stop);
      }
      harden_gap();
      compact_entries();
    }

    constexpr void exhaust(std::size_t   sum,
                           std::uint64_t weight,
                           std::uint64_t start,
                           std::uint64_t budget,
                           stop_flag     stop)
    {
      std::size_t bound {0};
      for (;;) {
        if (interrupted(start, budget, stop)) {
          return;
        }
        const literal              assumption {~threshold(sum, bound)};
        const logical::sat::status result     {
          bound == 0 ? logical::sat::status::unsatisfiable
                     : call_solver(std::span<const literal> {&assumption, 1},
                                   conflict_remaining(start, budget),
                                   stop)};
        if (result == logical::sat::status::satisfiable) {
          record_model(oracle_.model());
          activate_only(assumption, weight, sum, bound);
          return;
        }
        // `unknown` ends the budget. An empty core refutes the hard clauses themselves: every further bound would be
        // refuted too (and past the counter's size there is no threshold left), so the main loop reports it.
        if (result == logical::sat::status::unknown || (bound != 0 && oracle_.core().empty())) {
          return;
        }
        raise_lower(weight * static_cast<std::uint64_t>(bound != 0));
        stats_.exhaustion_steps += static_cast<std::size_t>(bound != 0);
        ++bound;
        extend_sum(sum, bound + 1);
        activate_only(~threshold(sum, bound), weight, sum, bound);
        harden_gap();
      }
    }

    constexpr void activate_only(literal       assumption,
                                 std::uint64_t weight,
                                 std::size_t   sum,
                                 std::size_t   bound)
    {
      counter& c {counters_[sum]};
      if (c.live_entry != counter::no_node) {
        deactivate_entry(c.live_entry);
      }
      c.live_entry = add_objective(assumption, weight, sum, bound);
      compact_entries();
    }

    constexpr void build_totalizer(counter& sum)
    {
      sum.nodes.clear();
      sum.nodes.reserve(sum.inputs.size() * 2U);
      std::vector<std::size_t> frontier;
      frontier.reserve(sum.inputs.size());
      for (const literal input : sum.inputs) {
        counter::totalizer_node leaf {
          .left    = counter::no_node,
          .right   = counter::no_node,
          .leaves  = 1,
          .leaf    = true,
          .value   = input,
          .outputs = {input},
        };
        sum.nodes.push_back(std::move(leaf));
        frontier.push_back(sum.nodes.size() - 1);
      }
      while (frontier.size() > 1) {
        std::vector<std::size_t> next;
        next.reserve((frontier.size() + 1U) / 2U);
        for (std::size_t i {0}; i < frontier.size(); i += 2U) {
          if (i + 1U == frontier.size()) {
            next.push_back(frontier[i]);
            continue;
          }
          const std::size_t       left   {frontier[i]};
          const std::size_t       right  {frontier[i + 1U]};
          counter::totalizer_node parent {
            .left    = left,
            .right   = right,
            .leaves  = sum.nodes[left].leaves + sum.nodes[right].leaves,
            .leaf    = false,
            .value   = {},
            .outputs = {},
          };
          sum.nodes.push_back(std::move(parent));
          next.push_back(sum.nodes.size() - 1U);
        }
        frontier = std::move(next);
      }
      sum.root = frontier.front();
    }

    constexpr void extend_sum(std::size_t index,
                              std::size_t needed)
    {
      counter&          sum {counters_[index]};
      const std::size_t n   {sum.inputs.size()};
      needed = std::min(needed, n);
      if (needed <= sum.bound) {
        return;
      }
      struct frame
      {
        std::size_t  node;
        std::size_t  target;
        std::uint8_t phase;
      };
      std::vector<frame> stack;
      stack.push_back(frame {.node = sum.root, .target = needed, .phase = 0});
      while (!stack.empty()) {
        frame&                      f      {stack.back()};
        counter::totalizer_node&    node   {sum.nodes[f.node]};
        const std::size_t           target {std::min<std::size_t>(f.target, node.leaves)};
        if (node.outputs.size() >= target) {
          stack.pop_back();
          continue;
        }
        if (f.phase == 0) {
          f.phase = 1;
          stack.push_back(frame {
            .node   = node.left,
            .target = target,
            .phase  = 0,
          });
          continue;
        }
        if (f.phase == 1) {
          f.phase = 2;
          stack.push_back(frame {
            .node   = node.right,
            .target = target,
            .phase  = 0,
          });
          continue;
        }
        const std::vector<literal>& left  {sum.nodes[node.left].outputs};
        const std::vector<literal>& right {sum.nodes[node.right].outputs};
        for (std::size_t s {node.outputs.size() + 1U}; s <= target; ++s) {
          const literal out {literal::positive(oracle_.new_var())};
          for (std::size_t i {0}; i <= s; ++i) {
            if (i == 0) {
              if (s <= right.size()) {
                add_clause(~right[s - 1U], out);
              }
            }
            else if (i == s) {
              if (i <= left.size()) {
                add_clause(~left[i - 1U], out);
              }
            }
            else if (i <= left.size() && (s - i) <= right.size()) {
              add_clause(~left[i - 1U], ~right[s - i - 1U], out);
            }
          }
          if (!node.outputs.empty()) {
            add_clause(~out, node.outputs.back());
          }
          node.outputs.push_back(out);
        }
        stack.pop_back();
      }
      for (std::size_t b {sum.bound}; b < needed; ++b) {
        sum.thresholds[b] = sum.nodes[sum.root].outputs[b];
      }
      sum.bound = needed;
    }

    constexpr literal threshold(std::size_t index,
                                std::size_t bound)
    {
      const std::size_t needed {std::min(bound + 1U, counters_[index].inputs.size())};
      extend_sum(index, needed);
      return counters_[index].thresholds[bound];
    }

    constexpr void add_clause(literal a,
                              literal b)
    {
      const std::array<literal, 2> c {a, b};
      (void)oracle_.add_clause(c);
    }

    constexpr void add_clause(literal a,
                              literal b,
                              literal c)
    {
      const std::array<literal, 3> literals {a, b, c};
      (void)oracle_.add_clause(literals);
    }

    [[nodiscard]] constexpr std::uint64_t weight_of(literal assumption) const
    {
      return entries_[entry_index_or_throw(assumption)].weight;
    }

    [[nodiscard]] constexpr std::uint32_t entry_index(literal assumption) const
    {
      if (assumption.code >= assumption_index_.size()) {
        return no_entry;
      }
      return assumption_index_[assumption.code];
    }

    [[nodiscard]] constexpr std::uint32_t entry_index_or_throw(literal assumption) const
    {
      return assumption_index_[assumption.code];
    }

    constexpr void index_entry(std::size_t index)
    {
      const literal assumption {entries_[index].assumption};
      if (assumption.code >= assumption_index_.size()) {
        assumption_index_.resize(assumption.code + 1U, no_entry);
      }
      assumption_index_[assumption.code] = static_cast<std::uint32_t>(index);
    }

    constexpr void deactivate_entry(std::size_t index)
    {
      entry& e {entries_[index]};
      e.active                             = false;
      assumption_index_[e.assumption.code] = no_entry;
      if (e.sum != entry::no_sum && counters_[e.sum].live_entry == index) {
        counters_[e.sum].live_entry = counter::no_node;
      }
      const std::size_t pos      {active_pos_[index]};
      const std::size_t last_idx {active_entries_.back()};
      active_entries_[pos]       = last_idx;
      active_pos_[last_idx]      = pos;
      active_entries_.pop_back();
      active_pos_[index]  = counter::no_node;
      strata_dirty_       = true;
      ++inactive_entries_;
    }

    constexpr void compact_entries()
    {
      if (active_entries_.size() * 2U >= entries_.size()) {
        return;
      }
      std::vector<entry> compact;
      compact.reserve(active_entries_.size());
      std::vector<std::size_t> old_to_new(entries_.size(), counter::no_node);
      for (std::size_t old {0}; old < entries_.size(); ++old) {
        if (!entries_[old].active) {
          continue;
        }
        old_to_new[old] = compact.size();
        compact.push_back(entries_[old]);
      }
      entries_ = std::move(compact);
      active_entries_.resize(entries_.size());
      active_pos_.resize(entries_.size());
      assumption_index_.clear();
      for (std::size_t i {0}; i < entries_.size(); ++i) {
        active_entries_[i] = i;
        active_pos_[i]     = i;
        index_entry(i);
      }
      for (counter& c : counters_) {
        if (c.live_entry != counter::no_node) {
          c.live_entry = old_to_new[c.live_entry];
        }
      }
      inactive_entries_   = 0;
      strata_dirty_       = true;
    }

    maxsat_options                                                                        options_;
    solver                                                                                oracle_;
    wcnf                                                                                  original_;
    std::vector<std::pair<std::vector<std::pair<std::uint64_t, literal>>, std::uint64_t>> hard_pb_; //!< `add_hard_pb` constraints.
    std::vector<entry>                                                                    entries_;
    std::vector<std::size_t>                                                              active_entries_;
    std::vector<std::size_t>                                                              active_pos_;
    std::size_t                                                                           inactive_entries_ {0};
    std::vector<std::uint32_t>                                                            assumption_index_;
    std::vector<counter>                                                                  counters_;
    std::uint64_t                                                                         last_harden_gap_    {std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t                                                                         heaviest_added_     {0};
    std::uint64_t                                                                         last_call_ticks_    {0};
    bool                                                                                  strata_dirty_       {true};
    std::vector<std::uint64_t>                                                            strata_weights_;
    std::vector<std::uint64_t>                                                            strata_weight_sums_;
    std::vector<std::size_t>                                                              strata_weight_counts_;
    std::vector<std::uint64_t>                                                            strata_smaller_sum_;
    std::vector<std::size_t>                                                              strata_smaller_count_;
    maxsat_statistics                                                                     stats_;
    bool                                                                                  started_     {false};
    bool                                                                                  has_model_   {false};
    maxsat_status                                                                         answer_      {maxsat_status::unknown};
    std::uint64_t                                                                         lower_bound_ {0};
    std::uint64_t                                                                         upper_bound_ {std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t                                                                         stratum_     {0};
    std::vector<bool>                                                                     best_model_;
    std::vector<bool>                                                                     model_;
  };

  namespace detail {

    [[nodiscard]] constexpr std::string maxsat_message(std::string_view what,
                                                       std::size_t      line)
    {
      std::string message {"logical::sat::parse_wcnf: "};
      message += what;
      message += " (line ";
      append_integer(message, static_cast<std::int64_t>(line));
      message += ')';
      return message;
    }

    constexpr void append_unsigned(std::string&  out,
                                   std::uint64_t value)
    {
      std::array<char, 20> digits {};
      std::size_t          count  {0};
      while (value != 0) {
        digits[count] = static_cast<char>('0' + static_cast<int>(value % 10U));
        ++count;
        value /= 10U;
      }
      while (count != 0) {
        --count;
        out += digits[count];
      }
    }

    [[nodiscard]] constexpr std::uint64_t parse_weight(std::string_view token,
                                                       std::size_t      line)
    {
      std::uint64_t value {0};
      for (const char c : token) {
        if (c < '0' || c > '9') {
          throw std::invalid_argument(maxsat_message("expected an unsigned weight", line));
        }
        const std::uint64_t digit {static_cast<std::uint64_t>(c - '0')};
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10U) {
          throw std::invalid_argument(maxsat_message("weight out of range", line));
        }
        value = (value * 10U) + digit;
      }
      if (value == 0) {
        throw std::invalid_argument(maxsat_message("soft weight must be positive", line));
      }
      return value;
    }
  } // namespace detail

  /*!
   * \brief Reads a MaxSAT Evaluation WCNF.
   *
   *        Current files contain `h` hard clauses and `<weight>` soft clauses, each terminated by zero.
   *        The legacy `p wcnf <variables> <clauses> <top>` header is also accepted; a legacy weight of `top` is hard.
   * \param text The WCNF text.
   * \return The parsed formula.
   * \throws std::invalid_argument On malformed clauses, weights, headers, variable numbers or terminators.
   */
  [[nodiscard]] constexpr wcnf parse_wcnf(std::string_view text)
  {
    constexpr std::int64_t count_limit      {0x7FFFFFFFFFFFLL};
    wcnf                   formula;
    bool                   old_format       {false};
    bool                   header_seen      {false};
    std::int64_t           declared_vars    {0};
    std::int64_t           declared_clauses {0};
    std::uint64_t          top              {0};
    std::size_t            clauses_seen     {0};
    std::size_t            line_number      {0};
    std::size_t            pos              {0};
    while (pos < text.size()) {
      std::size_t end {text.find('\n', pos)};
      if (end == std::string_view::npos) {
        end = text.size();
      }
      const std::string_view line {text.substr(pos, end - pos)};
      pos = end == text.size() ? end : end + 1;
      ++line_number;
      const std::vector<std::string_view> words {detail::tokens(line)};
      if (words.empty()) {
        continue;
      }
      if (words[0][0] == 'c') {
        if (words.size() == 3 && words[1] == "variables" && !header_seen && clauses_seen == 0) {
          const std::int64_t variables {detail::parse_integer(words[2], max_variables, line_number)};
          if (variables < 0) {
            throw std::invalid_argument(detail::maxsat_message("negative variable count", line_number));
          }
          formula = wcnf {static_cast<std::uint32_t>(variables)};
        }
        continue;
      }
      if (words[0][0] == '%') {
        break;
      }
      if (words[0] == "p") {
        if (header_seen || clauses_seen != 0) {
          throw std::invalid_argument(detail::maxsat_message("repeated or misplaced p wcnf header", line_number));
        }
        if (words.size() != 5 || words[1] != "wcnf") {
          throw std::invalid_argument(detail::maxsat_message("malformed header, expected 'p wcnf <variables> <clauses> <top>'", line_number));
        }
        declared_vars    = detail::parse_integer(words[2], max_variables, line_number);
        declared_clauses = detail::parse_integer(words[3], count_limit, line_number);
        const std::int64_t parsed_top {detail::parse_integer(words[4], count_limit, line_number)};
        if (declared_vars < 0 || declared_clauses < 0 || parsed_top <= 0) {
          throw std::invalid_argument(detail::maxsat_message("invalid count or top in header", line_number));
        }
        formula     = wcnf {static_cast<std::uint32_t>(declared_vars)};
        top         = static_cast<std::uint64_t>(parsed_top);
        old_format  = true;
        header_seen = true;
        continue;
      }
      if (words.size() < 2 || words.back() != "0") {
        throw std::invalid_argument(detail::maxsat_message("clause not terminated by 0", line_number));
      }
      bool                hard          {words[0] == "h"};
      const std::size_t   literal_start {1};
      std::uint64_t       weight        {0};
      if (!hard) {
        weight = detail::parse_weight(words[0], line_number);
        if (old_format && weight >= top) {
          hard = true;
        }
      }
      clause lits;
      for (std::size_t i {literal_start}; i + 1 < words.size(); ++i) {
        const std::int64_t value {detail::parse_integer(words[i], max_variables, line_number)};
        if (value == 0) {
          throw std::invalid_argument(detail::maxsat_message("0 before the end of a clause", line_number));
        }
        if (old_format && (value > declared_vars || -value > declared_vars)) {
          throw std::invalid_argument(detail::maxsat_message("literal names a variable above the header's count", line_number));
        }
        lits.push_back(literal::from_dimacs(value));
      }
      if (hard) {
        formula.add_hard(lits);
      }
      else {
        formula.add_soft(lits, weight);
      }
      ++clauses_seen;
    }
    if (old_format && std::cmp_not_equal(clauses_seen, declared_clauses)) {
      throw std::invalid_argument(detail::maxsat_message("clause count differs from the header's", line_number));
    }
    return formula;
  }

  /*!
   * \brief Writes current MaxSAT Evaluation WCNF (`h` hard clauses, decimal soft weights).
   * \param formula The formula.
   * \return A text whose variables are `1 … num_vars()` and whose clauses round-trip through `parse_wcnf`.
   */
  [[nodiscard]] constexpr std::string to_wcnf(const wcnf& formula)
  {
    std::string out {"c variables "};
    detail::append_integer(out, static_cast<std::int64_t>(formula.num_vars()));
    out += '\n';
    for (const clause& c : formula.hard()) {
      out += "h";
      for (const literal l : c) {
        out += ' ';
        detail::append_integer(out, l.to_dimacs());
      }
      out += " 0\n";
    }
    for (const soft_clause& c : formula.soft()) {
      detail::append_unsigned(out, c.weight);
      for (const literal l : c.literals) {
        out += ' ';
        detail::append_integer(out, l.to_dimacs());
      }
      out += " 0\n";
    }
    return out;
  }
} // namespace logical::sat

#endif // LOGICAL_SAT_MAXSAT_HPP

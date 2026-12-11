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
    bool           stratification  {true}; //!< Boolean-lexicographic, diversity-based weight strata.
    bool           exhaustion      {true}; //!< Exhaust a newly extracted core before returning to the main loop.
    std::size_t    trim            {5};    //!< Core-trimming rounds before minimisation (`0` disables trimming).
    bool           minimisation    {true}; //!< Deletion-based core minimisation, at 1000 conflicts per probe.
    std::uint64_t  minimise_budget {1000}; //!< Conflict budget of each minimisation probe.
    solver_options sat             {};     //!< Options of the underlying SAT solver.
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
          if (oracle_.core().empty()) {
            answer_ = maxsat_status::unsatisfiable;
            model_.clear();
            best_model_.clear();
            return answer_;
          }
          std::vector<literal> core          {oracle_.core()};
          if (options_.trim > 0 && core.size() > 1) {
            core = trim(core, conflict_start, max_conflicts, stop);
          }
          std::ranges::sort(core);
          const auto core_duplicates         {std::ranges::unique(core)};
          core.erase(core_duplicates.begin(), core_duplicates.end());
          const std::size_t    original_size {core.size()};
          if (options_.minimisation && core.size() > 1) {
            core = minimise(core, conflict_start, max_conflicts, stop);
          }
          std::ranges::sort(core);
          const auto duplicates {std::ranges::unique(core)};
          core.erase(duplicates.begin(), duplicates.end());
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
          harden_gap();
          if (lower_bound_ == upper_bound_) {
            model_  = best_model_;
            answer_ = maxsat_status::optimal;
          }
          advance_stratum();
        }
        else {
          return finish_interrupted();
        }
      }
      return answer_;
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
        add_objective(assumption, c.weight);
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
    }

    [[nodiscard]] constexpr cnf hard_formula() const
    {
      cnf formula {original_.num_vars()};
      for (const clause& c : original_.hard()) {
        formula.add_clause(c);
      }
      return formula;
    }

    constexpr void add_objective(literal       assumption,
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
        e.weight     += weight;
        strata_dirty_ = true;
        return;
      }
      entries_.push_back(entry {
        .assumption = assumption,
        .weight     = weight,
        .active     = true,
        .sum        = sum,
        .bound      = bound,
      });
      index_entry(entries_.size() - 1);
      strata_dirty_ = true;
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
      const logical::sat::status result {oracle_.solve(assumptions, budget, stop)};
      stats_.sat_conflicts += oracle_.stats().conflicts - before;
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
      std::vector<literal> assumptions;
      for (const entry& e : entries_) {
        if (e.active && (!options_.stratification || e.weight >= stratum_)) {
          assumptions.push_back(e.assumption);
        }
      }
      return assumptions;
    }

    constexpr void advance_stratum()
    {
      refresh_strata();
      std::size_t                      start   {0};
      while (start < strata_weights_.size() && strata_weights_[start] >= stratum_) {
        ++start;
      }
      const std::uint64_t next {choose_stratum(start)};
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
      for (const entry& e : entries_) {
        if (e.active) {
          weights.push_back(e.weight);
        }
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
      for (std::size_t i {0}; i < entries_.size(); ++i) {
        entry& e {entries_[i]};
        if (e.active && e.weight > gap) {
          (void)oracle_.add_clause(std::span<const literal> {&e.assumption, 1});
          deactivate_entry(i);
          ++stats_.hardened;
        }
      }
    }

    [[nodiscard]] constexpr std::vector<literal> trim(std::vector<literal>  core,
                                                      std::uint64_t         start,
                                                      std::uint64_t         budget,
                                                      stop_flag             stop)
    {
      for (std::size_t round {0}; round < options_.trim; ++round) {
        const logical::sat::status result {call_solver(core, conflict_remaining(start, budget), stop)};
        if (result == logical::sat::status::unsatisfiable) {
          const std::vector<literal> trimmed {oracle_.core()};
          if (trimmed.size() >= core.size()) {
            break;
          }
          core = trimmed;
        }
        else {
          break;
        }
      }
      return core;
    }

    [[nodiscard]] constexpr std::vector<literal> minimise(std::vector<literal>  core,
                                                          std::uint64_t         start,
                                                          std::uint64_t         budget,
                                                          stop_flag             stop)
    {
      (void)stop;
      std::size_t i {0};
      while (i < core.size()) {
        std::vector<literal> probe           {core};
        probe.erase(probe.begin() + static_cast<std::ptrdiff_t>(i));
        const std::uint64_t        remaining {std::min(options_.minimise_budget, conflict_remaining(start, budget))};
        if (remaining == 0) {
          break;
        }
        const logical::sat::status result {call_solver(probe, remaining, stop)};
        if (result == logical::sat::status::unsatisfiable) {
          core = oracle_.core();
        }
        else if (result == logical::sat::status::satisfiable) {
          record_model(oracle_.model());
          ++i;
        }
        else {
          break;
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
        add_objective(assumption, minimum, sum, bound);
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
      add_objective(assumption, minimum, sum, 1);
      if (options_.exhaustion) {
        exhaust(sum, minimum, start, budget, stop);
      }
      harden_gap();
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
        if (result == logical::sat::status::unknown) {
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
      for (std::size_t i {0}; i < entries_.size(); ++i) {
        const entry& e {entries_[i]};
        if (e.sum == sum) {
          deactivate_entry(i);
        }
      }
      add_objective(assumption, weight, sum, bound);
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
      strata_dirty_                        = true;
    }

    maxsat_options             options_;
    solver                     oracle_;
    wcnf                       original_;
    std::vector<entry>         entries_;
    std::vector<std::uint32_t> assumption_index_;
    std::vector<counter>       counters_;
    bool                       strata_dirty_ {true};
    std::vector<std::uint64_t> strata_weights_;
    std::vector<std::uint64_t> strata_weight_sums_;
    std::vector<std::size_t>   strata_weight_counts_;
    std::vector<std::uint64_t> strata_smaller_sum_;
    std::vector<std::size_t>   strata_smaller_count_;
    maxsat_statistics          stats_;
    bool                       started_     {false};
    bool                       has_model_   {false};
    maxsat_status              answer_      {maxsat_status::unknown};
    std::uint64_t              lower_bound_ {0};
    std::uint64_t              upper_bound_ {std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t              stratum_     {0};
    std::vector<bool>          best_model_;
    std::vector<bool>          model_;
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

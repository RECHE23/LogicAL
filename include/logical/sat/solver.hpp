/*!
 * \file solver.hpp
 * \brief A conflict-driven clause-learning (CDCL) SAT solver in the line of MiniSat and Glucose, usable during
 *        compilation as at run time.
 *
 *        Its one key idea: every structure a modern CDCL solver needs — two watched literals per clause, a clause
 *        arena, an activity heap, the trail — is built on `std::vector` alone, so the same solver decides a formula in
 *        a `static_assert` and in a program. The search is the classical one: unit propagation with blocking literals,
 *        1-UIP conflict analysis with recursive clause minimisation, EVSIDS branching with phase saving, Glucose-style
 *        (LBD moving-average) or Luby restarts, and periodic reduction of the learnt clauses by literal block distance.
 *        Assumptions, incremental clause addition, a conflict budget, the failed-assumption core and a DRAT proof make
 *        it a building block for the layers above.
 */
#ifndef LOGICAL_SAT_SOLVER_HPP
#define LOGICAL_SAT_SOLVER_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "cnf.hpp"
#include "literal.hpp"
#include "proof.hpp"

namespace logical::sat {

  //! \brief The answer of a `solve` call.
  enum class status : std::uint8_t
  {
    satisfiable,   //!< A model exists; `solver::model()` holds one.
    unsatisfiable, //!< No model exists (under the assumptions, if any; `solver::core()` then names the culprits).
    unknown,       //!< The conflict budget ran out before an answer.
  };

  //! \brief When the search abandons its current decisions to start again from the root.
  enum class restart_policy : std::uint8_t
  {
    glucose, //!< When recent learnt clauses' LBD runs above its long-run average (with Glucose's restart blocking).
    luby,    //!< After a number of conflicts following the Luby sequence 1 1 2 1 1 2 4 …, times `luby_unit`.
  };

  //! \brief The tunable parameters of a solver. The defaults suit both random and structured formulas.
  struct solver_options
  {
    restart_policy restarts         {restart_policy::glucose}; //!< The restart strategy.
    std::uint32_t  luby_unit        {100};                     //!< Conflicts per Luby unit (Luby restarts only).
    double         variable_decay   {0.95};                    //!< EVSIDS decay of variable activities, in `[0.5, 1)`.
    double         clause_decay     {0.999};                   //!< Decay of learnt-clause activities, in `[0.5, 1)`.
    std::uint32_t  first_reduce     {2000};                    //!< Conflicts before the first reduction of learnt clauses.
    std::uint32_t  reduce_increment {300};                     //!< Growth of the interval between two reductions.
    std::uint64_t  blocking_after   {10000};                   //!< Conflicts before Glucose's restart blocking engages.
    bool           record_proof     {false};                   //!< Whether to record a DRAT proof (`solver::proof()`).
  };

  //! \brief Counters of a solver's work since its construction.
  struct statistics
  {
    std::uint64_t solves             {0}; //!< Calls to `solve`.
    std::uint64_t decisions          {0}; //!< Branching decisions (assumptions included).
    std::uint64_t propagations       {0}; //!< Literals propagated.
    std::uint64_t conflicts          {0}; //!< Conflicts met.
    std::uint64_t restarts           {0}; //!< Restarts.
    std::uint64_t blocked_restarts   {0}; //!< Restarts postponed by Glucose's blocking (a deep trail).
    std::uint64_t reductions         {0}; //!< Reductions of the learnt-clause database.
    std::uint64_t learnt_literals    {0}; //!< Literals in learnt clauses, after minimisation.
    std::uint64_t minimised_literals {0}; //!< Literals removed from learnt clauses by minimisation.
  };

  //! \brief The conflict budget meaning "no limit".
  inline constexpr std::uint64_t unlimited {~std::uint64_t {0}};

  namespace detail {

    //! \brief The `index`-th term (from 0) of the Luby sequence 1 1 2 1 1 2 4 1 1 2 1 1 2 4 8 …
    [[nodiscard]] constexpr std::uint64_t luby(std::uint64_t index) noexcept
    {
      // With i = index + 1 and 2^(k-1) <= i < 2^k: the term is 2^(k-1) when i = 2^k - 1, else that of
      // i - 2^(k-1) + 1, an earlier copy of the sequence.
      if (index == ~std::uint64_t {0}) {
        return 1; // the 2^64-th term: i = 2^64 maps to the first term of a copy
      }
      std::uint64_t i {index + 1};
      while (true) {
        const auto          width {static_cast<std::uint32_t>(std::bit_width(i))};
        const std::uint64_t half  {std::uint64_t {1} << (width - 1U)};
        if (i == (2 * half) - 1) {
          return half;
        }
        i -= half - 1;
      }
    }

    /*!
     * \brief The offset of a clause of `words` words appended to a clause arena of `used` words: clause offsets are
     *        32-bit, with `2^32 - 1` kept as the "no clause" sentinel.
     * \param used  The words already in the arena.
     * \param words The words of the new clause (header included).
     * \return `used`, as an offset.
     * \throws std::length_error If the arena would reach `2^32 - 1` words.
     */
    [[nodiscard]] constexpr std::uint32_t arena_offset(std::size_t used,
                                                       std::size_t words)
    {
      constexpr std::size_t limit {~std::uint32_t {0}};
      if (used >= limit || words >= limit - used) {
        throw std::length_error("logical::sat::solver: clause arena full");
      }
      return static_cast<std::uint32_t>(used);
    }
  } // namespace detail

  /*!
   * \brief A CDCL SAT solver.
   *
   *        Clauses are added with `add_clause` (or from a `cnf`), then `solve` decides the conjunction, optionally
   *        under assumptions (literals forced true for that call only) and a conflict budget. Clauses may be added
   *        between calls; learnt clauses are kept, so a sequence of related calls is cheaper than separate solvers.
   *        Variables are created by `new_var` or, implicitly, by a clause or an assumption that mentions them.
   *
   *        Every member is `constexpr`; a solver copies as a value.
   */
  class solver
  {
  public:

    //! \brief An empty solver with default options.
    constexpr solver() = default;

    /*!
     * \brief An empty solver.
     * \param options The parameters of the search.
     * \throws std::invalid_argument If a decay lies outside `[0.5, 1)` or `luby_unit` is zero.
     */
    constexpr explicit solver(const solver_options& options) : options_ {options}
    {
      if (!valid_decay(options.variable_decay) || !valid_decay(options.clause_decay)) {
        throw std::invalid_argument("logical::sat::solver: decays must lie in [0.5, 1)");
      }
      if (options.luby_unit == 0) {
        throw std::invalid_argument("logical::sat::solver: luby_unit must be positive");
      }
      next_reduce_ = options.first_reduce;
    }

    /*!
     * \brief A solver holding the clauses of `formula`.
     * \param formula The formula.
     * \param options The parameters of the search.
     * \throws std::invalid_argument As the options constructor.
     */
    constexpr explicit solver(const cnf&            formula,
                              const solver_options& options = {}) : solver {options}
    {
      add_cnf(formula);
    }

    //! \brief The number of variables.
    [[nodiscard]] constexpr std::uint32_t num_vars() const noexcept
    {
      return static_cast<std::uint32_t>(level_.size());
    }

    //! \brief The number of problem clauses held (not counting those satisfied at the root and removed).
    [[nodiscard]] constexpr std::size_t num_clauses() const noexcept
    {
      return clauses_.size();
    }

    //! \brief The number of learnt clauses currently held.
    [[nodiscard]] constexpr std::size_t num_learnts() const noexcept
    {
      return learnts_.size();
    }

    //! \brief Whether the clauses added so far may still be satisfiable (false once a root conflict was found).
    [[nodiscard]] constexpr bool okay() const noexcept
    {
      return ok_;
    }

    //! \brief The options in force.
    [[nodiscard]] constexpr const solver_options& options() const noexcept
    {
      return options_;
    }

    //! \brief The work counters.
    [[nodiscard]] constexpr const statistics& stats() const noexcept
    {
      return stats_;
    }

    /*!
     * \brief Adds a fresh variable.
     * \return Its index.
     * \throws std::length_error If the solver already holds `max_variables` variables.
     */
    constexpr std::uint32_t new_var()
    {
      const std::uint32_t v {num_vars()};
      reserve_var(v);
      return v;
    }

    /*!
     * \brief Adds a clause (at the root, between `solve` calls).
     *
     *        The clause is simplified first: duplicate literals merged, literals false at the root dropped; a
     *        tautology or a clause already satisfied at the root is not stored.
     * \param literals The clause; its variables are created if needed.
     * \return `false` if the solver is now known unsatisfiable (`okay()` is false), `true` otherwise.
     * \throws std::length_error If a literal's variable is not below `max_variables`.
     */
    constexpr bool add_clause(std::span<const literal> literals)
    {
      for (const literal l : literals) {
        reserve_var(l.var());
      }
      if (!ok_) {
        return false;
      }
      clause c              {literals.begin(), literals.end()};
      std::ranges::sort(c);
      const auto duplicates {std::ranges::unique(c)};
      c.erase(duplicates.begin(), duplicates.end());
      std::size_t kept      {0};
      for (std::size_t k {0}; k < c.size(); ++k) {
        const literal l {c[k]};
        if (values_[l.code] > 0 || (k + 1 < c.size() && c[k + 1] == ~l)) {
          return true; // satisfied at the root, or a tautology
        }
        if (values_[l.code] == 0) {
          c[kept] = l;
          ++kept;
        }
      }
      const bool shortened {kept < c.size()};
      c.resize(kept);
      if (c.empty()) {
        ok_ = false;
        log_addition(c);
        return false;
      }
      if (shortened) {
        log_addition(c); // follows from the clause given and the root literals
      }
      if (c.size() == 1) {
        assign(c[0], no_clause);
        if (propagate() != no_clause) {
          ok_ = false;
          log_addition({});
          return false;
        }
        return true;
      }
      const std::uint32_t ref {allocate(c, false, 0)};
      clauses_.push_back(ref);
      attach(ref);
      return true;
    }

    /*!
     * \brief Adds a clause; as the `std::span` overload.
     * \param literals The clause.
     * \return `false` if the solver is now known unsatisfiable.
     * \throws std::length_error As the `std::span` overload.
     */
    constexpr bool add_clause(std::initializer_list<literal> literals)
    {
      return add_clause(std::span<const literal> {literals.begin(), literals.size()});
    }

    /*!
     * \brief Adds every clause of `formula` and creates its variables.
     * \param formula The formula.
     * \return `false` if the solver is now known unsatisfiable.
     */
    constexpr bool add_cnf(const cnf& formula)
    {
      if (formula.num_vars() > 0) {
        reserve_var(formula.num_vars() - 1);
      }
      for (const clause& c : formula.clauses()) {
        add_clause(c);
      }
      return ok_;
    }

    /*!
     * \brief Decides the clauses added so far, under `assumptions`.
     *
     *        On `satisfiable`, `model()` holds a model that makes every assumption true. On `unsatisfiable`, `core()`
     *        holds a subset of the assumptions that, with the clauses, is already unsatisfiable (empty when the
     *        clauses alone are). On `unknown`, the budget ran out: the call stopped after its `max_conflicts`-th
     *        conflict (at least one); what was learnt is kept for the next call.
     * \param assumptions   Literals forced true for this call only; their variables are created if needed.
     * \param max_conflicts The conflict budget of this call, or `unlimited`.
     * \return The answer.
     * \throws std::length_error If an assumption's variable is not below `max_variables`.
     */
    constexpr status solve(std::span<const literal> assumptions,
                           std::uint64_t            max_conflicts = unlimited)
    {
      ++stats_.solves;
      model_.clear();
      core_.clear();
      for (const literal l : assumptions) {
        reserve_var(l.var());
      }
      assumptions_.assign(assumptions.begin(), assumptions.end());
      budget_end_ = (max_conflicts == unlimited || unlimited - stats_.conflicts <= max_conflicts)
                    ? unlimited
                    : stats_.conflicts + max_conflicts;
      status answer {status::unsatisfiable};
      if (ok_) {
        answer = search();
        while (answer == status::unknown && stats_.conflicts < budget_end_) {
          answer = search();
        }
      }
      if (answer == status::satisfiable) {
        model_.resize(num_vars());
        for (std::uint32_t v {0}; v < num_vars(); ++v) {
          model_[v] = values_[literal::positive(v).code] > 0;
        }
      }
      cancel_until(0);
      return answer;
    }

    /*!
     * \brief Decides the clauses added so far, under `assumptions`; as the `std::span` overload.
     * \param assumptions   Literals forced true for this call only.
     * \param max_conflicts The conflict budget, or `unlimited`.
     * \return The answer.
     */
    constexpr status solve(std::initializer_list<literal> assumptions,
                           std::uint64_t                  max_conflicts = unlimited)
    {
      return solve(std::span<const literal> {assumptions.begin(), assumptions.size()}, max_conflicts);
    }

    //! \brief Decides the clauses added so far, without assumptions or budget. \return The answer.
    constexpr status solve()
    {
      return solve(std::span<const literal> {}, unlimited);
    }

    //! \brief The model found by the last `solve` (one value per variable), empty unless it returned `satisfiable`.
    [[nodiscard]] constexpr const std::vector<bool>& model() const noexcept
    {
      return model_;
    }

    /*!
     * \brief The value of `l` in the last model.
     * \param l The literal.
     * \return Whether the model makes `l` true.
     * \throws std::out_of_range If there is no model or `l`'s variable is not in it.
     */
    [[nodiscard]] constexpr bool model_value(literal l) const
    {
      if (l.var() >= model_.size()) {
        throw std::out_of_range("logical::sat::solver::model_value: no model for this variable");
      }
      return model_[l.var()] != l.sign();
    }

    /*!
     * \brief After `solve` returned `unsatisfiable` under assumptions: a subset of them that, with the clauses, is
     *        unsatisfiable. Empty when the clauses are unsatisfiable without assumptions, or after any other answer.
     */
    [[nodiscard]] constexpr const std::vector<literal>& core() const noexcept
    {
      return core_;
    }

    /*!
     * \brief The DRAT proof recorded so far (when `options().record_proof`): the clauses learnt and deleted, ending
     *        with the empty clause once the clauses (without assumptions) were found unsatisfiable.
     *
     *        It refutes the conjunction of every clause given to `add_clause`; `check_rup_proof` or drat-trim check
     *        it.
     */
    [[nodiscard]] constexpr const std::vector<proof_step>& proof() const noexcept
    {
      return proof_;
    }

  private:

    // ------------------------------------------------------------------------------------------------------------
    // Clause arena. A clause at offset `c` is: arena_[c] its size, arena_[c + 1] its flags and LBD,
    // arena_[c + 2] its activity (a float's bits) or, once relocated, its new offset, then its literal codes.
    // Literals 0 and 1 are the watched ones; in a clause that is a reason, the implied literal is one of them.
    // ------------------------------------------------------------------------------------------------------------

    //! \brief Whether `x` lies in the open interval (0, 1) (a NaN does not).
    //! \brief Whether `x` is a usable decay: in [1/2, 1) (a NaN is not). Below one half, the increments would outgrow
    //!        what one rescaling brings back within a float clause activity.
    [[nodiscard]] static constexpr bool valid_decay(double x) noexcept
    {
      return x >= 0.5 && x < 1.0;
    }

    static constexpr std::uint32_t no_clause      {~std::uint32_t {0}};
    static constexpr std::uint32_t not_in_heap    {~std::uint32_t {0}};
    static constexpr std::uint32_t header_words   {3};
    static constexpr std::uint32_t learnt_flag    {1U};
    static constexpr std::uint32_t deleted_flag   {2U};
    static constexpr std::uint32_t relocated_flag {4U};
    static constexpr std::uint32_t lbd_shift      {3U};

    //! \brief A clause watching a literal; `blocker` is another literal of it (the other one, for a binary clause).
    struct watcher
    {
      std::uint32_t ref     {0};
      literal       blocker {};
      bool          binary  {false};
    };

    [[nodiscard]] constexpr std::uint32_t size_of(std::uint32_t c) const
    {
      return arena_[c];
    }

    [[nodiscard]] constexpr bool          is_learnt(std::uint32_t c) const
    {
      return (arena_[c + 1] & learnt_flag) != 0;
    }

    [[nodiscard]] constexpr bool          is_deleted(std::uint32_t c) const
    {
      return (arena_[c + 1] & deleted_flag) != 0;
    }

    [[nodiscard]] constexpr std::uint32_t lbd_of(std::uint32_t c) const
    {
      return arena_[c + 1] >> lbd_shift;
    }

    constexpr void set_lbd(std::uint32_t c,
                           std::uint32_t lbd)
    {
      arena_[c + 1] = (arena_[c + 1] & 7U) | (lbd << lbd_shift);
    }

    [[nodiscard]] constexpr float activity_of(std::uint32_t c) const
    {
      return std::bit_cast<float>(arena_[c + 2]);
    }

    constexpr void set_activity(std::uint32_t c,
                                float         a)
    {
      arena_[c + 2] = std::bit_cast<std::uint32_t>(a);
    }

    [[nodiscard]] constexpr literal lit(std::uint32_t c,
                                        std::uint32_t k) const
    {
      return literal {arena_[c + header_words + k]};
    }

    constexpr void set_lit(std::uint32_t c,
                           std::uint32_t k,
                           literal       l)
    {
      arena_[c + header_words + k] = l.code;
    }

    //! \brief The literals of clause `c`, as a new vector.
    [[nodiscard]] constexpr clause literals_of(std::uint32_t c) const
    {
      clause out;
      for (std::uint32_t k {0}; k < size_of(c); ++k) {
        out.push_back(lit(c, k));
      }
      return out;
    }

    [[nodiscard]] constexpr std::uint32_t allocate(const clause& c,
                                                   bool          learnt,
                                                   std::uint32_t lbd)
    {
      const std::uint32_t ref {detail::arena_offset(arena_.size(), header_words + c.size())};
      arena_.push_back(static_cast<std::uint32_t>(c.size()));
      arena_.push_back((learnt ? learnt_flag : 0U) | (lbd << lbd_shift));
      arena_.push_back(std::bit_cast<std::uint32_t>(0.0F));
      for (const literal l : c) {
        arena_.push_back(l.code);
      }
      return ref;
    }

    constexpr void attach(std::uint32_t c)
    {
      const bool binary {size_of(c) == 2};
      watches_[lit(c, 0).code].push_back(watcher {.ref = c, .blocker = lit(c, 1), .binary = binary});
      watches_[lit(c, 1).code].push_back(watcher {.ref = c, .blocker = lit(c, 0), .binary = binary});
    }

    //! \brief Marks `c` deleted (its watchers go at the next `sweep_watches`) and logs the deletion.
    constexpr void remove_clause(std::uint32_t c)
    {
      if (options_.record_proof) {
        proof_.push_back(proof_step {.deletion = true, .literals = literals_of(c)});
      }
      arena_[c + 1] |= deleted_flag;
      wasted_       += header_words + size_of(c);
    }

    //! \brief Whether `c` is the reason of one of its (true) watched literals.
    [[nodiscard]] constexpr bool locked(std::uint32_t c) const
    {
      for (std::uint32_t k {0}; k < 2; ++k) {
        const literal l {lit(c, k)};
        if (values_[l.code] > 0 && reason_[l.var()] == c) {
          return true;
        }
      }
      return false;
    }

    constexpr void sweep_watches()
    {
      for (std::vector<watcher>& list : watches_) {
        std::erase_if(list, [this](const watcher& w) { return is_deleted(w.ref); });
      }
    }

    //! \brief Compacts the arena when deleted clauses fill more than half of it.
    constexpr void collect_garbage_if_needed()
    {
      if (wasted_ * 2 <= arena_.size()) {
        return;
      }
      std::vector<std::uint32_t> fresh;
      fresh.reserve(arena_.size() - wasted_);
      const auto relocate {[this, &fresh](std::uint32_t& c) {
                             if ((arena_[c + 1] & relocated_flag) != 0) {
                               c = arena_[c + 2];
                               return;
                             }
                             const auto target {static_cast<std::uint32_t>(fresh.size())};
                             for (std::uint32_t k {0}; k < header_words + size_of(c); ++k) {
                               fresh.push_back(arena_[c + k]);
                             }
                             arena_[c + 1] |= relocated_flag;
                             arena_[c + 2]  = target;
                             c              = target;
                           }};
      for (std::vector<watcher>& list : watches_) {
        for (watcher& w : list) {
          relocate(w.ref);
        }
      }
      for (const literal l : trail_) {
        std::uint32_t& r {reason_[l.var()]}; // a reason is locked, never deleted
        if (r != no_clause) {
          relocate(r);
        }
      }
      for (std::uint32_t& c : clauses_) {
        relocate(c);
      }
      for (std::uint32_t& c : learnts_) {
        relocate(c);
      }
      arena_  = std::move(fresh);
      wasted_ = 0;
    }

    // ------------------------------------------------------------------------------------------------------------
    // Assignment, trail and the activity heap.
    // ------------------------------------------------------------------------------------------------------------

    [[nodiscard]] constexpr std::uint32_t decision_level() const noexcept
    {
      return static_cast<std::uint32_t>(trail_limits_.size());
    }

    //! \brief Creates the variables up to `v`.
    constexpr void reserve_var(std::uint32_t v)
    {
      if (v >= max_variables) {
        throw std::length_error("logical::sat::solver: too many variables");
      }
      while (num_vars() <= v) {
        const std::uint32_t fresh {num_vars()};
        level_.push_back(0);
        reason_.push_back(no_clause);
        activity_.push_back(0.0);
        phase_.push_back(false);
        seen_.push_back(0);
        values_.push_back(0);
        values_.push_back(0);
        watches_.emplace_back();
        watches_.emplace_back();
        heap_position_.push_back(not_in_heap);
        heap_insert(fresh);
      }
    }

    constexpr void assign(literal       l,
                          std::uint32_t reason)
    {
      values_[l.code]    = 1;
      values_[(~l).code] = -1;
      level_[l.var()]    = decision_level();
      reason_[l.var()]   = reason;
      trail_.push_back(l);
    }

    constexpr void cancel_until(std::uint32_t level)
    {
      if (decision_level() <= level) {
        return;
      }
      const std::uint32_t start {trail_limits_[level]};
      for (std::size_t k {trail_.size()}; k > start; --k) {
        const literal       l {trail_[k - 1]};
        const std::uint32_t v {l.var()};
        values_[l.code]    = 0;
        values_[(~l).code] = 0;
        reason_[v]         = no_clause;
        phase_[v]          = !l.sign();
        if (heap_position_[v] == not_in_heap) {
          heap_insert(v);
        }
      }
      trail_.resize(start);
      trail_limits_.resize(level);
      propagated_ = start;
    }

    [[nodiscard]] constexpr bool heap_before(std::uint32_t a,
                                             std::uint32_t b) const
    {
      return activity_[a] > activity_[b];
    }

    constexpr void heap_up(std::uint32_t i)
    {
      const std::uint32_t v {heap_[i]};
      while (i > 0) {
        const std::uint32_t parent {(i - 1) >> 1U};
        if (!heap_before(v, heap_[parent])) {
          break;
        }
        heap_[i]                 = heap_[parent];
        heap_position_[heap_[i]] = i;
        i                        = parent;
      }
      heap_[i]          = v;
      heap_position_[v] = i;
    }

    constexpr void heap_down(std::uint32_t i)
    {
      const std::uint32_t v    {heap_[i]};
      const auto          size {static_cast<std::uint32_t>(heap_.size())};
      while (true) {
        std::uint32_t child {(2 * i) + 1};
        if (child >= size) {
          break;
        }
        if (child + 1 < size && heap_before(heap_[child + 1], heap_[child])) {
          ++child;
        }
        if (!heap_before(heap_[child], v)) {
          break;
        }
        heap_[i]                 = heap_[child];
        heap_position_[heap_[i]] = i;
        i                        = child;
      }
      heap_[i]          = v;
      heap_position_[v] = i;
    }

    constexpr void heap_insert(std::uint32_t v)
    {
      heap_.push_back(v);
      heap_up(static_cast<std::uint32_t>(heap_.size() - 1));
    }

    constexpr std::uint32_t heap_pop()
    {
      const std::uint32_t top  {heap_[0]};
      heap_position_[top] = not_in_heap;
      const std::uint32_t last {heap_.back()};
      heap_.pop_back();
      if (!heap_.empty()) {
        heap_[0] = last;
        heap_down(0);
      }
      return top;
    }

    constexpr void bump_variable(std::uint32_t v)
    {
      activity_[v] += variable_increment_;
      if (heap_position_[v] != not_in_heap) {
        heap_up(heap_position_[v]);
      }
    }

    constexpr void bump_clause(std::uint32_t c)
    {
      set_activity(c, activity_of(c) + static_cast<float>(clause_increment_));
    }

    //! \brief Grows both activity increments by their decays, rescaling every activity (and the increment) as soon
    //!        as an increment passes its bound, bumped or not: a clause increment is then at most 2e20 (decays are
    //!        at least one half) and is brought below 2 before it is ever converted to a clause's float activity.
    //!        An activity is a sum of increments, so it would take some 10^18 bumps to leave float's range.
    constexpr void decay_activities()
    {
      variable_increment_ /= options_.variable_decay;
      if (variable_increment_ > 1e100) {
        for (double& a : activity_) {
          a *= 1e-100;
        }
        variable_increment_ *= 1e-100;
      }
      clause_increment_ /= options_.clause_decay;
      if (clause_increment_ > 1e20) {
        for (const std::uint32_t l : learnts_) {
          set_activity(l, activity_of(l) * 1e-20F);
        }
        clause_increment_ *= 1e-20;
      }
    }

    // ------------------------------------------------------------------------------------------------------------
    // Propagation and conflict analysis.
    // ------------------------------------------------------------------------------------------------------------

    //! \brief Propagates the trail to a fixpoint. \return The conflicting clause, or `no_clause`.
    constexpr std::uint32_t propagate()
    {
      std::uint32_t conflict {no_clause};
      while (propagated_ < trail_.size() && conflict == no_clause) {
        const literal false_lit {~trail_[propagated_]};
        ++propagated_;
        ++stats_.propagations;
        std::vector<watcher>& list {watches_[false_lit.code]};
        std::size_t           i    {0};
        std::size_t           j    {0};
        const std::size_t     end  {list.size()};
        while (i < end) {
          const watcher w {list[i]};
          if (values_[w.blocker.code] > 0) {
            list[j++] = list[i++];
            continue;
          }
          if (w.binary) {
            list[j++] = list[i++];
            if (values_[w.blocker.code] < 0) {
              conflict = w.ref;
              break;
            }
            assign(w.blocker, w.ref);
            continue;
          }
          const std::uint32_t c {w.ref};
          if (lit(c, 0) == false_lit) {
            set_lit(c, 0, lit(c, 1));
            set_lit(c, 1, false_lit);
          }
          ++i;
          const literal first {lit(c, 0)};
          const watcher kept {.ref = c, .blocker = first, .binary = false};
          if (first != w.blocker && values_[first.code] > 0) {
            list[j++] = kept;
            continue;
          }
          bool                moved {false};
          const std::uint32_t size  {size_of(c)};
          for (std::uint32_t k {2}; k < size; ++k) {
            const literal candidate {lit(c, k)};
            if (values_[candidate.code] >= 0) {
              set_lit(c, 1, candidate);
              set_lit(c, k, false_lit);
              watches_[candidate.code].push_back(watcher {.ref = c, .blocker = first, .binary = false});
              moved                                            = true;
              break;
            }
          }
          if (moved) {
            continue;
          }
          list[j++] = kept;
          if (values_[first.code] < 0) {
            conflict = c;
            break;
          }
          assign(first, c);
        }
        while (i < end) {
          list[j++] = list[i++];
        }
        list.resize(j);
      }
      if (conflict != no_clause) {
        propagated_ = trail_.size();
      }
      return conflict;
    }

    //! \brief The number of distinct decision levels among `lits` (the literal block distance).
    template <typename Range>
    [[nodiscard]] constexpr std::uint32_t block_distance(const Range& lits)
    {
      ++stamp_;
      std::uint32_t distance {0};
      for (const literal l : lits) {
        const std::uint32_t level {level_[l.var()]};
        if (level_stamps_[level] != stamp_) {
          level_stamps_[level] = stamp_;
          ++distance;
        }
      }
      return distance;
    }

    [[nodiscard]] constexpr std::uint32_t clause_block_distance(std::uint32_t c)
    {
      ++stamp_;
      std::uint32_t distance {0};
      for (std::uint32_t k {0}; k < size_of(c); ++k) {
        const std::uint32_t level {level_[lit(c, k).var()]};
        if (level_stamps_[level] != stamp_) {
          level_stamps_[level] = stamp_;
          ++distance;
        }
      }
      return distance;
    }

    [[nodiscard]] constexpr std::uint32_t abstract_level(std::uint32_t v) const
    {
      return std::uint32_t {1} << (level_[v] & 31U);
    }

    //! \brief Whether `p` (false, with a reason) is implied by the other literals of the learnt clause.
    [[nodiscard]] constexpr bool redundant(literal       p,
                                           std::uint32_t levels)
    {
      stack_.clear();
      stack_.push_back(p);
      const std::size_t top {to_clear_.size()};
      while (!stack_.empty()) {
        const literal       q {stack_.back()};
        stack_.pop_back();
        const std::uint32_t c {reason_[q.var()]};
        for (std::uint32_t k {0}; k < size_of(c); ++k) {
          const literal       l {lit(c, k)};
          const std::uint32_t v {l.var()};
          if (v == q.var() || seen_[v] != 0 || level_[v] == 0) {
            continue;
          }
          if (reason_[v] != no_clause && (abstract_level(v) & levels) != 0) {
            seen_[v] = 1;
            stack_.push_back(l);
            to_clear_.push_back(l);
            continue;
          }
          for (std::size_t m {top}; m < to_clear_.size(); ++m) {
            seen_[to_clear_[m].var()] = 0;
          }
          to_clear_.resize(top);
          return false;
        }
      }
      return true;
    }

    //! \brief 1-UIP analysis of `conflict` into `learnt_` (asserting literal first, then the highest level), and
    //!        its backtrack level.
    constexpr std::uint32_t analyze(std::uint32_t conflict)
    {
      learnt_.clear();
      learnt_.push_back(literal {});
      std::uint32_t       paths   {0};
      literal             p       {};
      bool                have_p  {false};
      std::size_t         index   {trail_.size()};
      const std::uint32_t current {decision_level()};
      while (true) {
        const std::uint32_t c {conflict};
        if (is_learnt(c)) {
          bump_clause(c);
          if (lbd_of(c) > 2) {
            const std::uint32_t lbd {clause_block_distance(c)};
            if (lbd + 1 < lbd_of(c)) {
              set_lbd(c, lbd);
            }
          }
        }
        for (std::uint32_t k {0}; k < size_of(c); ++k) {
          const literal       q {lit(c, k)};
          const std::uint32_t v {q.var()};
          if ((have_p && v == p.var()) || seen_[v] != 0 || level_[v] == 0) {
            continue;
          }
          bump_variable(v);
          seen_[v] = 1;
          if (level_[v] >= current) {
            ++paths;
          }
          else {
            learnt_.push_back(q);
          }
        }
        --index;
        while (seen_[trail_[index].var()] == 0) {
          --index;
        }
        p              = trail_[index];
        have_p         = true;
        conflict       = reason_[p.var()];
        seen_[p.var()] = 0;
        --paths;
        if (paths == 0) {
          break;
        }
      }
      learnt_[0] = ~p;

      // Recursive minimisation: drop the literals implied by the others.
      to_clear_.assign(learnt_.begin(), learnt_.end());
      std::uint32_t levels {0};
      for (std::size_t k {1}; k < learnt_.size(); ++k) {
        levels |= abstract_level(learnt_[k].var());
      }
      std::size_t kept {1};
      for (std::size_t k {1}; k < learnt_.size(); ++k) {
        const literal l {learnt_[k]};
        if (reason_[l.var()] == no_clause || !redundant(l, levels)) {
          learnt_[kept] = l;
          ++kept;
        }
      }
      stats_.minimised_literals += learnt_.size() - kept;
      learnt_.resize(kept);
      stats_.learnt_literals += kept;
      for (const literal l : to_clear_) {
        seen_[l.var()] = 0;
      }

      if (learnt_.size() == 1) {
        return 0;
      }
      std::size_t highest {1};
      for (std::size_t k {2}; k < learnt_.size(); ++k) {
        if (level_[learnt_[k].var()] > level_[learnt_[highest].var()]) {
          highest = k;
        }
      }
      std::swap(learnt_[1], learnt_[highest]);
      return level_[learnt_[1].var()];
    }

    //! \brief The assumptions responsible for the false assumption `p`, into `core_`.
    constexpr void analyze_final(literal p)
    {
      core_.clear();
      core_.push_back(p);
      if (decision_level() == 0) {
        return;
      }
      seen_[p.var()] = 1;
      for (std::size_t k {trail_.size()}; k > trail_limits_[0]; --k) {
        const literal       l {trail_[k - 1]};
        const std::uint32_t v {l.var()};
        if (seen_[v] == 0) {
          continue;
        }
        const std::uint32_t c {reason_[v]};
        if (c == no_clause) {
          core_.push_back(l);
        }
        else {
          for (std::uint32_t m {0}; m < size_of(c); ++m) {
            const std::uint32_t u {lit(c, m).var()};
            if (u != v && level_[u] > 0) {
              seen_[u] = 1;
            }
          }
        }
        seen_[v] = 0;
      }
      seen_[p.var()] = 0;
    }

    // ------------------------------------------------------------------------------------------------------------
    // Clause database maintenance, restarts and the search loop.
    // ------------------------------------------------------------------------------------------------------------

    constexpr void log_addition(const clause& c)
    {
      if (options_.record_proof) {
        proof_.push_back(proof_step {.deletion = false, .literals = c});
      }
    }

    //! \brief Removes the clauses satisfied at the root (when the root assignment grew since the last time).
    constexpr void simplify()
    {
      if (trail_.size() == simplified_trail_) {
        return;
      }
      if (options_.record_proof) {
        // The root literals become unit clauses of the proof, so deleting their reasons keeps them derivable.
        for (std::size_t k {simplified_trail_}; k < trail_.size(); ++k) {
          if (reason_[trail_[k].var()] != no_clause) {
            proof_.push_back(proof_step {.deletion = false, .literals = clause {trail_[k]}});
          }
        }
      }
      simplified_trail_ = trail_.size();
      for (const literal l : trail_) {
        reason_[l.var()] = no_clause;
      }
      const auto drop_satisfied {[this](std::vector<std::uint32_t>& list) {
                                   std::size_t kept {0};
                                   for (const std::uint32_t c : list) {
                                     bool satisfied {false};
                                     for (std::uint32_t k {0}; k < size_of(c); ++k) {
                                       if (values_[lit(c, k).code] > 0) {
                                         satisfied = true;
                                         break;
                                       }
                                     }
                                     if (satisfied) {
                                       remove_clause(c);
                                     }
                                     else {
                                       list[kept] = c;
                                       ++kept;
                                     }
                                   }
                                   list.resize(kept);
                                 }};
      drop_satisfied(clauses_);
      drop_satisfied(learnts_);
      sweep_watches();
      collect_garbage_if_needed();
    }

    //! \brief Deletes about half of the learnt clauses: the least useful (highest LBD, then least active), keeping
    //!        binary and glue (LBD ≤ 2) clauses and the reasons of current assignments.
    constexpr void reduce_learnts()
    {
      ++stats_.reductions;
      reduce_interval_ += options_.reduce_increment;
      next_reduce_      = stats_.conflicts + options_.first_reduce + reduce_interval_;
      std::ranges::sort(learnts_, [this](std::uint32_t a, std::uint32_t b) {
                          if (lbd_of(a) != lbd_of(b)) {
                            return lbd_of(a) > lbd_of(b);
                          }
                          return activity_of(a) < activity_of(b);
                        });
      const std::size_t target  {learnts_.size() / 2};
      std::size_t       removed {0};
      std::size_t       kept    {0};
      for (const std::uint32_t c : learnts_) {
        if (removed < target && lbd_of(c) > 2 && !locked(c)) { // LBD > 2: neither binary nor glue
          remove_clause(c);
          ++removed;
        }
        else {
          learnts_[kept] = c;
          ++kept;
        }
      }
      learnts_.resize(kept);
      sweep_watches();
      collect_garbage_if_needed();
    }

    //! \brief Whether the restart policy asks to restart now.
    [[nodiscard]] constexpr bool restart_due() const
    {
      if (options_.restarts == restart_policy::luby) {
        return conflicts_since_restart_ >= detail::luby(stats_.restarts) * options_.luby_unit;
      }
      return conflicts_since_restart_ >= 50 && lbd_fast_ > 1.25 * lbd_slow_;
    }

    //! \brief Updates the moving averages that drive Glucose restarts with a new learnt clause's LBD.
    constexpr void record_conflict(std::uint32_t lbd)
    {
      ++lbd_samples_;
      ++conflicts_since_restart_;
      const double sample {static_cast<double>(lbd)};
      const double warm   {1.0 / static_cast<double>(lbd_samples_)};
      lbd_fast_ += std::max(warm, 1.0 / 32.0) * (sample - lbd_fast_);
      lbd_slow_ += std::max(warm, 1.0 / 16384.0) * (sample - lbd_slow_);
      const double depth {static_cast<double>(trail_.size())};
      trail_average_ += std::max(warm, 1.0 / 5000.0) * (depth - trail_average_);
      // Glucose's restart blocking: an unusually deep trail suggests a model is near, so hold off restarting.
      if (options_.restarts == restart_policy::glucose && stats_.conflicts > options_.blocking_after
          && conflicts_since_restart_ >= 50
          && depth > 1.4 * trail_average_) {
        conflicts_since_restart_ = 0;
        ++stats_.blocked_restarts;
      }
    }

    //! \brief The next branching literal, or none when every variable is assigned.
    [[nodiscard]] constexpr bool pick_branch(literal& out)
    {
      while (!heap_.empty()) {
        const std::uint32_t v {heap_pop()};
        if (values_[literal::positive(v).code] == 0) {
          out = literal::make(v, !phase_[v]);
          return true;
        }
      }
      return false;
    }

    //! \brief Searches until an answer, a restart or the end of the budget (both `unknown`).
    constexpr status search()
    {
      while (true) {
        const std::uint32_t conflict {propagate()};
        if (conflict != no_clause) {
          ++stats_.conflicts;
          if (decision_level() == 0) {
            ok_ = false;
            log_addition({});
            return status::unsatisfiable;
          }
          if (level_stamps_.size() <= decision_level()) {
            level_stamps_.resize(std::size_t {decision_level()} + 1, 0);
          }
          const std::uint32_t backtrack {analyze(conflict)};
          const std::uint32_t lbd       {block_distance(learnt_)};
          cancel_until(backtrack);
          log_addition(learnt_);
          if (learnt_.size() == 1) {
            assign(learnt_[0], no_clause);
          }
          else {
            const std::uint32_t c {allocate(learnt_, true, lbd)};
            learnts_.push_back(c);
            attach(c);
            bump_clause(c);
            assign(learnt_[0], c);
          }
          decay_activities();
          record_conflict(lbd);
          if (stats_.conflicts >= budget_end_) {
            return status::unknown;
          }
          continue;
        }
        if (restart_due()) {
          ++stats_.restarts;
          conflicts_since_restart_ = 0;
          cancel_until(0);
          return status::unknown;
        }
        if (decision_level() == 0) {
          simplify();
        }
        if (stats_.conflicts >= next_reduce_) {
          reduce_learnts();
        }
        literal next      {};
        bool    have_next {false};
        while (decision_level() < assumptions_.size()) {
          const literal a {assumptions_[decision_level()]};
          if (values_[a.code] > 0) {
            trail_limits_.push_back(static_cast<std::uint32_t>(trail_.size())); // already true: an empty level
          }
          else if (values_[a.code] < 0) {
            analyze_final(a);
            return status::unsatisfiable;
          }
          else {
            next      = a;
            have_next = true;
            break;
          }
        }
        if (!have_next && !pick_branch(next)) {
          return status::satisfiable;
        }
        ++stats_.decisions;
        trail_limits_.push_back(static_cast<std::uint32_t>(trail_.size()));
        assign(next, no_clause);
      }
    }

    solver_options                    options_ {};
    bool                              ok_      {true};
    std::vector<std::uint32_t>        arena_;
    std::size_t                       wasted_  {0};
    std::vector<std::uint32_t>        clauses_;
    std::vector<std::uint32_t>        learnts_;
    std::vector<std::vector<watcher>> watches_;
    std::vector<std::int8_t>          values_;
    std::vector<std::uint32_t>        level_;
    std::vector<std::uint32_t>        reason_;
    std::vector<double>               activity_;
    std::vector<bool>                 phase_;
    std::vector<std::uint8_t>         seen_;
    std::vector<literal>              trail_;
    std::vector<std::uint32_t>        trail_limits_;
    std::size_t                       propagated_ {0};
    std::vector<std::uint32_t>        heap_;
    std::vector<std::uint32_t>        heap_position_;
    double                            variable_increment_ {1.0};
    double                            clause_increment_   {1.0};
    std::vector<literal>              learnt_;
    std::vector<literal>              stack_;
    std::vector<literal>              to_clear_;
    std::vector<std::uint64_t>        level_stamps_;
    std::uint64_t                     stamp_                   {0};
    double                            lbd_fast_                {0.0};
    double                            lbd_slow_                {0.0};
    double                            trail_average_           {0.0};
    std::uint64_t                     lbd_samples_             {0};
    std::uint64_t                     conflicts_since_restart_ {0};
    std::uint64_t                     next_reduce_             {2000};
    std::uint64_t                     reduce_interval_         {0};
    std::uint64_t                     budget_end_              {unlimited};
    std::size_t                       simplified_trail_        {0};
    std::vector<literal>              assumptions_;
    std::vector<bool>                 model_;
    std::vector<literal>              core_;
    std::vector<proof_step>           proof_;
    statistics                        stats_ {};
  };
} // namespace logical::sat

#endif // LOGICAL_SAT_SOLVER_HPP

/*!
 * \file solver.hpp
 * \brief A conflict-driven clause-learning (CDCL) SAT solver in the line of MiniSat and Glucose, usable during
 *        compilation as at run time.
 *
 *        Its one key idea: every structure a modern CDCL solver needs — two watched literals per clause, a clause
 *        arena, an activity heap, the trail — is built on `std::vector` alone, so the same solver decides a formula in
 *        a `static_assert` and in a program. The search builds on the classical CDCL core — unit propagation with
 *        dedicated binary watch lists and blocking literals, 1-UIP conflict analysis with recursive and
 *        binary-clause minimisation, EVSIDS branching with reason-side bumping and phase saving, and Glucose-style
 *        (LBD moving-average) or Luby restarts — and extends it by default with focused/stable mode alternation
 *        (`solver_options::modes`) and three-tier learnt-clause reduction (`solver_options::tiers`), both
 *        independently switchable back to the classical single-mode flat-LBD search. Focused mode runs Glucose
 *        restarts with blocking and partial trail reuse (optionally deciding by VMTF, a timestamped variable
 *        queue, with Kissat-style random decision sequences and restarts), while stable mode keeps EVSIDS scoring with
 *        reluctant-doubling (Luby) restarts, trail reuse, target-phase branching, diverse rephasing across
 *        best/original/inverted/flipped phases with interleaved local-search walks, and bounded vivification of core
 *        and tier-2 learnt clauses at each entry. Learnt clauses are managed in three
 *        tiers: the glue core (LBD ≤ 2), kept and demoted to tier 2 once idle; tier 2 (LBD ≤ 6), kept for two
 *        reductions after each conflict use and otherwise placed behind the local tier; and the local tier, reduced
 *        by activity. Before the first solve, preprocessing by default substitutes equivalent literals (strongly
 *        connected components of the binary implication graph), runs clausal congruence closure over extracted AND /
 *        XOR / if-then-else gates, probes failed literals and common implications over binary clauses, and runs bounded
 *        variable elimination, gate-aware for AND, OR, XOR and if-then-else
 *        definitions; subsumption and inprocessing remain opt-in. Amortised root simplification and dirty-literal
 *        watch sweeping keep both small combinatorial and large industrial formulas fast. Assumptions, incremental clause
 *        addition, a conflict budget, the failed-assumption core and a DRAT proof make it a building block for the
 *        layers above.
 */
#ifndef LOGICAL_SAT_SOLVER_HPP
#define LOGICAL_SAT_SOLVER_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include "../core/budget.hpp"
#include "../core/components.hpp"
#include "../core/random.hpp"
#include "../core/stop.hpp"
#include "cnf.hpp"
#include "literal.hpp"
#include "proof.hpp"

namespace logical::sat {

  using ::logical::stop_flag;
  using ::logical::stop_requested;

  //! \brief The answer of a `solve` call.
  enum class status : std::uint8_t
  {
    satisfiable,   //!< A model exists; `solver::model()` holds one.
    unsatisfiable, //!< No model exists (under the assumptions, if any; `solver::core()` then names the culprits).
    unknown,       //!< The conflict budget ran out before an answer.
  };

  //! \brief When the search abandons its current decisions to start again from the root (or the assumptions).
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
    std::uint32_t  first_reduce     {2000};                    //!< Learnt clauses before the first database reduction.
    std::uint32_t  reduce_increment {300};                     //!< Growth of the learnt-clause cap per reduction.
    std::uint64_t  blocking_after   {10000};                   //!< Conflicts before Glucose's restart blocking engages.
    bool           record_proof     {false};                   //!< Whether to record a DRAT proof (`solver::proof()`).
    bool           modes            {true};                    //!< Whether to alternate focused and stable modes
                                                               //!< (Glucose restarts only; on by default).
    bool           vmtf             {false};                   //!< Whether focused mode decides by VMTF (bumping by
                                                               //!< queue order, Kissat's focused restarts, no
                                                               //!< blocking); off by default: EVSIDS decides in both
                                                               //!< modes. Helps cryptographic formulas, slows the
                                                               //!< combinatorial ones (see CHANGELOG 2026.12).
    bool           randec           {true};                    //!< Whether focused mode's VMTF decisions may run short
                                                               //!< random-decision sequences (on by default; ignored
                                                               //!< unless focused mode uses VMTF decisions).
    std::uint64_t  mode_interval    {1024};                    //!< Conflicts of the first focused/stable pair; the
                                                               //!< segment length doubles after each pair.
    bool           tiers            {true};                    //!< Whether to reduce the learnt clauses by tiers
                                                               //!< (core / tier-2 / local) rather than one LBD sort
                                                               //!< (on by default).
    bool           preprocess       {true};                    //!< Whether to simplify before the first solve (on by default;
                                                               //!< off during constant evaluation).
    bool           inprocess        {false};                   //!< Whether to simplify during search (off by default).
    bool           substitute       {true};                    //!< Whether to substitute equivalent literals found in the
                                                               //!< binary implication graph.
    bool           congruence       {true};                    //!< Whether to run clausal congruence closure over
                                                               //!< extracted gates during preprocessing.
    bool           probe            {true};                    //!< Whether to run failed-literal probing.
    bool           subsume          {false};                   //!< Whether to run subsumption and self-subsuming strengthening.
    bool           eliminate        {true};                    //!< Whether to run bounded variable elimination (BVE).
    bool           gates            {true};                    //!< Whether BVE detects functional gates.
    bool           vivify           {true};                    //!< Whether to vivify clauses: low-LBD learnt clauses at
                                                               //!< stable-mode entries, and learnt and irredundant
                                                               //!< clauses during inprocessing.
    bool           walk             {true};                    //!< Whether stable-mode rephasing runs a ProbSAT-style
                                                               //!< local-search walk over irredundant clauses.
    std::uint64_t  pb_minimise      {65536};                   //!< Terms of pseudo-Boolean explanations recursive
                                                               //!< minimisation may scan per conflict; past it,
                                                               //!< literals implied by pseudo-Boolean constraints are
                                                               //!< kept (their explanations are long and re-read).
    std::uint64_t  seed             {0};                       //!< Diversifies the search when non-zero: each new
                                                               //!< variable starts with a small pseudo-random
                                                               //!< activity and polarity drawn from the seed (a
                                                               //!< portfolio's members differ by it); zero keeps the
                                                               //!< deterministic default order.
  };

  //! \brief Counters of a solver's work since its construction.
  struct statistics
  {
    std::uint64_t solves               {0}; //!< Calls to `solve`.
    std::uint64_t decisions            {0}; //!< Branching decisions (assumptions included).
    std::uint64_t random_decisions     {0}; //!< Branching decisions taken from a focused random sequence.
    std::uint64_t random_sequences     {0}; //!< Focused random sequences started.
    std::uint64_t propagations         {0}; //!< Literals propagated.
    std::uint64_t search_ticks         {0}; //!< Watch lists and long clauses dereferenced by CDCL propagation.
    std::uint64_t conflicts            {0}; //!< Conflicts met.
    std::uint64_t restarts             {0}; //!< Restarts.
    std::uint64_t blocked_restarts     {0}; //!< Restarts postponed by Glucose's blocking (a deep trail).
    std::uint64_t mode_switches        {0}; //!< Focused/stable mode switches.
    std::uint64_t rephases             {0}; //!< Diverse rephasings (best/walk/original/inverted/flipped) in stable mode.
    std::uint64_t walks                {0}; //!< ProbSAT local-search walks run during stable-mode rephasing.
    std::uint64_t walk_flips           {0}; //!< Variable flips performed by those walks.
    std::uint64_t walk_warmup_props    {0}; //!< Assignments forced by local-search warmup.
    std::uint64_t reductions           {0}; //!< Reductions of the learnt-clause database.
    std::uint64_t learnt_literals      {0}; //!< Literals in learnt clauses, after minimisation.
    std::uint64_t minimised_literals   {0}; //!< Literals removed from learnt clauses by minimisation.
    std::uint64_t external_lemmas      {0}; //!< Lemmas added from an external `propagator` during the search.
    std::uint64_t substituted_vars     {0}; //!< Variables substituted by binary implication SCCs.
    std::uint64_t congruent_vars       {0}; //!< Variables merged by congruence closure.
    std::uint64_t congruence_gates     {0}; //!< Gates extracted for congruence closure.
    std::uint64_t congruence_and_gates {0}; //!< AND/OR gates extracted for congruence closure.
    std::uint64_t congruence_xor_gates {0}; //!< XOR/XNOR gates extracted for congruence closure.
    std::uint64_t congruence_ite_gates {0}; //!< ITE gates extracted for congruence closure.
    std::uint64_t congruence_ticks     {0}; //!< Work ticks spent in congruence extraction and closure.
    std::uint64_t probed_units         {0}; //!< Root units found by failed-literal probing.
    std::uint64_t subsumed_clauses     {0}; //!< Clauses removed by subsumption.
    std::uint64_t strengthened_clauses {0}; //!< Clauses shortened by self-subsuming strengthening.
    std::uint64_t eliminated_vars      {0}; //!< Variables eliminated by bounded variable elimination.
    std::uint64_t gate_eliminated_vars {0}; //!< Variables eliminated with gate-aware BVE.
    std::uint64_t vivified_clauses     {0}; //!< Clauses shortened or subsumed by vivification.
    std::uint64_t pb_propagations      {0}; //!< Literals implied by native pseudo-Boolean constraints.
    std::uint64_t pb_conflicts         {0}; //!< Conflicts on native pseudo-Boolean constraints.
    std::uint64_t exported_clauses     {0}; //!< Learnt clauses passed to a `clause_exchange`.
    std::uint64_t imported_clauses     {0}; //!< Clauses taken from a `clause_exchange` and added as lemmas.
  };

  using ::logical::unlimited; //!< The conflict budget meaning "no limit".

  namespace detail {

    using ::logical::detail::luby;
    using ::logical::detail::strongly_connected_components;

    //! \brief Kissat's LOGN scaling used by random decision sequences: log10(count + 9).
    [[nodiscard]] constexpr double logn(std::uint64_t count) noexcept
    {
      // std::log10 is not constexpr before C++26: the decimal exponent is counted exactly, and the logarithm of the
      // mantissa m in [1, 10) comes from ln m = 2 atanh((m - 1) / (m + 1)), a series in z^2 <= (9/11)^2.
      const std::uint64_t x        {count + 9U};
      std::uint64_t       power    {1};
      double              exponent {0.0};
      while (x / power >= 10U) {
        power    *= 10U;
        exponent += 1.0;
      }
      const double mantissa {static_cast<double>(x) / static_cast<double>(power)};
      const double z        {(mantissa - 1.0) / (mantissa + 1.0)};
      const double z2       {z * z};
      double       term     {z};
      double       sum      {0.0};
      for (std::uint32_t k {1}; term > 0.0 && k < 400U; k += 2U) {
        sum  += term / static_cast<double>(k);
        term *= z2;
      }
      return exponent + ((2.0 * sum) / std::numbers::ln10);
    }

    /*!
     * \brief The offset of a clause of `words` words appended to a clause arena of `used` words: clause offsets are
     *        32-bit, with `2^32 - 1` kept as the "no clause" sentinel.
     * \param used  The words already in the arena.
     * \param words The words of the new clause (header included).
     * \return `used`, as an offset.
     * \throws std::length_error If the arena would reach `2^32 - 3` words (the three largest offsets are the
     *         solver's "no clause" and pseudo-Boolean reason and conflict markers).
     */
    [[nodiscard]] constexpr std::uint32_t arena_offset(std::size_t used,
                                                       std::size_t words)
    {
      constexpr std::size_t limit {~std::uint32_t {0} - 2U};
      if (used >= limit || words >= limit - used) {
        throw std::length_error("logical::sat::solver: clause arena full");
      }
      return static_cast<std::uint32_t>(used);
    }
  } // namespace detail

  class solver;

  /*!
   * \brief A propagator outside the clauses, consulted during `solve`: after each unit propagation that ends without
   *        a conflict (before each decision, and before a model is accepted), it may return lemmas, clauses that hold
   *        in every model it accepts; the solver adds them as learnt clauses, backtracking as they require (a lemma
   *        false at the current level is a conflict, one with a single literal left unassigned propagates it at the
   *        level of its other literals at most). It is told when the trail shrinks, so that it can track what it has
   *        seen.
   *
   *        The variables it reads and those of its lemmas must be observed (`solver::observe`): no simplification
   *        removes them from the trail.
   *        A lemma already satisfied, or one repeated without effect, must not be returned again and again: the
   *        solver propagates after each round of lemmas and asks again until none come.
   */
  class propagator
  {
  public:

    constexpr propagator()                             = default;
    constexpr propagator(const propagator&)            = default;
    constexpr propagator(propagator&&)                 = default;
    constexpr propagator& operator=(const propagator&) = default;
    constexpr propagator& operator=(propagator&&)      = default;
    constexpr virtual ~propagator()                    = default;

    /*!
     * \brief Called at each propagation fixpoint without conflict.
     * \param s      The solver: its `value` of each literal and its `trail` as they stand.
     * \param lemmas Receives the lemmas (non-empty clauses), empty on entry.
     */
    constexpr virtual void propagate(const solver&                      s,
                                     std::vector<std::vector<literal>>& lemmas) = 0;

    //! \brief Called when the trail shrinks to its first `size` literals (backtracking).
    constexpr virtual void backtrack(std::size_t size) = 0;
  };

  /*!
   * \brief The clauses a solver shares with others deciding the same formula (a parallel portfolio's members).
   *
   *        A solver given an exchange (`solver::share`) sends it each clause it learns of LBD at most the share's
   *        bound (units included), and at each restart receives the clauses the others sent and adds them as learnt
   *        clauses. Every clause is over the formula's variables and implied by the formula (and by an external
   *        propagator's theory, if the solvers have one): a received clause that mentions a variable the receiver
   *        eliminated or does not know is skipped, so sharing never changes an answer.
   */
  class clause_exchange
  {
  public:

    constexpr clause_exchange()                                  = default;
    constexpr clause_exchange(const clause_exchange&)            = default;
    constexpr clause_exchange(clause_exchange&&)                 = default;
    constexpr clause_exchange& operator=(const clause_exchange&) = default;
    constexpr clause_exchange& operator=(clause_exchange&&)      = default;
    constexpr virtual ~clause_exchange()                         = default;

    /*!
     * \brief Called with each clause the solver learns of LBD at most the share's bound.
     * \param clause The clause, valid for the call only.
     * \param lbd    Its literal block distance (1 for a unit).
     */
    constexpr virtual void send(std::span<const literal> clause,
                                std::uint32_t            lbd) = 0;

    /*!
     * \brief Called at each restart: appends the clauses learnt elsewhere since the last call.
     * \param clauses Receives the clauses, empty on entry.
     */
    constexpr virtual void receive(std::vector<std::vector<literal>>& clauses) = 0;
  };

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
     * \throws std::invalid_argument If a decay lies outside `[0.5, 1)` or `luby_unit` or `mode_interval` is zero.
     */
    constexpr explicit solver(const solver_options& options) : options_ {options}
    {
      if (!valid_decay(options.variable_decay) || !valid_decay(options.clause_decay)) {
        throw std::invalid_argument("logical::sat::solver: decays must lie in [0.5, 1)");
      }
      if (options.luby_unit == 0) {
        throw std::invalid_argument("logical::sat::solver: luby_unit must be positive");
      }
      if (options.mode_interval == 0) {
        throw std::invalid_argument("logical::sat::solver: mode_interval must be positive");
      }
      max_learnts_ = options.first_reduce;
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
     * \brief Prevents `variable` from being eliminated by variable elimination until `melt(variable)`.
     *
     *        If `variable` was already eliminated, its eliminated clauses (and those of any eliminated variable they
     *        depend on) are restored immediately.
     * \param variable The variable; created if needed.
     * \throws std::length_error If `variable >= max_variables`.
     */
    constexpr void freeze(std::uint32_t variable)
    {
      reserve_var(variable);
      const std::uint32_t active {substitution_[variable].var()};
      frozen_[active] |= user_frozen_bit;
      if (ok_ && eliminated_[active] != 0) {
        restore_variables(std::span<const std::uint32_t> {&active, 1});
      }
    }

    /*!
     * \brief Shares learnt clauses through `exchange` from now on (see `clause_exchange`), or stops sharing.
     * \param exchange The exchange, or nullptr; it is not owned and must outlive its use by `solve`.
     * \param max_lbd  The largest LBD of a learnt clause sent (units are always sent).
     * \throws std::logic_error If `exchange` is not nullptr while the solver records a DRAT proof (received clauses
     *         are not in the proof).
     */
    constexpr void share(clause_exchange* exchange,
                         std::uint32_t    max_lbd = 2)
    {
      if (exchange != nullptr && options_.record_proof) {
        throw std::logic_error("logical::sat::solver::share: a DRAT proof cannot follow shared clauses");
      }
      exchange_  = exchange;
      share_lbd_ = max_lbd;
    }

    /*!
     * \brief Keeps `variable` on the trail for a `propagator`: frozen for good, and never replaced by an equivalent
     *        literal (it is the one kept, or with another observed variable, both stay).
     * \param variable The variable; created if needed.
     * \throws std::length_error If `variable >= max_variables`.
     * \throws std::logic_error If `variable` was already replaced by an equivalent literal.
     */
    constexpr void observe(std::uint32_t variable)
    {
      reserve_var(variable);
      if (substitution_[variable].var() != variable) {
        throw std::logic_error("logical::sat::solver::observe: the variable was replaced by an equivalent literal");
      }
      freeze(variable);
      frozen_[variable] |= observed_bit;
    }

    /*!
     * \brief Releases the explicit freeze on `variable` (variables frozen by an assumption or an incremental clause
     *        addition stay protected).
     * \param variable The variable; ignored if not yet created.
     */
    constexpr void melt(std::uint32_t variable) noexcept
    {
      if (variable < frozen_.size()) {
        frozen_[substitution_[variable].var()] &= static_cast<std::uint8_t>(~user_frozen_bit);
      }
    }

    /*!
     * \brief Whether `variable` is currently protected from variable elimination.
     * \param variable The variable.
     * \return `true` if `variable` is frozen (explicitly or automatically).
     */
    [[nodiscard]] constexpr bool is_frozen(std::uint32_t variable) const noexcept
    {
      if (variable >= frozen_.size()) {
        return false;
      }
      const std::uint32_t active {substitution_[variable].var()};
      return frozen_[active] != 0;
    }

    /*!
     * \brief Sets a solution phase: rephasing to the best phase uses it instead, so that an optimisation keeps
     *        searching near its best model; saved phases take it at once.
     * \param model One value per variable, the first `num_vars()` used (a shorter model leaves the rest alone).
     */
    constexpr void set_solution_phase(const std::vector<bool>& model)
    {
      const auto n {static_cast<std::uint32_t>(std::min<std::size_t>(model.size(), num_vars()))};
      solution_phase_.assign(num_vars(), 0);
      for (std::uint32_t v {0}; v < n; ++v) {
        const literal active {substitute_literal(literal::make(v, !model[v]))};
        solution_phase_[active.var()] = static_cast<std::uint8_t>(active.sign() ? 1U : 2U);
        phase_[active.var()]          = static_cast<std::uint8_t>(active.sign() ? 0U : 1U);
      }
    }

    /*!
     * \brief Adds a clause (at the root, between `solve` calls).
     *
     *        The clause is simplified first: duplicate literals merged, literals false at the root dropped; a
     *        tautology or a clause already satisfied at the root is not stored. Any eliminated variable mentioned by
     *        the clause is restored first; after a `solve` call, every variable in a newly added clause is frozen.
     * \param literals The clause; its variables are created if needed.
     * \return `false` if the solver is now known unsatisfiable (`okay()` is false), `true` otherwise.
     * \throws std::length_error If a literal's variable is not below `max_variables`.
     */
    constexpr bool add_clause(std::span<const literal> literals)
    {
      continued_ = false;
      for (const literal l : literals) {
        reserve_var(l.var());
      }
      if (!ok_) {
        return false;
      }
      if (!preprocessing() && !options_.inprocess) {
        scratch_.assign(literals.begin(), literals.end());
        std::ranges::sort(scratch_);
        const auto duplicates {std::ranges::unique(scratch_)};
        scratch_.erase(duplicates.begin(), duplicates.end());
        std::size_t kept      {0};
        for (std::size_t k {0}; k < scratch_.size(); ++k) {
          const literal l {scratch_[k]};
          if (values_[l.code] > 0 || (k + 1 < scratch_.size() && scratch_[k + 1] == ~l)) {
            return true;
          }
          if (values_[l.code] == 0) {
            scratch_[kept] = l;
            ++kept;
          }
        }
        const bool shortened {kept < scratch_.size()};
        scratch_.resize(kept);
        if (scratch_.empty()) {
          ok_ = false;
          log_addition(scratch_);
          return false;
        }
        if (shortened) {
          log_addition(scratch_);
        }
        if (scratch_.size() == 1) {
          assign(scratch_[0], no_clause);
          if (propagate() != no_clause) {
            ok_ = false;
            log_addition({});
            return false;
          }
          return true;
        }
        const std::uint32_t ref {allocate(scratch_, false, 0)};
        clauses_.push_back(ref);
        attach(ref);
        return true;
      }
      clause mapped(literals.begin(), literals.end());
      for (literal& l : mapped) {
        l = substitute_literal(l);
      }
      restore_literals(mapped);
      if (has_solved_) {
        for (const literal l : mapped) {
          frozen_[l.var()] |= auto_frozen_bit;
        }
      }
      return add_clause_raw(mapped);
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
      clauses_.reserve(clauses_.size() + formula.num_clauses());
      arena_.reserve(arena_.size() + (formula.num_clauses() * 6U));
      for (const clause& c : formula.clauses()) {
        add_clause(c);
      }
      return ok_;
    }

    /*!
     * \brief Adds the pseudo-Boolean constraint `sum coefficient_i * literal_i >= degree`, propagated natively.
     *
     *        The constraint is kept as such rather than encoded into clauses: its slack (the coefficients of its
     *        literals not yet false, less the degree) implies every unassigned literal whose coefficient exceeds it,
     *        and a negative slack is a conflict. The clause justifying such a step (the implied literal and enough of
     *        the literals false before it) is built only when conflict analysis reads it, so learning stays clausal.
     *        Terms with coefficient 0 are ignored, repeated literals and a literal with its negation are merged, and
     *        a coefficient above the degree counts as the degree. A clausal constraint becomes clauses instead: with
     *        `B` the literals that reach the degree alone, the clause `B` when the others sum below the degree, and
     *        `B or r` for each other literal `r` when they sum to it exactly. The variables of a native constraint
     *        are frozen, so preprocessing never eliminates them, and while native constraints exist equivalent
     *        literals are not substituted.
     * \param terms  Its (coefficient, literal) terms; their variables are created if needed.
     * \param degree Its degree.
     * \return `false` if the solver is now known unsatisfiable (`okay()` is false), `true` otherwise.
     * \throws std::logic_error If the solver records a DRAT proof, which cannot express the constraint.
     * \throws std::overflow_error If the coefficients of a variable, or all of them once capped at the degree, sum
     *         past `INT64_MAX`.
     * \throws std::length_error If a literal's variable is not below `max_variables`.
     */
    constexpr bool add_pb(std::span<const std::pair<std::uint64_t, literal>> terms,
                          std::uint64_t                                      degree)
    {
      return add_pb_row(terms, degree, nullptr);
    }

    /*!
     * \brief Adds `sum coefficient_i * literal_i >= degree` as a native constraint whose degree `raise_pb_degree`
     *        can raise later, as optimisation tightens an objective bound.
     *
     *        As `add_pb`, except that the constraint always stays native and its coefficients are not capped at the
     *        degree (a capped coefficient would be too small once the degree grows).
     * \param terms  Its (coefficient, literal) terms; their variables are created if needed.
     * \param degree Its degree.
     * \param id     Receives the constraint's identifier when the result is `true`.
     * \return `false` if the solver is now known unsatisfiable (`okay()` is false), `true` otherwise.
     * \throws std::logic_error If the solver records a DRAT proof.
     * \throws std::overflow_error If the coefficients sum past `INT64_MAX`.
     * \throws std::length_error If a literal's variable is not below `max_variables`.
     */
    constexpr bool add_pb_bound(std::span<const std::pair<std::uint64_t, literal>> terms,
                                std::uint64_t                                      degree,
                                std::uint32_t&                                     id)
    {
      return add_pb_row(terms, degree, &id);
    }

    /*!
     * \brief Raises the degree of a constraint added by `add_pb_bound` by `delta`, between searches.
     * \param id    The constraint, from `add_pb_bound`.
     * \param delta The increase of its degree.
     * \return `false` if the solver is now known unsatisfiable (`okay()` is false), `true` otherwise.
     */
    constexpr bool raise_pb_degree(std::uint32_t id,
                                   std::uint64_t delta)
    {
      if (!ok_) {
        return false;
      }
      continued_ = false;
      pb_row& row {pb_[id]};
      if (std::cmp_greater(delta, std::max<std::int64_t>(row.slack, 0))) {
        ok_ = false;
        return false;
      }
      row.degree += delta;
      row.slack  -= static_cast<std::int64_t>(delta);
      const auto        slack {static_cast<std::uint64_t>(row.slack)};
      const std::size_t end   {row.begin + row.size};
      for (std::size_t k {row.begin}; k < end && pb_coefs_[k] > slack; ++k) {
        const literal l {pb_lits_[k]};
        if (values_[l.code] == 0) {
          assign(l, pb_reason);
          pb_owner_[l.var()] = id;
          ++stats_.pb_propagations;
        }
      }
      if (propagate() != no_clause) {
        ok_ = false;
        return false;
      }
      return true;
    }

  private:

    //! \brief `add_pb`, or `add_pb_bound` when `bound_id` is set.
    constexpr bool add_pb_row(std::span<const std::pair<std::uint64_t, literal>> terms,
                              std::uint64_t                                      degree,
                              std::uint32_t*                                     bound_id)
    {
      if (options_.record_proof) {
        throw std::logic_error("logical::sat::solver::add_pb: a DRAT proof cannot express a pseudo-Boolean constraint");
      }
      continued_ = false;
      for (const auto& term : terms) {
        reserve_var(term.second.var());
      }
      std::vector<std::pair<std::uint64_t, literal>> net;
      clause                                         mapped;
      for (const auto& [coefficient, l] : terms) {
        if (coefficient != 0U) {
          mapped.push_back(substitute_literal(l));
          net.emplace_back(coefficient, mapped.back());
        }
      }
      restore_literals(mapped); // nothing when `ok_` is false; restoring may find the clauses unsatisfiable
      if (!ok_) {
        return false;
      }
      // Merge each variable's terms (`a x + b ~x = min(a, b) + |a - b| y`), then drop root-assigned literals.
      std::ranges::sort(net, {}, [](const auto& term) { return term.second.code; });
      std::uint64_t need {degree};
      std::size_t   kept {0};
      for (std::size_t i {0}; i < net.size();) {
        const std::uint32_t variable {net[i].second.var()};
        std::uint64_t       positive {0};
        std::uint64_t       negative {0};
        for (; i < net.size() && net[i].second.var() == variable; ++i) {
          std::uint64_t& sum {net[i].second.sign() ? negative : positive};
          if (net[i].first > std::uint64_t {std::numeric_limits<std::int64_t>::max()} - sum) {
            throw std::overflow_error("logical::sat::solver::add_pb: coefficient sum overflow");
          }
          sum += net[i].first;
        }
        frozen_[variable] |= auto_frozen_bit;
        if (bound_id != nullptr) {
          // A bound keeps both polarities and its true literals: folding them into the degree would lose what
          // exceeds it, which a later, higher degree needs.
          for (const literal side : {literal::positive(variable), literal::negative(variable)}) {
            const std::uint64_t c {side.sign() ? negative : positive};
            if (c != 0U && values_[side.code] >= 0) {
              net[kept] = {c, side};
              ++kept;
            }
          }
          continue;
        }
        const std::uint64_t common {std::min(positive, negative)};
        need -= std::min(need, common);
        const literal       l      {positive >= negative ? literal::positive(variable) : literal::negative(variable)};
        const std::uint64_t c      {positive >= negative ? positive - negative : negative - positive};
        if (c == 0U || values_[l.code] < 0) {
          continue;
        }
        if (values_[l.code] > 0) {
          need -= std::min(need, c);
          continue;
        }
        net[kept] = {c, l};
        ++kept;
      }
      net.resize(kept);
      if (need == 0U && bound_id == nullptr) {
        return true;
      }
      std::uint64_t total {0};
      std::uint64_t small {0}; // the coefficients below the degree
      for (auto& [coefficient, l] : net) {
        if (bound_id == nullptr) {
          coefficient = std::min(coefficient, need);
        }
        if (coefficient > std::uint64_t {std::numeric_limits<std::int64_t>::max()} - total) {
          throw std::overflow_error("logical::sat::solver::add_pb: coefficient sum overflow");
        }
        total += coefficient;
        small += coefficient < need ? coefficient : 0U;
      }
      if (total < need) {
        return add_clause(std::span<const literal> {});
      }
      if (small <= need && bound_id == nullptr) {
        // Clausal: with `B` the literals whose coefficient is the degree, the constraint is the clause `B` when the
        // others sum below the degree (they cannot reach it without `B`), and `B or r` for each other literal `r`
        // when they sum to it exactly (all of them are needed once `B` is false): `a + b + c + 3 ~y >= 3` is
        // `y -> a & b & c`.
        clause big;
        for (const auto& [coefficient, l] : net) {
          if (coefficient == need) {
            big.push_back(l);
          }
        }
        if (small < need) {
          return add_clause(big);
        }
        clause lits;
        for (const auto& [coefficient, l] : net) {
          if (coefficient < need) {
            lits.assign(big.begin(), big.end());
            lits.push_back(l);
            if (!add_clause(lits)) {
              return false;
            }
          }
        }
        return true;
      }
      std::ranges::sort(net, [](const auto& a,
                                const auto& b) {
                          return a.first != b.first ? a.first > b.first : a.second.code < b.second.code;
                        });
      if (pb_.empty()) {
        pb_occ_.resize(std::size_t {2} *num_vars());
        pb_owner_.resize(num_vars());
      }
      const auto id {static_cast<std::uint32_t>(pb_.size())};
      if (bound_id != nullptr) {
        *bound_id = id;
      }
      pb_.push_back(pb_row {.begin  = pb_lits_.size(),
                            .size   = net.size(),
                            .degree = need,
                            .total  = total,
                            .slack  = static_cast<std::int64_t>(total - need)});
      for (const auto& [coefficient, l] : net) {
        pb_coefs_.push_back(coefficient);
        pb_lits_.push_back(l);
        pb_occ_[l.code].push_back(pb_watch {.id = id, .coefficient = coefficient});
      }
      // A literal whose coefficient exceeds the slack already is implied at the root.
      for (const auto& [coefficient, l] : net) {
        if (coefficient <= total - need) {
          break;
        }
        if (values_[l.code] != 0) { // a bound's true literal
          continue;
        }
        assign(l, pb_reason);
        pb_owner_[l.var()] = id;
        ++stats_.pb_propagations;
      }
      if (propagate() != no_clause) {
        ok_ = false;
        return false;
      }
      return true;
    }

  public:

    //! \brief The number of native pseudo-Boolean constraints (`add_pb`).
    [[nodiscard]] constexpr std::size_t num_pb_constraints() const noexcept
    {
      return pb_.size();
    }

    /*!
     * \brief The literals implied by unit propagation from `assumptions` on the current clauses, at the root.
     *
     *        Nothing is learnt and the search state (phases, heuristics, proof) is left as it was. Assumptions are
     *        mapped as `solve` maps them: a variable merged with an equivalent one by preprocessing is assumed, and
     *        reported, through its representative; an eliminated variable is restored first.
     * \param assumptions Literals assumed true together.
     * \param implied     Receives every literal assigned by the propagation (assumptions included), in trail order.
     * \return `false` if the clauses are already unsatisfiable or the propagation reaches a conflict (then `implied`
     *         is unspecified), else `true`.
     * \throws std::length_error If an assumption's variable is not below `max_variables`.
     */
    constexpr bool propagate(std::span<const literal> assumptions,
                             std::vector<literal>&    implied)
    {
      std::vector<literal> mapped;
      mapped.reserve(assumptions.size());
      for (const literal l : assumptions) {
        reserve_var(l.var());
        mapped.push_back(substitute_literal(l));
      }
      restore_literals(mapped);
      if (!ok_) {
        return false;
      }
      const std::size_t root_trail      {trail_.size()};
      const std::size_t root_propagated {propagated_};
      const auto        restore_root = [&]() {
                                         pb_backtrack(root_trail);
                                         for (std::size_t k {trail_.size()}; k > root_trail; --k) {
                                           const literal       l {trail_[k - 1]};
                                           const std::uint32_t v {l.var()};
                                           values_[l.code]    = 0;
                                           values_[(~l).code] = 0;
                                           reason_[v]         = no_clause;
                                           level_[v]          = 0;
                                         }
                                         trail_.resize(root_trail);
                                         trail_limits_.clear();
                                         propagated_ = root_propagated;
                                       };
      for (const literal l : mapped) {
        if (values_[l.code] > 0) {
          continue;
        }
        if (values_[l.code] < 0) {
          restore_root();
          return false;
        }
        trail_limits_.push_back(static_cast<std::uint32_t>(trail_.size()));
        assign(l, no_clause);
        if (this->propagate() != no_clause) {
          restore_root();
          return false;
        }
      }
      implied.assign(trail_.begin() + static_cast<std::ptrdiff_t>(root_trail), trail_.end());
      restore_root();
      return true;
    }

    /*!
     * \brief Decides the clauses added so far, under `assumptions`, with an optional stop flag.
     *
     *        On `satisfiable`, `model()` holds a model that makes every assumption true. On `unsatisfiable`, `core()`
     *        holds a subset of the assumptions that, with the clauses, is already unsatisfiable (empty when the
     *        clauses alone are). On `unknown`, the budget ran out: the call stopped after its `max_conflicts`-th
     *        conflict (at least one); what was learnt is kept for the next call.
     * \param assumptions   Literals forced true for this call only; their variables are created if needed.
     * \param max_conflicts The conflict budget of this call, or `unlimited`.
     * \param stop          A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \return The answer.
     * \throws std::length_error If an assumption's variable is not below `max_variables`.
     */
    constexpr status solve(std::span<const literal> assumptions,
                           std::uint64_t            max_conflicts = unlimited,
                           stop_flag                stop          = nullptr)
    {
      return solve(assumptions, max_conflicts, stop, nullptr);
    }

    /*!
     * \brief Decides the clauses added so far under `assumptions`, consulting `external` during the search (see
     *        `propagator`), with a conflict budget and an optional stop flag; as the other `solve` otherwise.
     * \param assumptions   Literals forced true for this call only; their variables are created if needed.
     * \param max_conflicts The conflict budget of this call, or `unlimited`.
     * \param stop          A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \param external      The propagator, or nullptr; it is not kept past the call.
     * \return The answer.
     * \throws std::logic_error If a propagator is given while the solver records a DRAT proof (its lemmas need not be
     *         implied by the clauses), or returns an empty lemma.
     * \throws std::length_error If a lemma's or an assumption's variable is not below `num_vars()` (`max_variables`).
     */
    constexpr status solve(std::span<const literal> assumptions,
                           std::uint64_t            max_conflicts,
                           stop_flag                stop,
                           propagator*              external)
    {
      if (external != nullptr && options_.record_proof) {
        throw std::logic_error("logical::sat::solver::solve: a DRAT proof cannot follow an external propagator");
      }
      external_ = external;
      ++stats_.solves;
      model_.clear();
      core_.clear();
      for (const literal l : assumptions) {
        reserve_var(l.var());
        frozen_[substitution_[l.var()].var()] |= auto_frozen_bit;
      }
      assumptions_original_.assign(assumptions.begin(), assumptions.end());
      assumptions_.resize(assumptions.size());
      for (std::size_t k {0}; k < assumptions.size(); ++k) {
        assumptions_[k] = substitute_literal(assumptions[k]);
      }
      restore_literals(assumptions_);
      // A budget slice that returned `unknown` resumes with its per-query limits intact; a fresh query resets its
      // restart counters and sizes the learnt-clause cap to the formula so repeated solves stay cache-resident.
      if (!continued_) {
        ++queries_;
        solve_conflicts_         = 0;
        conflicts_since_restart_ = 0;
        luby_index_              = 0;
        // A fresh query also restarts the mode machinery: focused mode, the first interval, the stable mode's
        // reluctant-doubling restart counter and the diverse rephase schedule.
        stable_mode_            = false;
        mode_conflicts_start_   = stats_.conflicts;
        mode_interval_          = options_.mode_interval;
        randec_                 = 0;
        random_sequences_       = 0;
        next_randec_            = stats_.conflicts + randec_init;
        stable_luby_index_      = 0;
        rephase_count_          = 0;
        next_rephase_           = stats_.conflicts + rephase_interval_init;
        last_walk_search_ticks_ = stats_.search_ticks;
        std::ranges::fill(best_phase_, std::uint8_t {0});
        std::ranges::fill(target_phase_, std::uint8_t {0});
        best_trail_         = 0;
        best_dirty_trail_   = 0;
        target_trail_       = 0;
        target_dirty_trail_ = 0;
        const std::size_t cap {queries_ == 1
                               ? std::size_t {options_.first_reduce}
                               : std::min<std::size_t>(options_.first_reduce, std::max<std::size_t>(clauses_.size() / 2U, 256U))};
        // The growth earlier reductions gave the cap carries over, as Glucose's never-reset reduction schedule, up to
        // half the formula: a hard query is often followed by a harder one (MaxSAT refuting one soft clause after
        // another: judgment ja-maxham 00049, 480k conflicts to 239k at the 36th call), while small formulas keep the
        // cache-resident cap (incremental_200_solves unchanged).
        max_learnts_          = std::min(cap + learnt_growth_, std::max<std::size_t>(cap, clauses_.size() / 2U));
      }
      budget_end_ = (max_conflicts == unlimited || unlimited - stats_.conflicts <= max_conflicts)
                    ? unlimited
                    : stats_.conflicts + max_conflicts;
      status answer {status::unsatisfiable};
      if (ok_ && !preprocessed_ && preprocessing()) {
        preprocess();
      }
      if (ok_ && preprocessed_) {
        for (std::size_t k {0}; k < assumptions_original_.size(); ++k) {
          assumptions_[k]                 = substitute_literal(assumptions_original_[k]);
          frozen_[assumptions_[k].var()] |= auto_frozen_bit;
        }
        restore_literals(assumptions_);
      }
      has_solved_ = true;
      if (ok_) {
        answer = search(stop);
      }
      continued_ = (answer == status::unknown);
      if (answer == status::satisfiable) {
        model_.resize(num_vars());
        for (std::uint32_t v {0}; v < num_vars(); ++v) {
          model_[v] = values_[literal::positive(v).code] > 0;
        }
        reconstruct_model();
      }
      cancel_until(0);
      external_ = nullptr;
      return answer;
    }

    //! \brief The value of `l` on the current trail: 1 if true, -1 if false, 0 if unassigned (for a `propagator`).
    [[nodiscard]] constexpr int value(literal l) const
    {
      return values_.at(l.code);
    }

    //! \brief Whether every variable is assigned, the trail about to become a model (for a `propagator`).
    [[nodiscard]] constexpr bool complete() const noexcept
    {
      return complete_;
    }

    //! \brief The current trail, the assigned literals in order (for a `propagator`).
    [[nodiscard]] constexpr std::span<const literal> trail() const noexcept
    {
      return trail_;
    }

    /*!
     * \brief Decides the clauses added so far, under `assumptions`; initializer-list version.
     * \param assumptions   Literals forced true for this call only.
     * \param max_conflicts The conflict budget, or `unlimited`.
     * \param stop          A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \return The answer.
     */
    constexpr status solve(std::initializer_list<literal> assumptions,
                           std::uint64_t                  max_conflicts  = unlimited,
                           stop_flag                      stop           = nullptr)
    {
      return solve(std::span<const literal> {assumptions.begin(), assumptions.size()}, max_conflicts, stop);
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
    // Literals 0 and 1 are the watched ones; in a non-binary reason clause, literal 0 is the implied literal.
    // Binary clauses live in dedicated watch lists so propagation never visits the arena or rewrites watchers for them.
    // ------------------------------------------------------------------------------------------------------------

    //! \brief Whether `x` is a usable decay: in [1/2, 1) (a NaN is not). Below one half, the increments would outgrow
    //!        what one rescaling brings back within a float clause activity.
    [[nodiscard]] static constexpr bool valid_decay(double x) noexcept
    {
      return x >= 0.5 && x < 1.0;
    }

    static constexpr std::uint32_t no_clause        {~std::uint32_t {0}};
    //! \brief The reason of a literal implied by a pseudo-Boolean constraint (`pb_owner_` names it); its clause is
    //!        built on demand by `reason_codes`.
    static constexpr std::uint32_t pb_reason        {~std::uint32_t {0} - 1U};
    //! \brief The conflict `propagate` returns when the pseudo-Boolean constraint `pb_conflict_` is falsified.
    static constexpr std::uint32_t pb_conflict      {~std::uint32_t {0} - 2U};
    static constexpr std::uint32_t no_var           {~std::uint32_t {0}};
    static constexpr std::uint32_t not_in_heap      {~std::uint32_t {0}};
    static constexpr std::uint32_t header_words     {3};
    static constexpr std::uint32_t learnt_flag      {1U};
    static constexpr std::uint32_t deleted_flag     {2U};
    static constexpr std::uint32_t relocated_flag   {4U};
    static constexpr std::uint32_t used_shift       {3U};
    static constexpr std::uint32_t used_mask        {3U << used_shift};
    static constexpr std::uint32_t used_one         {1U << used_shift};
    static constexpr std::uint32_t used_two         {2U << used_shift};
    static constexpr std::uint32_t vivified_flag    {32U};
    static constexpr std::uint32_t header_flag_mask {63U};
    static constexpr std::uint32_t lbd_shift        {6U};
    static constexpr std::size_t   lemma_lbd_cap    {1000U}; //!< The LBD given a lemma, at most.
    static constexpr std::uint8_t  user_frozen_bit  {1U};
    static constexpr std::uint8_t  auto_frozen_bit  {2U};
    static constexpr std::uint8_t  observed_bit     {4U};

    // Mode alternation (Kissat/CaDiCaL-style focused and stable modes): balanced focused/stable segments doubling
    // after each pair so both modes get equal conflict budgets (capped at 2^20 conflicts), reluctant-doubling (Luby)
    // restarts in stable mode with base unit 1024 (Kissat/CaDiCaL's standard stable period), and diverse rephasing on
    // an arithmetic schedule starting at 1000 conflicts (growing by 1000 per rephase so early SAT dives rephase
    // promptly without thrashing long UNSAT searches). Stable rephasing also interleaves a bounded ProbSAT walk,
    // budgeted from recent search ticks at 50 per mille (Kissat's default walkeffort).
    static constexpr std::uint64_t mode_interval_max     {std::uint64_t {1} << 20U};
    static constexpr std::uint64_t stable_period_init    {1024};
    static constexpr std::uint64_t rephase_interval_init {1000};
    static constexpr std::uint64_t walk_effort_per_mille {50};
    static constexpr std::uint64_t walk_seed             {0x9E3779B97F4A7C15ULL};
    static constexpr std::uint64_t randec_init           {500};
    static constexpr std::uint64_t randec_interval       {500};
    static constexpr std::uint64_t randec_length         {10};
    static constexpr std::uint32_t randec_draw_attempts  {64};
    //! \brief Learnt clauses with LBD above this form the local tier, reduced by activity; at or below it they form
    //!        tier 2, kept for two reductions after each conflict use (Oh 2015 / CaDiCaL / Kissat standard bound 6).
    static constexpr std::uint32_t tier2_max_lbd         {6};
    //! \brief Learnt clauses vivified at stable-mode entries: restricted to core and tier-2 clauses (LBD <= 6) of
    //!        bounded width so vivification invests effort only in clauses retained across reductions.
    static constexpr std::uint32_t learn_vivify_max_lbd  {6};
    static constexpr std::uint32_t learn_vivify_max_size {64};

    //! \brief One eliminated clause on the reconstruction stack, with the eliminated literal that witnesses it.
    struct extend_entry
    {
      literal witness    {};
      clause  lits;
      bool    equivalent {false};
    };

    //! \brief One entry of a literal's occurrence list during subsumption / BVE, carrying the clause's signature.
    struct occ_entry
    {
      std::uint64_t sig  {0};
      std::uint32_t ref  {0};
      std::uint32_t size {0};
    };
    struct vmtf_rank
    {
      std::uint32_t var   {0};
      std::uint64_t stamp {0};
    };

    enum class congruence_gate_kind : std::uint8_t
    {
      and_gate,
      xor_gate,
      ite_gate,
    };

    struct congruence_gate
    {
      congruence_gate_kind kind      {congruence_gate_kind::and_gate};
      literal              output    {};
      std::vector<literal> inputs;
      literal              condition {};      //!< The condition of the ITE this gate was extracted as, if any.
      bool                 from_ite  {false}; //!< Whether it was: its lemmas then split on `condition`.
    };

    //! \brief A binary clause watching a literal: when the watched literal is false, `implied` must hold.
    struct bin_watcher
    {
      literal       implied {};
      std::uint32_t ref     {0};
    };

    //! \brief A clause of length >= 3 watching a literal; `blocker` is another literal of it, checked before the arena.
    struct watcher
    {
      std::uint32_t ref     {0};
      literal       blocker {};
    };

    [[nodiscard]] constexpr std::uint32_t size_of(std::uint32_t c) const
    {
      return arena_[c];
    }

    [[nodiscard]] constexpr bool is_learnt(std::uint32_t c) const
    {
      return (arena_[c + 1] & learnt_flag) != 0;
    }

    [[nodiscard]] constexpr bool is_deleted(std::uint32_t c) const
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
      arena_[c + 1] = (arena_[c + 1] & header_flag_mask) | (lbd << lbd_shift);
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

    //! \brief Maps a literal through the cumulative equivalent-literal substitutions.
    [[nodiscard]] constexpr literal substitute_literal(literal l) const noexcept
    {
      const literal mapped {substitution_[l.var()]};
      return literal {mapped.code ^ (l.code & 1U)};
    }

    //! \brief The literals of clause `c`, as a new vector.
    [[nodiscard]] constexpr clause literals_of(std::uint32_t c) const
    {
      const std::uint32_t        size  {arena_[c]};
      const std::uint32_t* const lits  {arena_.data() + c + header_words};
      clause                     out(size);
      for (std::uint32_t k {0}; k < size; ++k) {
        out[k] = literal {lits[k]};
      }
      return out;
    }

    [[nodiscard]] constexpr std::uint32_t allocate(const clause& c,
                                                   bool          learnt,
                                                   std::uint32_t lbd)
    {
      const std::uint32_t ref {detail::arena_offset(arena_.size(), header_words + c.size())};
      arena_.push_back(static_cast<std::uint32_t>(c.size()));
      arena_.push_back((learnt ? (learnt_flag | used_one) : 0U) | (lbd << lbd_shift));
      arena_.push_back(std::bit_cast<std::uint32_t>(0.0F));
      for (const literal l : c) {
        arena_.push_back(l.code);
      }
      return ref;
    }

    constexpr void attach(std::uint32_t c)
    {
      if (size_of(c) == 2) {
        bin_watches_[lit(c, 0).code].push_back(bin_watcher {.implied = lit(c, 1), .ref = c});
        bin_watches_[lit(c, 1).code].push_back(bin_watcher {.implied = lit(c, 0), .ref = c});
        return;
      }
      watches_[lit(c, 0).code].push_back(watcher {.ref = c, .blocker = lit(c, 1)});
      watches_[lit(c, 1).code].push_back(watcher {.ref = c, .blocker = lit(c, 0)});
    }

    //! \brief Marks `c` deleted (its watchers go at the next watch sweep) and logs the deletion.
    constexpr void remove_clause(std::uint32_t c)
    {
      if (options_.record_proof) {
        proof_.push_back(proof_step {.deletion = true, .literals = literals_of(c)});
      }
      arena_[c + 1] |= deleted_flag;
      wasted_       += header_words + size_of(c);
    }

    //! \brief Marks an eliminated irredundant clause deleted in the arena without logging a proof deletion (keeping it
    //!        live in the RUP proof in case incremental solving later restores it from the reconstruction stack).
    constexpr void detach_eliminated(std::uint32_t c)
    {
      arena_[c + 1] |= deleted_flag;
      wasted_       += header_words + size_of(c);
    }

    //! \brief Whether non-binary clause `c` is the reason of its implied literal `lit(c, 0)`.
    [[nodiscard]] constexpr bool locked(std::uint32_t c) const
    {
      const literal l {lit(c, 0)};
      return values_[l.code] > 0 && reason_[l.var()] == c;
    }

    //! \brief Records the two watched literals of a deleted clause in `scratch_vars_` (deduplicated via `lit_marks_`).
    constexpr void mark_dirty_watches(std::uint32_t c)
    {
      std::uint8_t* const marks {lit_marks_.data()};
      for (std::uint32_t k {0}; k < 2U; ++k) {
        const std::uint32_t code {lit(c, k).code};
        if (marks[code] == 0) {
          marks[code] = 1;
          scratch_vars_.push_back(code);
        }
      }
    }

    //! \brief Sweeps deleted long watchers only from the literals collected in `scratch_vars_`.
    constexpr void sweep_dirty_long_watches()
    {
      std::uint8_t* const marks {lit_marks_.data()};
      for (const std::uint32_t code : scratch_vars_) {
        marks[code] = 0;
        std::erase_if(watches_[code], [this](const watcher& w) { return is_deleted(w.ref); });
      }
      scratch_vars_.clear();
    }

    //! \brief Sweeps deleted long and binary watchers only from the literals collected in `scratch_vars_`.
    constexpr void sweep_dirty_all_watches()
    {
      std::uint8_t* const marks {lit_marks_.data()};
      for (const std::uint32_t code : scratch_vars_) {
        marks[code] = 0;
        std::erase_if(watches_[code], [this](const watcher& w) { return is_deleted(w.ref); });
        std::erase_if(bin_watches_[code], [this](const bin_watcher& w) { return is_deleted(w.ref); });
      }
      scratch_vars_.clear();
    }

    constexpr void sweep_long_watches()
    {
      for (std::vector<watcher>& list : watches_) {
        std::erase_if(list, [this](const watcher& w) { return is_deleted(w.ref); });
      }
    }

    constexpr void sweep_all_watches()
    {
      sweep_long_watches();
      for (std::vector<bin_watcher>& list : bin_watches_) {
        std::erase_if(list, [this](const bin_watcher& w) { return is_deleted(w.ref); });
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
      for (std::vector<bin_watcher>& list : bin_watches_) {
        for (bin_watcher& w : list) {
          relocate(w.ref);
        }
      }
      for (std::vector<watcher>& list : watches_) {
        for (watcher& w : list) {
          relocate(w.ref);
        }
      }
      for (const literal l : trail_) {
        std::uint32_t& r {reason_[l.var()]}; // a reason is locked, never deleted
        if (r < pb_conflict) {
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
    // Assignment, trail, EVSIDS heap and focused-mode VMTF queue.
    // ------------------------------------------------------------------------------------------------------------

    [[nodiscard]] constexpr std::uint32_t decision_level() const noexcept
    {
      return static_cast<std::uint32_t>(trail_limits_.size());
    }

    //! \brief Creates the variables up to `v` and reserves `trail_` so propagation never reallocates it.
    constexpr void reserve_var(std::uint32_t v)
    {
      if (v >= max_variables) {
        throw std::length_error("logical::sat::solver: too many variables");
      }
      while (num_vars() <= v) {
        const std::uint32_t fresh {num_vars()};
        level_.push_back(0);
        reason_.push_back(no_clause);
        trail_pos_.push_back(0);
        if (options_.seed == 0) {
          activity_.push_back(0.0);
          phase_.push_back(0);
        }
        else {
          // A tie-breaking activity far below one bump, and a polarity, both a pure function of the seed and the
          // variable.
          splitmix64          draw {options_.seed ^ (std::uint64_t {fresh} *0x9E3779B97F4A7C15ULL)};
          const std::uint64_t bits {draw.next()};
          activity_.push_back(static_cast<double>(bits >> 11U) * 0x1.0p-73);
          phase_.push_back(static_cast<std::uint8_t>(bits & 1U));
        }
        best_phase_.push_back(0);
        target_phase_.push_back(0);
        seen_.push_back(0);
        frozen_.push_back(0);
        eliminated_.push_back(0);
        substitution_.push_back(literal::positive(fresh));
        values_.push_back(0);
        values_.push_back(0);
        lit_marks_.push_back(0);
        lit_marks_.push_back(0);
        bin_watches_.emplace_back();
        bin_watches_.emplace_back();
        watches_.emplace_back();
        watches_.emplace_back();
        heap_position_.push_back(not_in_heap);
        heap_insert(fresh);
        vmtf_prev_.push_back(no_var);
        vmtf_next_.push_back(no_var);
        vmtf_stamp_.push_back(0);
        vmtf_enqueue(fresh);
      }
      // Geometric growth: an exact `reserve(num_vars())` reallocated, and copied the whole trail, at every new
      // variable, quadratic when encodings create many variables after level-0 units.
      if (trail_.capacity() < num_vars()) {
        trail_.reserve(std::max<std::size_t>(num_vars(), 2U * trail_.capacity()));
      }
      if (!pb_.empty()) {
        pb_occ_.resize(std::size_t {2} *num_vars());
        pb_owner_.resize(num_vars());
      }
    }

    constexpr void assign(literal       l,
                          std::uint32_t reason)
    {
      values_[l.code]     = 1;
      values_[(~l).code]  = -1;
      level_[l.var()]     = decision_level();
      reason_[l.var()]    = reason;
      trail_pos_[l.var()] = static_cast<std::uint32_t>(trail_.size());
      trail_.push_back(l);
    }

    constexpr void cancel_until(std::uint32_t level)
    {
      if (decision_level() <= level) {
        return;
      }
      const std::uint32_t  start   {trail_limits_[level]};
      pb_backtrack(start);
      std::int8_t* const   values  {values_.data()};
      std::uint32_t* const reasons {reason_.data()};
      const literal* const trail   {trail_.data()};
      for (std::size_t k {trail_.size()}; k > start; --k) {
        const literal       l {trail[k - 1]};
        const std::uint32_t v {l.var()};
        values[l.code]    = 0;
        values[(~l).code] = 0;
        reasons[v]        = no_clause;
        phase_[v]         = static_cast<std::uint8_t>(!l.sign());
        if (heap_position_[v] == not_in_heap) {
          heap_insert(v);
        }
        vmtf_reconsider_unassigned(v);
      }
      trail_.resize(start);
      trail_limits_.resize(level);
      propagated_         = start;
      if (external_ != nullptr) {
        external_->backtrack(start);
      }
      target_dirty_trail_ = std::min(target_dirty_trail_, std::size_t {start});
      best_dirty_trail_   = std::min(best_dirty_trail_, std::size_t {start});
    }

    //! \brief Backtracks to level 0 after a speculative probe or vivification pass without disturbing saved phases.
    constexpr void cancel_speculative()
    {
      const std::uint32_t  start   {trail_limits_[0]};
      pb_backtrack(start);
      std::int8_t* const   values  {values_.data()};
      std::uint32_t* const reasons {reason_.data()};
      const literal* const trail   {trail_.data()};
      for (std::size_t k {trail_.size()}; k > start; --k) {
        const literal       l {trail[k - 1]};
        const std::uint32_t v {l.var()};
        values[l.code]    = 0;
        values[(~l).code] = 0;
        reasons[v]        = no_clause;
        vmtf_reconsider_unassigned(v);
      }
      trail_.resize(start);
      trail_limits_.clear();
      propagated_ = start;
    }

    constexpr void vmtf_update_search(std::uint32_t v)
    {
      vmtf_search_idx_   = v;
      vmtf_search_stamp_ = vmtf_stamp_[v];
    }

    constexpr void vmtf_enqueue(std::uint32_t v)
    {
      vmtf_prev_[v] = vmtf_last_;
      vmtf_next_[v] = no_var;
      if (vmtf_last_ == no_var) {
        vmtf_first_ = v;
      }
      else {
        vmtf_next_[vmtf_last_] = v;
      }
      vmtf_last_     = v;
      vmtf_stamp_[v] = ++vmtf_stamp_counter_;
      vmtf_update_search(v);
    }

    constexpr void vmtf_move_to_front(std::uint32_t v)
    {
      const std::uint32_t prev     {vmtf_prev_[v]};
      const std::uint32_t next     {vmtf_next_[v]};
      if (next == no_var) {
        return;
      }
      if (vmtf_search_idx_ == v && prev != no_var) {
        vmtf_update_search(prev);
      }
      if (prev == no_var) {
        vmtf_first_ = next;
      }
      else {
        vmtf_next_[prev] = next;
      }
      vmtf_prev_[next] = prev;
      const std::uint32_t tail {vmtf_last_};
      vmtf_prev_[v]    = tail;
      vmtf_next_[v]    = no_var;
      vmtf_next_[tail] = v;
      vmtf_last_       = v;
      vmtf_stamp_[v]   = ++vmtf_stamp_counter_;
    }

    constexpr void vmtf_reconsider_unassigned(std::uint32_t v)
    {
      if (!is_branchable(v)) {
        return;
      }
      if (vmtf_stamp_[v] > vmtf_search_stamp_) {
        vmtf_update_search(v);
      }
    }

    [[nodiscard]] constexpr std::uint32_t vmtf_last_branchable() const noexcept
    {
      // Every enqueue moves the search index, so it is `no_var` only while the queue is empty.
      std::uint32_t v {vmtf_search_idx_};
      while (v != no_var && !is_branchable(v)) {
        v = vmtf_prev_[v];
      }
      return v;
    }

    [[nodiscard]] constexpr bool focused_mode_uses_vmtf() const noexcept
    {
      return options_.vmtf && modes_active() && !stable_mode_;
    }

    [[nodiscard]] constexpr std::uint64_t next_random_u64() noexcept
    {
      std::uint64_t x {rand_state_};
      x          ^= x << 13U;
      x          ^= x >> 7U;
      x          ^= x << 17U;
      rand_state_ = x;
      return x;
    }

    [[nodiscard]] constexpr bool should_start_randec_sequence() const noexcept
    {
      if (!options_.randec || randec_ != 0) {
        return false;
      }
      if (decision_level() > assumptions_.size() + 1U) {
        return false;
      }
      return stats_.conflicts >= next_randec_;
    }

    constexpr void start_randec_sequence()
    {
      ++random_sequences_;
      ++stats_.random_sequences;
      const double scale {detail::logn(random_sequences_)};
      randec_      = std::max<std::uint64_t>(1U, static_cast<std::uint64_t>(static_cast<double>(randec_length) * scale));
      next_randec_ = stats_.conflicts + static_cast<std::uint64_t>(static_cast<double>(randec_interval) * scale);
    }

    [[nodiscard]] constexpr bool pick_randec_branch(literal& out)
    {
      const std::uint32_t count {num_vars()};
      for (std::uint32_t attempts {0}; attempts < randec_draw_attempts; ++attempts) {
        const std::uint32_t v {static_cast<std::uint32_t>(next_random_u64() % count)};
        if (!is_branchable(v)) {
          continue;
        }
        out = literal::make(v, phase_[v] == 0U);
        ++stats_.random_decisions;
        return true;
      }
      const std::uint32_t v {vmtf_last_branchable()};
      if (v == no_var) {
        return false;
      }
      vmtf_update_search(v);
      out = literal::make(v, phase_[v] == 0U);
      return true;
    }

    constexpr void move_analyzed_to_vmtf_front()
    {
      vmtf_ranks_.clear();
      vmtf_ranks_.reserve(analyzed_vars_.size());
      for (const std::uint32_t v : analyzed_vars_) {
        vmtf_ranks_.push_back(vmtf_rank {.var = v, .stamp = vmtf_stamp_[v]});
      }
      std::ranges::sort(vmtf_ranks_, [](const vmtf_rank& a, const vmtf_rank& b) {
                          return a.stamp < b.stamp;
                        });
      for (const vmtf_rank& rank : vmtf_ranks_) {
        vmtf_move_to_front(rank.var);
      }
      vmtf_move_to_front(vmtf_last_);
      analyzed_vars_.clear();
    }

    constexpr void heap_up(std::uint32_t i)
    {
      const std::uint32_t  v    {heap_[i]};
      const double         act  {activity_[v]};
      std::uint32_t* const heap {heap_.data()};
      std::uint32_t* const pos  {heap_position_.data()};
      const double* const  acts {activity_.data()};
      while (i > 0) {
        const std::uint32_t parent {(i - 1) >> 1U};
        const std::uint32_t pv     {heap[parent]};
        if (!(act > acts[pv])) {
          break;
        }
        heap[i] = pv;
        pos[pv] = i;
        i       = parent;
      }
      heap[i] = v;
      pos[v]  = i;
    }

    constexpr void heap_down(std::uint32_t i)
    {
      const std::uint32_t  v    {heap_[i]};
      const double         act  {activity_[v]};
      const auto           size {static_cast<std::uint32_t>(heap_.size())};
      std::uint32_t* const heap {heap_.data()};
      std::uint32_t* const pos  {heap_position_.data()};
      const double* const  acts {activity_.data()};
      while (true) {
        std::uint32_t child {(2 * i) + 1};
        if (child >= size) {
          break;
        }
        if (child + 1 < size && acts[heap[child + 1]] > acts[heap[child]]) {
          ++child;
        }
        const std::uint32_t cv {heap[child]};
        if (!(acts[cv] > act)) {
          break;
        }
        heap[i] = cv;
        pos[cv] = i;
        i       = child;
      }
      heap[i] = v;
      pos[v]  = i;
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
      arena_[c + 1] = (arena_[c + 1] & ~used_mask) | (options_.tiers ? used_two : used_one);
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
    //! \brief Unit propagation over the clauses and the native pseudo-Boolean constraints, clauses first: the
    //!        conflict met (`pb_conflict` for a pseudo-Boolean one), or `no_clause` at the fixpoint.
    constexpr std::uint32_t propagate()
    {
      for (;;) {
        const std::uint32_t conflict {propagate_clauses()};
        if (conflict != no_clause || pb_propagated_ == trail_.size()) {
          return conflict;
        }
        if (pb_.empty()) {
          pb_propagated_ = trail_.size();
          return no_clause;
        }
        if (!pb_propagate_one()) {
          propagated_ = trail_.size();
          return pb_conflict;
        }
      }
    }

    //! \brief Updates the slacks of the pseudo-Boolean constraints over the next literal of the trail that they have
    //!        not seen, implying the literals whose coefficients exceed a slack. Every slack is updated, even after
    //!        a conflict, so `pb_backtrack` can undo the literal as a whole.
    //! \return `false` on a conflict, the falsified constraint in `pb_conflict_`.
    constexpr bool pb_propagate_one()
    {
      const literal false_lit {~trail_[pb_propagated_]};
      ++pb_propagated_;
      bool consistent         {true};
      for (const pb_watch& w : pb_occ_[false_lit.code]) {
        pb_row& row {pb_[w.id]};
        row.slack -= static_cast<std::int64_t>(w.coefficient);
        if (!consistent) {
          continue;
        }
        if (row.slack < 0) {
          consistent   = false;
          pb_conflict_ = w.id;
          ++stats_.pb_conflicts;
          continue;
        }
        const auto        slack {static_cast<std::uint64_t>(row.slack)};
        const std::size_t end   {row.begin + row.size};
        for (std::size_t k {row.begin}; k < end && pb_coefs_[k] > slack; ++k) {
          const literal l {pb_lits_[k]};
          if (values_[l.code] == 0) {
            assign(l, pb_reason);
            pb_owner_[l.var()] = w.id;
            ++stats_.pb_propagations;
          }
        }
      }
      return consistent;
    }

    //! \brief Gives back to the pseudo-Boolean slacks the trail literals from `start` on that they have seen.
    constexpr void pb_backtrack(std::size_t start)
    {
      if (pb_propagated_ <= start) {
        return;
      }
      // Without constraints, `propagate` skips the slacks over the whole trail and `pb_occ_` is not sized.
      for (std::size_t k {pb_.empty() ? start : pb_propagated_}; k > start; --k) {
        for (const pb_watch& w : pb_occ_[(~trail_[k - 1]).code]) {
          pb_[w.id].slack += static_cast<std::int64_t>(w.coefficient);
        }
      }
      pb_propagated_ = start;
    }

    //! \brief The clause explaining a step of pseudo-Boolean constraint `id`, in `pb_explanation_`: the literal of
    //!        `implied` (its true literal, first) and literals false before it whose coefficients exceed the slack
    //!        the constraint has with all its literals open, less the implied coefficient; for a conflict
    //!        (`implied == no_var`), false literals exceeding that slack. Largest coefficients first, so the clause
    //!        is short. Such literals exist: they were false when the step was taken.
    constexpr void pb_explain(std::uint32_t id,
                              std::uint32_t implied)
    {
      const pb_row& row    {pb_[id]};
      pb_explanation_.clear();
      std::uint64_t excess {row.total - row.degree};
      std::size_t   before {trail_.size()};
      if (implied != no_var) {
        before = trail_pos_[implied];
        std::size_t k {row.begin};
        while (pb_lits_[k].var() != implied) {
          ++k;
        }
        pb_explanation_.push_back(pb_lits_[k].code);
        // A literal implied at a decision level was not implied at the root: its coefficient is within the slack.
        excess -= pb_coefs_[k];
      }
      std::uint64_t sum {0};
      std::size_t   k   {row.begin};
      for (; sum <= excess; ++k) {
        const literal u {pb_lits_[k]};
        if (values_[u.code] < 0 && trail_pos_[u.var()] < before) {
          pb_explanation_.push_back(u.code);
          sum += pb_coefs_[k];
        }
      }
      pb_explain_work_ = k - row.begin;
    }

    //! \brief The literal codes of reason or conflict `c` of variable `v`: an arena clause, or the explanation of a
    //!        pseudo-Boolean step (`pb_reason`, `pb_conflict`), valid until the next explanation.
    [[nodiscard]] constexpr std::span<const std::uint32_t> reason_codes(std::uint32_t c,
                                                                        std::uint32_t v)
    {
      if (c < pb_conflict) {
        return {arena_.data() + c + header_words, arena_[c]};
      }
      pb_explain(c == pb_reason ? pb_owner_[v] : pb_conflict_, c == pb_reason ? v : no_var);
      return pb_explanation_;
    }

    constexpr std::uint32_t propagate_clauses()
    {
      // `arena_`, `values_`, `bin_watches_` and `watches_` never reallocate here, and a moved watcher always lands on
      // `cand_code != false_lit.code` (`values[cand_code] >= 0` vs `values[false_lit.code] == -1`), so `wdata` stays
      // valid across `watches[cand_code].push_back`. Hoisting the data pointers keeps them in registers.
      std::uint32_t* const                  arena       {arena_.data()};
      const std::int8_t* const              values      {values_.data()};
      const std::vector<bin_watcher>* const bin_watches {bin_watches_.data()};
      std::vector<watcher>* const           watches     {watches_.data()};

      while (propagated_ < trail_.size()) {
        const literal false_lit {~trail_[propagated_]};
        ++propagated_;
        ++stats_.propagations;
        const std::vector<bin_watcher>& blist {bin_watches[false_lit.code]};
        ++stats_.search_ticks;
        const bin_watcher* const        bdata {blist.data()};
        const std::size_t               bend  {blist.size()};
        for (std::size_t bi {0}; bi < bend; ++bi) {
          const bin_watcher bw  {bdata[bi]};
          const std::int8_t val {values[bw.implied.code]};
          if (val < 0) {
            propagated_ = trail_.size();
            return bw.ref;
          }
          if (val == 0) {
            assign(bw.implied, bw.ref);
          }
        }

        std::vector<watcher>& list     {watches[false_lit.code]};
        ++stats_.search_ticks;
        watcher* const        wdata    {list.data()};
        std::size_t           i        {0};
        std::size_t           j        {0};
        const std::size_t     end      {list.size()};
        std::uint32_t         conflict {no_clause};
        while (i < end) {
          const watcher w {wdata[i]};
          if (values[w.blocker.code] > 0) {
            wdata[j++] = w;
            ++i;
            continue;
          }
          const std::uint32_t c    {w.ref};
          ++stats_.search_ticks;
          std::uint32_t*      lits {arena + c + header_words};
          if (lits[0] == false_lit.code) {
            lits[0] = lits[1];
            lits[1] = false_lit.code;
          }
          ++i;
          const literal first {lits[0]};
          const watcher kept  {.ref = c, .blocker = first};
          if (first != w.blocker && values[first.code] > 0) {
            wdata[j++] = kept;
            continue;
          }
          bool                moved {false};
          const std::uint32_t size  {arena[c]};
          for (std::uint32_t k {2}; k < size; ++k) {
            const std::uint32_t cand_code {lits[k]};
            ++stats_.search_ticks;
            if (values[cand_code] >= 0) {
              lits[1] = cand_code;
              lits[k] = false_lit.code;
              watches[cand_code].push_back(kept);
              moved = true;
              break;
            }
          }
          if (moved) {
            continue;
          }
          wdata[j++] = kept;
          if (values[first.code] < 0) {
            conflict = c;
            break;
          }
          assign(first, c);
        }
        while (i < end) {
          wdata[j++] = wdata[i++];
        }
        list.resize(j);
        if (conflict != no_clause) {
          propagated_ = trail_.size();
          return conflict;
        }
      }
      return no_clause;
    }

    //! \brief The number of distinct decision levels among `lits` (the literal block distance).
    template <typename Range>
    [[nodiscard]] constexpr std::uint32_t block_distance(const Range& lits)
    {
      ++stamp_;
      std::uint32_t        distance {0};
      const std::uint32_t* levels   {level_.data()};
      std::uint64_t*       stamps   {level_stamps_.data()};
      for (const literal l : lits) {
        const std::uint32_t level {levels[l.var()]};
        if (stamps[level] != stamp_) {
          stamps[level] = stamp_;
          ++distance;
        }
      }
      return distance;
    }

    //! \brief The literal block distance of `c`, stopping as soon as it reaches `limit`.
    [[nodiscard]] constexpr std::uint32_t clause_block_distance(std::uint32_t c,
                                                                std::uint32_t limit)
    {
      ++stamp_;
      std::uint32_t        distance {0};
      const std::uint32_t* lits     {arena_.data() + c + header_words};
      const std::uint32_t  size     {arena_[c]};
      const std::uint32_t* levels   {level_.data()};
      std::uint64_t*       stamps   {level_stamps_.data()};
      for (std::uint32_t k {0}; k < size; ++k) {
        const std::uint32_t level {levels[literal {lits[k]}.var()]};
        if (stamps[level] != stamp_) {
          stamps[level] = stamp_;
          ++distance;
          if (distance >= limit) {
            break;
          }
        }
      }
      return distance;
    }

    [[nodiscard]] static constexpr std::uint32_t abstract_level(std::uint32_t level) noexcept
    {
      return std::uint32_t {1} << (level & 31U);
    }

    /*!
     * \brief Whether `p` (false, with a reason, already marked `seen`) is implied by the other literals of `learnt_`.
     *
     *        A depth-first search over reasons. A literal whose reason literals are all in the clause or implied is
     *        marked implied (`seen` 1); when the search fails, the literals on the failing path (each has a reason
     *        literal that is neither) are marked poisoned (`seen` 2), so later searches fail on them at once instead
     *        of exploring them again; the implied marks of a failed search are dropped, which keeps reason-side
     *        bumping as it was without the memo. The marks are cleared with `to_clear_`. Reason literals are copied to
     *        `minimise_codes_`, since a pseudo-Boolean explanation is rebuilt in a shared buffer.
     */
    [[nodiscard]] constexpr bool redundant(literal       p,
                                           std::uint32_t levels)
    {
      const std::uint32_t* reasons {reason_.data()};
      const std::uint32_t* lvls    {level_.data()};
      std::uint8_t*        seen    {seen_.data()};
      const std::size_t    top     {to_clear_.size()};
      minimise_frames_.clear();
      minimise_codes_.clear();
      const auto open = [&](literal q) {
                          const std::span<const std::uint32_t> codes {reason_codes(reasons[q.var()], q.var())};
                          if (reasons[q.var()] == pb_reason) {
                            pb_minimise_budget_ -= std::min(pb_minimise_budget_, pb_explain_work_);
                          }
                          const std::size_t begin {minimise_codes_.size()};
                          minimise_codes_.insert(minimise_codes_.end(), codes.begin(), codes.end());
                          minimise_frames_.push_back(minimise_frame {.lit = q, .begin = begin, .next = begin});
                        };
      open(p);
      while (!minimise_frames_.empty()) {
        minimise_frame& frame {minimise_frames_.back()};
        if (frame.next == minimise_codes_.size()) { // every reason literal is in the clause or implied
          if (minimise_frames_.size() > 1) {
            seen[frame.lit.var()] = 1;
            to_clear_.push_back(frame.lit);
          }
          minimise_codes_.resize(frame.begin); // the top frame's codes run to the end of the buffer
          minimise_frames_.pop_back();
          continue;
        }
        const literal       l {minimise_codes_[frame.next]};
        const std::uint32_t v {l.var()};
        ++frame.next;
        if (seen[v] == 1 || lvls[v] == 0 || v == frame.lit.var()) { // a reason holds its literal
          continue;
        }
        if (seen[v] == 0 && (reasons[v] < pb_reason || (reasons[v] == pb_reason && pb_minimise_budget_ != 0))
            && (abstract_level(lvls[v]) & levels) != 0) {
          open(l);
          continue;
        }
        for (std::size_t k {top}; k < to_clear_.size(); ++k) {
          seen[to_clear_[k].var()] = 0;
        }
        to_clear_.resize(top);
        for (std::size_t k {1}; k < minimise_frames_.size(); ++k) {
          seen[minimise_frames_[k].lit.var()] = 2;
          to_clear_.push_back(minimise_frames_[k].lit);
        }
        return false;
      }
      return true;
    }

    //! \brief 1-UIP analysis of `conflict` into `learnt_` (asserting literal first, then the highest level), and
    //!        its backtrack level.
    constexpr std::uint32_t analyze(std::uint32_t conflict)
    {
      learnt_.clear();
      learnt_.push_back(literal {});
      std::uint32_t              paths        {0};
      literal                    p            {};
      bool                       have_p       {false};
      std::size_t                index        {trail_.size()};
      const std::uint32_t        current      {decision_level()};
      const std::uint32_t* const levels       {level_.data()};
      const std::uint32_t* const reasons      {reason_.data()};
      const literal* const       trail        {trail_.data()};
      std::uint8_t* const        seen         {seen_.data()};
      const bool                 focused_vmtf {focused_mode_uses_vmtf()};
      analyzed_vars_.clear();
      while (true) {
        const std::uint32_t c {conflict};
        if (c < pb_conflict && is_learnt(c)) {
          bump_clause(c);
          const std::uint32_t old_lbd {lbd_of(c)};
          if (options_.tiers) {
            if (old_lbd > 2) {
              const std::uint32_t lbd {clause_block_distance(c, old_lbd)};
              if (lbd < old_lbd) {
                set_lbd(c, lbd);
              }
            }
          }
          else if (old_lbd > 3) {
            const std::uint32_t lbd {clause_block_distance(c, old_lbd - 1)};
            if (lbd + 1 < old_lbd) {
              set_lbd(c, lbd);
            }
          }
        }
        // `p` stays marked `seen` while its reason is scanned, so `seen[v] != 0` skips it without a branch on `p`.
        for (const std::uint32_t code : reason_codes(c, p.var())) {
          const literal       q {code};
          const std::uint32_t v {q.var()};
          if (seen[v] != 0 || levels[v] == 0) {
            continue;
          }
          if (focused_vmtf) {
            analyzed_vars_.push_back(v);
          }
          else {
            bump_variable(v);
          }
          seen[v] = 1;
          if (levels[v] >= current) {
            ++paths;
          }
          else {
            learnt_.push_back(q);
          }
        }
        if (have_p) {
          seen[p.var()] = 0;
        }
        --index;
        while (seen[trail[index].var()] == 0) {
          --index;
        }
        p      = trail[index];
        have_p = true;
        --paths;
        if (paths == 0) {
          seen[p.var()] = 0;
          break;
        }
        conflict = reasons[p.var()];
      }
      learnt_[0] = ~p;

      // Recursive minimisation: drop the literals implied by the others.
      to_clear_.assign(learnt_.begin() + 1, learnt_.end());
      std::uint32_t abs_levels {0};
      for (std::size_t k {1}; k < learnt_.size(); ++k) {
        abs_levels |= abstract_level(levels[learnt_[k].var()]);
      }
      std::size_t kept {1};
      pb_minimise_budget_ = options_.pb_minimise;
      for (std::size_t k {1}; k < learnt_.size(); ++k) {
        const literal       l {learnt_[k]};
        const std::uint32_t r {reasons[l.var()]};
        if (r == no_clause || (r == pb_reason && pb_minimise_budget_ == 0) || !redundant(l, abs_levels)) {
          learnt_[kept] = l;
          ++kept;
        }
      }
      stats_.minimised_literals += learnt_.size() - kept;
      learnt_.resize(kept);
      stats_.learnt_literals += kept;
      // Bump reason literals of the surviving learnt-clause literals (CaDiCaL/Kissat-style reason-side bumping).
      if (modes_active()) {
        for (std::size_t k {1}; k < learnt_.size(); ++k) {
          const std::uint32_t rc {reasons[learnt_[k].var()]};
          if (rc == no_clause) {
            continue;
          }
          for (const std::uint32_t code : reason_codes(rc, learnt_[k].var())) {
            const literal       rl {code};
            const std::uint32_t rv {rl.var()};
            if (seen[rv] != 1 && levels[rv] > 0) { // poisoned by minimisation (2) counts as unseen
              if (focused_vmtf) {
                analyzed_vars_.push_back(rv);
              }
              else {
                bump_variable(rv);
              }
              seen[rv] = 1;
              to_clear_.push_back(rl);
            }
          }
        }
      }
      for (const literal l : to_clear_) {
        seen[l.var()] = 0;
      }
      if (focused_vmtf) {
        move_analyzed_to_vmtf_front();
      }
      // Binary-clause minimisation: if a live binary clause (learnt_[0] v q) exists, ~q in learnt_ is redundant.
      if (modes_active() && learnt_.size() >= 3 && learnt_.size() <= 30 && !bin_watches_[learnt_[0].code].empty()) {
        std::uint8_t* const marks {lit_marks_.data()};
        for (std::size_t k {1}; k < learnt_.size(); ++k) {
          marks[learnt_[k].code] = 1;
        }
        std::size_t removed_bin {0};
        for (const bin_watcher bw : bin_watches_[learnt_[0].code]) {
          const std::uint32_t neg_code {(~bw.implied).code};
          if (marks[neg_code] != 0) {
            marks[neg_code] = 2;
            ++removed_bin;
          }
        }
        if (removed_bin > 0) {
          std::size_t bin_kept {1};
          for (std::size_t k {1}; k < learnt_.size(); ++k) {
            const literal l {learnt_[k]};
            if (marks[l.code] == 1) {
              learnt_[bin_kept] = l;
              ++bin_kept;
            }
            marks[l.code] = 0;
          }
          stats_.minimised_literals += learnt_.size() - bin_kept;
          stats_.learnt_literals    -= learnt_.size() - bin_kept;
          learnt_.resize(bin_kept);
        }
        else {
          for (std::size_t k {1}; k < learnt_.size(); ++k) {
            marks[learnt_[k].code] = 0;
          }
        }
      }

      if (learnt_.size() == 1) {
        return 0;
      }
      std::size_t highest {1};
      for (std::size_t k {2}; k < learnt_.size(); ++k) {
        if (levels[learnt_[k].var()] > levels[learnt_[highest].var()]) {
          highest = k;
        }
      }
      std::swap(learnt_[1], learnt_[highest]);
      return levels[learnt_[1].var()];
    }

    //! \brief The assumptions responsible for the false assumption `p`, into `core_`.
    constexpr void analyze_final(literal p)
    {
      core_.clear();
      core_.push_back(p);
      if (decision_level() == 0) {
        remap_core();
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
          for (const std::uint32_t code : reason_codes(c, v)) {
            const std::uint32_t u {literal {code}.var()};
            if (u != v && level_[u] > 0) {
              seen_[u] = 1;
            }
          }
        }
        seen_[v] = 0;
      }
      seen_[p.var()] = 0;
      remap_core();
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

    //! \brief Simplifies `literals` against the root assignment and adds the resulting clause (or unit/conflict).
    constexpr bool add_clause_raw(std::span<const literal> literals)
    {
      const std::size_t orig_size {literals.size()};
      scratch_.resize(orig_size);
      for (std::size_t k {0}; k < orig_size; ++k) {
        scratch_[k] = literals[k];
      }
      if (orig_size <= 16) {
        for (std::size_t i {1}; i < orig_size; ++i) {
          const literal key {scratch_[i]};
          std::size_t   j   {i};
          while (j > 0 && key < scratch_[j - 1]) {
            scratch_[j] = scratch_[j - 1];
            --j;
          }
          scratch_[j] = key;
        }
      }
      else {
        std::ranges::sort(scratch_);
      }
      std::size_t kept      {0};
      bool        shortened {false};
      bool        has_prev  {false};
      literal     prev      {};
      for (std::size_t k {0}; k < orig_size; ++k) {
        const literal l {scratch_[k]};
        if (has_prev && l == prev) {
          continue;    // merge duplicate literal
        }
        if (values_[l.code] > 0 || (has_prev && l == ~prev)) {
          return true; // satisfied at the root, or a tautology
        }
        prev     = l;
        has_prev = true;
        if (values_[l.code] == 0) {
          scratch_[kept] = l;
          ++kept;
        }
        else {
          shortened = true;
        }
      }
      scratch_.resize(kept);
      if (scratch_.empty()) {
        ok_ = false;
        log_addition(scratch_);
        return false;
      }
      if (shortened) {
        log_addition(scratch_); // follows from the clause given and the root literals
      }
      if (scratch_.size() == 1) {
        assign(scratch_[0], no_clause);
        if (propagate() != no_clause) {
          ok_ = false;
          log_addition({});
          return false;
        }
        return true;
      }
      const std::uint32_t ref {allocate(scratch_, false, 0)};
      clauses_.push_back(ref);
      attach(ref);
      return true;
    }

    //! \brief Substitutes literal SCC representatives in one clause database and logs valid DRAT additions/deletions.
    constexpr bool rewrite_substituted_clauses(std::vector<std::uint32_t>& database)
    {
      std::vector<std::uint32_t> rewritten;
      std::vector<std::uint32_t> to_delete;
      std::vector<literal>       units;
      rewritten.reserve(database.size());
      to_delete.reserve(database.size());
      for (const std::uint32_t c : database) {
        scratch_.clear();
        bool changed {false};
        for (std::uint32_t k {0}; k < size_of(c); ++k) {
          const literal old_lit {lit(c, k)};
          const literal new_lit {substitute_literal(old_lit)};
          changed = changed || new_lit != old_lit;
          scratch_.push_back(new_lit);
        }
        if (!changed) {
          rewritten.push_back(c);
          continue;
        }
        std::ranges::sort(scratch_);
        const auto duplicates {std::ranges::unique(scratch_)};
        scratch_.erase(duplicates.begin(), duplicates.end());
        bool        tautology {false};
        bool        have_prev {false};
        literal     prev      {};
        for (const literal l : scratch_) {
          if ((static_cast<unsigned>(have_prev) * static_cast<unsigned>(l == ~prev)) != 0U) {
            tautology = true;
            break;
          }
          prev      = l;
          have_prev = true;
        }
        static_cast<void>(std::erase_if(scratch_, [this](literal l) { return values_[l.code] != 0; }));
        to_delete.push_back(c);
        if (tautology) {
          continue;
        }
        log_addition(scratch_);
        if (scratch_.size() == 1) {
          units.push_back(scratch_[0]);
          continue;
        }
        const std::uint32_t ref {allocate(scratch_, false, 0U)};
        rewritten.push_back(ref);
        attach(ref);
      }
      for (const std::uint32_t c : to_delete) {
        remove_clause(c);
      }
      for (const literal unit : units) {
        if (values_[unit.code] > 0) {
          continue;
        }
        assign(unit, no_clause);
        if (propagate() != no_clause) {
          ok_ = false;
          log_addition({});
          return false;
        }
      }
      database = std::move(rewritten);
      return ok_;
    }

    //! \brief Finds binary implication SCCs, canonicalises their literals, and records model reconstruction.
    constexpr bool substitute_binary_sccs()
    {
      const std::uint32_t                     literal_count {std::uint32_t {2} *num_vars()};
      std::vector<std::vector<std::uint32_t>> graph(literal_count);
      for (const std::uint32_t c : clauses_) {
        if (size_of(c) == 2) {
          const literal a {lit(c, 0)};
          const literal b {lit(c, 1)};
          graph[(~a).code].push_back(b.code);
          graph[(~b).code].push_back(a.code);
        }
      }
      const std::vector<std::uint32_t> component {detail::strongly_connected_components(graph)};
      if (component.empty()) {
        return true;
      }
      std::uint32_t component_count {0};
      for (const std::uint32_t c : component) {
        component_count = std::max(component_count, c + 1U);
      }
      // The representative of a class: its smallest observed literal, else its smallest literal (a choice that
      // commutes with negation, the classes of `l` and `~l` mirroring each other).
      const auto observed = [this](std::uint32_t code) {
                              return (frozen_[code >> 1U] & observed_bit) != 0;
                            };
      std::vector<std::uint32_t> representative(component_count, ~std::uint32_t {0});
      for (std::uint32_t code {0}; code < literal_count; ++code) {
        const std::uint32_t c       {component[code]};
        const std::uint32_t current {representative[c]};
        if (current == ~std::uint32_t {0} || (observed(code) && !observed(current))) {
          representative[c] = code;
        }
        if (component[code] == component[code ^ 1U]) {
          ok_ = false;
          log_addition(clause {literal::positive(code >> 1U)});
          log_addition({});
          return false;
        }
      }
      bool changed {false};
      for (std::uint32_t v {0}; v < num_vars(); ++v) {
        if (eliminated_[v] != 0) {
          continue;
        }
        const literal positive {literal::positive(v)};
        const literal target   {literal {representative[component[positive.code]]}};
        if (target == positive || observed(positive.code)) {
          continue; // an observed variable stays, bound to the representative by its binary clauses
        }
        changed = true;
        extend_stack_.push_back(
          extend_entry {.witness = positive, .lits = clause {target}, .equivalent = true});
        substitution_[v]         = target;
        eliminated_[v]           = 1;
        ++stats_.substituted_vars;
      }
      if (!changed) {
        return true;
      }
      if (!rewrite_substituted_clauses(clauses_)) {
        return false;
      }
      return true;
    }

    //! \brief Restores all eliminated variables in `vars` and the transitive closure of eliminated variables appearing
    //!        in their saved clauses, in a single chronological pass over `extend_stack_`.
    constexpr void restore_variables(std::span<const std::uint32_t> vars)
    {
      std::vector<std::uint8_t> to_restore(num_vars(), 0);
      for (const std::uint32_t v : vars) {
        to_restore[v] = 1;
      }
      std::vector<clause> restored;
      for (const extend_entry& entry : extend_stack_) {
        if (entry.equivalent) {
          continue;
        }
        const std::uint32_t w {entry.witness.var()};
        if (to_restore[w] != 0) {
          if (eliminated_[w] != 0) {
            eliminated_[w]  = 0;
            frozen_[w]     |= auto_frozen_bit;
            if (heap_position_[w] == not_in_heap) {
              heap_insert(w);
            }
            vmtf_reconsider_unassigned(w);
          }
          for (const literal l : entry.lits) {
            if (eliminated_[l.var()] != 0) {
              to_restore[l.var()] = 1;
            }
          }
          restored.push_back(entry.lits);
        }
      }
      std::erase_if(extend_stack_, [&](const extend_entry& entry) {
                      return !entry.equivalent && to_restore[entry.witness.var()] != 0;
                    });
      for (clause& c : restored) {
        for (literal& l : c) {
          l = substitute_literal(l);
        }
        static_cast<void>(add_clause_raw(c));
      }
    }

    //! \brief Restores any eliminated variables mentioned by `lits`.
    constexpr void restore_literals(std::span<const literal> lits)
    {
      if (extend_stack_.empty() || !ok_) {
        return;
      }
      scratch_vars_.clear();
      for (const literal l : lits) {
        if (eliminated_[l.var()] != 0) {
          scratch_vars_.push_back(l.var());
        }
      }
      if (!scratch_vars_.empty()) {
        restore_variables(scratch_vars_);
      }
    }

    //! \brief Extends `model_` over eliminated variables in reverse elimination order so every original clause holds.
    constexpr void reconstruct_model()
    {
      for (std::size_t idx {extend_stack_.size()}; idx > 0; --idx) {
        const extend_entry& entry {extend_stack_[idx - 1]};
        if (entry.equivalent) {
          const literal source {entry.lits[0]};
          model_[entry.witness.var()] = model_[source.var()] != source.sign();
          continue;
        }
        bool                sat   {false};
        for (const literal l : entry.lits) {
          if (model_[l.var()] != l.sign()) {
            sat = true;
            break;
          }
        }
        if (!sat) {
          model_[entry.witness.var()] = !entry.witness.sign();
        }
      }
    }

    //! \brief Logs any newly derived root units (when recording a proof) and clears their reasons in O(new units).
    constexpr void flush_root_units()
    {
      if (trail_.size() == logged_trail_) {
        return;
      }
      if (options_.record_proof) {
        // The root literals become unit clauses of the proof, so deleting or shortening their reasons keeps them
        // derivable.
        for (std::size_t k {logged_trail_}; k < trail_.size(); ++k) {
          if (reason_[trail_[k].var()] != no_clause) {
            proof_.push_back(proof_step {.deletion = false, .literals = clause {trail_[k]}});
          }
        }
      }
      for (std::size_t k {logged_trail_}; k < trail_.size(); ++k) {
        reason_[trail_[k].var()] = no_clause;
      }
      logged_trail_ = trail_.size();
    }

    //! \brief Flushes newly derived root units and runs full root simplification once enough propagations have
    //!        elapsed to amortise scanning the clause lists.
    constexpr void maybe_simplify_at_root()
    {
      flush_root_units();
      if (trail_.size() > simplified_trail_ && stats_.propagations >= next_simplify_props_) {
        simplify();
      }
    }

    // Whether preprocessing is on: never during constant evaluation, where its bookkeeping would cost a compile-time
    // solve more evaluation steps than compilers allow (clang's limit), for formulas that small.
    [[nodiscard]] constexpr bool preprocessing() const noexcept
    {
      return options_.preprocess && !std::is_constant_evaluated();
    }

    //! \brief Removes root-satisfied clauses and strips root-false literals (when the root assignment grew).
    constexpr void simplify()
    {
      flush_root_units();
      if (trail_.size() == simplified_trail_) {
        return;
      }
      const bool simplify_clauses {preprocessing() || options_.inprocess};
      simplified_trail_ = trail_.size();
      // Shortening clauses by their root-false literals is part of the opt-in simplification: without it the default
      // search keeps the clause database, hence the search path, of the plain solver.
      const auto clean_list {[this, simplify_clauses](std::vector<std::uint32_t>& list) {
                               std::size_t kept {0};
                               for (const std::uint32_t c : list) {
                                 const std::uint32_t size        {size_of(c)};
                                 bool                satisfied   {false};
                                 std::uint32_t       false_count {0};
                                 for (std::uint32_t k {0}; k < size; ++k) {
                                   const std::int8_t v {values_[lit(c, k).code]};
                                   if (v > 0) {
                                     satisfied = true;
                                     break;
                                   }
                                   if (v < 0) {
                                     ++false_count;
                                   }
                                 }
                                 if (satisfied) {
                                   remove_clause(c);
                                 }
                                 else if (false_count > 0 && simplify_clauses) {
                                   scratch_.clear();
                                   for (std::uint32_t k {0}; k < size; ++k) {
                                     const literal l {lit(c, k)};
                                     if (values_[l.code] == 0) {
                                       scratch_.push_back(l);
                                     }
                                   }
                                   const bool          learnt {is_learnt(c)};
                                   const std::uint32_t lbd    {std::min(lbd_of(c), static_cast<std::uint32_t>(scratch_.size()))};
                                   const float         act    {activity_of(c)};
                                   const std::uint32_t nref   {allocate(scratch_, learnt, lbd)};
                                   set_activity(nref, act);
                                   log_addition(scratch_);
                                   remove_clause(c);
                                   attach(nref);
                                   list[kept] = nref;
                                   ++kept;
                                 }
                                 else {
                                   list[kept] = c;
                                   ++kept;
                                 }
                               }
                               list.resize(kept);
                             }};
      clean_list(clauses_);
      clean_list(learnts_);
      sweep_all_watches();
      collect_garbage_if_needed();
      next_simplify_props_ = stats_.propagations + clauses_.size() + learnts_.size();
    }

    // ------------------------------------------------------------------------------------------------------------
    // Preprocessing and inprocessing: failed-literal probing, subsumption/strengthening, and BVE.
    // ------------------------------------------------------------------------------------------------------------

    //! \brief The 1-UIP asserting literal (a root unit) from a conflict at decision level 1.
    [[nodiscard]] constexpr literal analyze_level1_uip(std::uint32_t conflict)
    {
      std::uint32_t              paths   {0};
      literal                    p       {};
      bool                       have_p  {false};
      std::size_t                index   {trail_.size()};
      const std::uint32_t* const arena   {arena_.data()};
      const std::uint32_t* const levels  {level_.data()};
      const std::uint32_t* const reasons {reason_.data()};
      const literal* const       trail   {trail_.data()};
      std::uint8_t* const        seen    {seen_.data()};
      while (true) {
        const std::uint32_t  size {arena[conflict]};
        const std::uint32_t* lits {arena + conflict + header_words};
        for (std::uint32_t k {0}; k < size; ++k) {
          const std::uint32_t v {literal {lits[k]}.var()};
          const bool          added { (static_cast<unsigned>(seen[v] == 0) * static_cast<unsigned>(levels[v] > 0)) != 0U};
          seen[v] |= static_cast<std::uint8_t>(added);
          paths   += static_cast<std::uint32_t>(added);
        }
        if (have_p) {
          seen[p.var()] = 0;
        }
        --index;
        while (seen[trail[index].var()] == 0) {
          --index;
        }
        p      = trail[index];
        have_p = true;
        --paths;
        if (paths == 0) {
          seen[p.var()] = 0;
          return ~p;
        }
        conflict = reasons[p.var()];
      }
    }

    //! \brief Assigns a derived root unit `u`, logs it, and propagates; returns false on root conflict.
    constexpr bool assign_probed_unit(literal u)
    {
      log_addition(clause {u});
      return assign_probed_unit_logged(u);
    }

    //! \brief Assigns the level-0 unit `u`, already in the proof, and propagates it fully.
    constexpr bool assign_probed_unit_logged(literal u)
    {
      assign(u, no_clause);
      if (propagate() != no_clause) {
        ok_ = false;
        log_addition({});
        return false;
      }
      return true;
    }

    //! \brief Propagates a speculative probe through binary implications only, without moving long-clause watches.
    [[nodiscard]] constexpr std::uint32_t propagate_binary_probe(std::size_t head)
    {
      while (head < trail_.size()) {
        const literal false_lit {~trail_[head++]};
        ++stats_.propagations;
        for (const bin_watcher& bin : bin_watches_[false_lit.code]) {
          const std::int8_t value {values_[bin.implied.code]};
          if (value < 0) {
            return bin.ref;
          }
          if (value == 0) {
            assign(bin.implied, bin.ref);
          }
        }
      }
      return no_clause;
    }

    //! \brief Bounded failed-literal probing at level 0: probes binary-incident variables for failed literals and
    //!        common implications of both polarities.
    constexpr bool probe_failed_literals(std::uint64_t prop_budget)
    {
      const std::uint32_t n {num_vars()};
      if (n == 0) {
        return true;
      }
      const std::uint64_t  prop_limit {stats_.propagations + prop_budget};
      std::vector<literal> pos_implied;
      std::vector<literal> common;
      for (std::uint32_t step {0}; step < n && stats_.propagations < prop_limit && ok_; ++step) {
        const std::uint32_t v {probe_cursor_ % n};
        probe_cursor_ = (v + 1U) % n;
        const literal pos     {literal::positive(v)};
        const literal neg     {literal::negative(v)};
        if (values_[pos.code] != 0) {
          continue;
        }
        const bool probe_pos {!bin_watches_[neg.code].empty()};
        const bool probe_neg {!bin_watches_[pos.code].empty()};
        if (!probe_pos && !probe_neg) {
          continue;
        }
        pos_implied.clear();
        if (probe_pos) {
          const std::size_t base {trail_.size()};
          trail_limits_.push_back(static_cast<std::uint32_t>(base));
          assign(pos, no_clause);
          const std::uint32_t conflict {propagate_binary_probe(base)};
          if (conflict != no_clause) {
            const literal unit {analyze_level1_uip(conflict)};
            cancel_speculative();
            ++stats_.probed_units;
            static_cast<void>(assign_probed_unit(unit));
            continue;
          }
          if (probe_neg) {
            for (std::size_t k {base + 1}; k < trail_.size(); ++k) {
              pos_implied.push_back(trail_[k]);
              lit_marks_[trail_[k].code] = 1;
            }
          }
          cancel_speculative();
        }
        if (probe_neg) {
          const std::size_t base {trail_.size()};
          trail_limits_.push_back(static_cast<std::uint32_t>(base));
          assign(neg, no_clause);
          const std::uint32_t conflict {propagate_binary_probe(base)};
          if (conflict != no_clause) {
            const literal unit {analyze_level1_uip(conflict)};
            for (const literal l : pos_implied) {
              lit_marks_[l.code] = 0;
            }
            cancel_speculative();
            ++stats_.probed_units;
            static_cast<void>(assign_probed_unit(unit));
            continue;
          }
          common.clear();
          if (!pos_implied.empty()) {
            for (std::size_t k {base + 1}; k < trail_.size(); ++k) {
              if (lit_marks_[trail_[k].code] != 0) {
                common.push_back(trail_[k]);
              }
            }
            for (const literal l : pos_implied) {
              lit_marks_[l.code] = 0;
            }
          }
          cancel_speculative();
          for (const literal q : common) {
            if (values_[q.code] > 0) {
              continue;
            }
            // `pos => q` makes `(~pos v q)` RUP; then `neg => q` makes `(q)` RUP from `(~pos v q)`.
            const clause bridge {neg, q};
            log_addition(bridge);
            log_addition(clause {q});
            if (options_.record_proof) {
              proof_.push_back(proof_step {.deletion = true, .literals = bridge});
            }
            ++stats_.probed_units;
            // The probes saw binary clauses only: full propagation of a level-0 unit may still reach a conflict
            // through long clauses, in which case the formula is unsatisfiable. `q` cannot be false here: an earlier
            // unit making it false would also have propagated `~q` back through both binary paths to `pos` and
            // `neg`, a conflict that ended the loop.
            if (!assign_probed_unit_logged(q)) {
              break;
            }
          }
        }
      }
      if (!ok_) {
        return false;
      }
      simplify();
      return ok_;
    }

    //! \brief Adds clause `c` to every literal's occurrence list in `occ`.
    constexpr void register_occ(std::uint32_t                        c,
                                std::vector<std::vector<occ_entry>>& occ) const
    {
      const std::uint32_t* const arena {arena_.data()};
      const std::uint32_t        size  {arena[c]};
      const std::uint32_t* const lits  {arena + c + header_words};
      std::uint64_t              sig   {0};
      for (std::uint32_t k {0}; k < size; ++k) {
        sig |= std::uint64_t {1} << ((lits[k] >> 1U) & 63U);
      }
      const occ_entry               e        {.sig = sig, .ref = c, .size = size};
      std::vector<occ_entry>* const occ_data {occ.data()};
      for (std::uint32_t k {0}; k < size; ++k) {
        occ_data[lits[k]].push_back(e);
      }
    }

    [[nodiscard]] constexpr static std::uint64_t binary_key(literal a,
                                                            literal b) noexcept
    {
      const std::uint32_t lo {std::min(a.code, b.code)};
      const std::uint32_t hi {std::max(a.code, b.code)};
      return (std::uint64_t {lo} << 32U) | std::uint64_t {hi};
    }

    [[nodiscard]] constexpr bool has_binary_clause(const std::vector<std::uint64_t>&  binaries,
                                                   literal                            a,
                                                   literal                            b) const noexcept
    {
      return std::ranges::binary_search(binaries, binary_key(a, b));
    }

    //! \brief Extracts the gates the irredundant clauses define, as `y = AND(x1, ..., xn)` (up to 8 inputs), `y =
    //!        XOR(x1, ..., xn)` (2 to 4 inputs) and `y = ITE(c, a, b)`. `occ[l]` lists the clauses holding literal `l`;
    //!        `binaries` the sorted keys of the binary clauses. ITE extraction skips the variables whose negation is
    //!        in more than 4096 ternary clauses, a guard against its quadratic worst case.
    constexpr void extract_congruence_gates(const std::vector<std::vector<std::uint32_t>>&  occ,
                                            const std::vector<std::uint64_t>&               binaries,
                                            std::vector<congruence_gate>&                   out)
    {
      constexpr std::uint32_t max_and_arity   {8};
      constexpr std::uint32_t max_xor_arity   {4};
      constexpr std::size_t   max_occurrences {4096};
      // AND: `(y v l1 v ... v ln)` with every binary `(~y v ~li)` defines `y = AND(~l1, ..., ~ln)`.
      for (const std::uint32_t c : clauses_) {
        const std::uint32_t size {size_of(c)};
        if (size < 3U || size > max_and_arity + 1U) {
          continue;
        }
        for (std::uint32_t k {0}; k < size; ++k) {
          const literal        output   {lit(c, k)};
          std::vector<literal> inputs;
          bool                 complete {true};
          for (std::uint32_t m {0}; m < size && complete; ++m) {
            if (m != k) {
              inputs.push_back(~lit(c, m));
              complete = has_binary_clause(binaries, ~output, inputs.back());
            }
          }
          if (complete) {
            ++stats_.congruence_gates;
            ++stats_.congruence_and_gates;
            out.push_back(congruence_gate {.kind   = congruence_gate_kind::and_gate, .output = output,
                                           .inputs = std::move(inputs)});
          }
        }
      }
      struct row
      {
        std::array<std::uint32_t, max_xor_arity + 1U>  vars {};  // the clause's variables, ascending
        std::uint32_t                                  size {0};
        std::uint32_t                                  mask {0}; // bit k: the k-th literal is negative
      };
      std::vector<row>                          rows;
      std::vector<std::array<std::uint32_t, 3>> ternaries;
      std::vector<std::array<literal, 2>>       half_edges;
      for (std::uint32_t v {0}; v < num_vars(); ++v) {
        const std::vector<std::uint32_t>& pos {occ[literal::positive(v).code]};
        const std::vector<std::uint32_t>& neg {occ[literal::negative(v).code]};
        rows.clear();
        ternaries.clear();
        for (const std::vector<std::uint32_t>* list : {&pos, &neg}) {
          for (const std::uint32_t c : *list) {
            const std::uint32_t size {size_of(c)};
            if (size < 3U || size > max_xor_arity + 1U) {
              continue;
            }
            row r {.size = size};
            for (std::uint32_t k {0}; k < size; ++k) { // a clause's literals are sorted, so are its variables
              r.vars[k]  = lit(c, k).var();
              r.mask    |= std::uint32_t {lit(c, k).sign() ? 1U : 0U} << k;
            }
            rows.push_back(r);
            if (size == 3U) {
              ternaries.push_back({lit(c, 0).code, lit(c, 1).code, lit(c, 2).code});
            }
          }
        }
        // XOR over the variables `S` (v among them): the clauses over `S` whose number of negative literals has one
        // parity `q`, all 2^(|S|-1) of them, forbid every assignment of parity `q`: the XOR of `S` is `~q`.
        std::ranges::sort(rows, [](const row& a, const row& b) {
                            return std::tie(a.size, a.vars, a.mask) < std::tie(b.size, b.vars, b.mask);
                          });
        for (std::size_t i {0}; i < rows.size();) {
          std::size_t                  j        {i};
          std::array<std::uint32_t, 2> distinct {};
          for (; j < rows.size() && rows[j].size == rows[i].size && rows[j].vars == rows[i].vars; ++j) {
            if (j == i || rows[j].mask != rows[j - 1U].mask) {
              ++distinct[static_cast<std::uint32_t>(std::popcount(rows[j].mask)) & 1U];
            }
          }
          const std::uint32_t size {rows[i].size};
          for (std::uint32_t q {0}; q < 2U; ++q) {
            if (distinct[q] == std::uint32_t {1} << (size - 1U)) {
              congruence_gate gate {.kind = congruence_gate_kind::xor_gate, .output = literal::make(v, q == 0U), .inputs = {}};
              for (std::uint32_t k {0}; k < size; ++k) {
                if (rows[i].vars[k] != v) {
                  gate.inputs.push_back(literal::positive(rows[i].vars[k]));
                }
              }
              ++stats_.congruence_gates;
              ++stats_.congruence_xor_gates;
              out.push_back(std::move(gate));
            }
          }
          i = j;
        }
        // ITE `y = c ? a : b` (y = v): the clauses `(~y v ~c v a)`, `(~y v c v b)`, `(y v ~c v ~a)`, `(y v c v ~b)`.
        std::ranges::sort(ternaries);
        const auto holds {[&ternaries](literal x, literal y, literal z) {
                            std::array<std::uint32_t, 3> key {x.code, y.code, z.code};
                            std::ranges::sort(key);
                            return std::ranges::binary_search(ternaries, key);
                          }};
        const literal y {literal::positive(v)};
        // Each clause `(~y v p v q)` gives the half-edges `(p, q)` and `(q, p)`; the half-edges of `~c` and of `c`
        // pair into the first two clauses (c positive, so each ITE is found once).
        half_edges.clear();
        for (const std::uint32_t c : neg) {
          if (size_of(c) == 3U) {
            std::array<literal, 2> rest {};
            std::size_t            n    {0};
            for (std::uint32_t k {0}; k < 3U; ++k) {
              if (lit(c, k) != ~y) {
                rest[n++] = lit(c, k);
              }
            }
            half_edges.push_back({rest[0], rest[1]});
            half_edges.push_back({rest[1], rest[0]});
          }
        }
        if (half_edges.size() > 2U * max_occurrences) {
          continue;
        }
        std::ranges::sort(half_edges, [](const std::array<literal, 2>& a, const std::array<literal, 2>& b) {
                            return a[0].code != b[0].code ? a[0].code < b[0].code : a[1].code < b[1].code;
                          });
        for (const std::array<literal, 2>& edge : half_edges) {
          const literal c {~edge[0]}; // `(~y v ~c v a)`
          if (c.sign()) {
            continue;
          }
          const literal a {edge[1]};
          for (const std::array<literal, 2>& partner :
               std::ranges::equal_range(half_edges, c.code, {}, [](const std::array<literal, 2>& h) { return h[0].code; })) {
            const literal b {partner[1]}; // `(~y v c v b)`
            if (holds(y, ~c, ~a) && holds(y, c, ~b)) {
              ++stats_.congruence_gates;
              ++stats_.congruence_ite_gates;
              out.push_back(congruence_gate {.kind      = congruence_gate_kind::ite_gate,
                                             .output    = y,
                                             .inputs    = {c, a, b},
                                             .condition = c,
                                             .from_ite  = true});
            }
          }
        }
      }
    }

    [[nodiscard]] static constexpr literal congruence_repr_literal(std::uint32_t                       code,
                                                                   std::vector<std::uint32_t>&         parent,
                                                                   std::vector<std::uint8_t>&          parity)
    {
      const std::uint32_t var {code >> 1U};
      const auto [root, rel] {congruence_find(var, parent, parity)};
      const std::uint8_t sign {static_cast<std::uint8_t>((code & 1U) ^ rel)};
      return literal::make(root, sign != 0U);
    }

    [[nodiscard]] static constexpr std::pair<std::uint32_t, std::uint8_t>
    congruence_find(std::uint32_t               v,
                    std::vector<std::uint32_t>& parent,
                    std::vector<std::uint8_t>&  parity)
    {
      std::uint8_t rel {0};
      while (parent[v] != v) {
        rel ^= parity[v];
        v    = parent[v];
      }
      const std::uint32_t root {v};
      return {root, rel};
    }

    static constexpr bool congruence_union(literal                       a,
                                           literal                       b,
                                           std::vector<std::uint32_t>&   parent,
                                           std::vector<std::uint8_t>&    parity,
                                           std::vector<std::uint32_t>&   size,
                                           bool&                         changed)
    {
      const auto [ra, pa] {congruence_find(a.var(), parent, parity)};
      const auto [rb, pb] {congruence_find(b.var(), parent, parity)};
      const bool relation {a.sign() != b.sign()}; // the parities of the two roots must differ by `relation`
      if (ra == rb) {
        return (pa != pb) == relation;
      }
      changed = true;
      std::uint32_t root_a  {ra};
      std::uint32_t root_b  {rb};
      std::uint8_t  pa_root {pa};
      std::uint8_t  pb_root {pb};
      if (size[root_a] < size[root_b]) {
        std::swap(root_a, root_b);
        std::swap(pa_root, pb_root);
      }
      parent[root_b] = root_a;
      parity[root_b] = static_cast<std::uint8_t>((pa_root != pb_root) != relation);
      size[root_a]  += size[root_b];
      return true;
    }

    [[nodiscard]] constexpr bool same_congruence_signature(const congruence_gate& a,
                                                           const congruence_gate& b) const noexcept
    {
      return std::tie(a.kind, a.inputs) == std::tie(b.kind, b.inputs);
    }

    //! \brief Normalises `gate` against the merges so far: 0 drops it, 1 hashes it, 2 makes its output equal to
    //!        `alias` (an AND left with one input, an ITE with equal branches), 3 makes its output false (an AND of
    //!        `x` and `~x`).
    static constexpr std::uint8_t normalize_congruence_gate(congruence_gate&            gate,
                                                            std::vector<std::uint32_t>& parent,
                                                            std::vector<std::uint8_t>&  parity,
                                                            literal&                    alias)
    {
      gate.output = congruence_repr_literal(gate.output.code, parent, parity);
      for (literal& input : gate.inputs) {
        input = congruence_repr_literal(input.code, parent, parity);
      }
      if (gate.kind == congruence_gate_kind::and_gate) {
        std::ranges::sort(gate.inputs);
        const auto duplicates {std::ranges::unique(gate.inputs)};
        gate.inputs.erase(duplicates.begin(), duplicates.end());
        for (std::size_t i {1}; i < gate.inputs.size(); ++i) {
          if (gate.inputs[i] == ~gate.inputs[i - 1U]) {
            return 3U;
          }
        }
        if (gate.inputs.size() == 1U) {
          alias = gate.inputs[0];
          return 2U;
        }
        return 1U;
      }
      if (gate.kind == congruence_gate_kind::xor_gate) {
        // `~x xor rest = ~(x xor rest)`: inputs are kept positive, the negations move to the output. A repeated
        // variable (`x xor x`, `x xor ~x`) drops the gate: its case-split lemmas would not be RUP.
        for (literal& input : gate.inputs) {
          if (input.sign()) {
            input       = ~input;
            gate.output = ~gate.output;
          }
        }
        std::ranges::sort(gate.inputs);
        return std::ranges::adjacent_find(gate.inputs) == gate.inputs.end() ? 1U : 0U;
      }
      literal& c {gate.inputs[0]};
      literal& t {gate.inputs[1]};
      literal& e {gate.inputs[2]};
      if (c.sign()) {
        c = ~c;
        std::swap(t, e);
      }
      if (t == e) {
        alias = t;
        return 2U;
      }
      // An ITE reading its own condition, or with opposite branches, is an AND or an XOR: rewriting it lets it meet
      // the same function written with the other gate kind.
      const auto rewrite {[&](congruence_gate_kind kind, literal output, literal x, literal y) {
                            gate.kind   = kind;
                            gate.output = output;
                            gate.inputs = {x, y};
                            return normalize_congruence_gate(gate, parent, parity, alias);
                          }};
      if (t == c) {
        return rewrite(congruence_gate_kind::and_gate, ~gate.output, ~c, ~e); // y = c | e
      }
      if (t == ~c) {
        return rewrite(congruence_gate_kind::and_gate, gate.output, ~c, e);   // y = ~c & e
      }
      if (e == c) {
        return rewrite(congruence_gate_kind::and_gate, gate.output, c, t);    // y = c & t
      }
      if (e == ~c) {
        return rewrite(congruence_gate_kind::and_gate, ~gate.output, c, ~t);  // y = ~c | t
      }
      if (t == ~e) {
        return rewrite(congruence_gate_kind::xor_gate, ~gate.output, c, t);   // y = ~(c xor t)
      }
      if (t.sign()) {
        // `ITE(c, ~t, ~e) = ~ITE(c, t, e)`: the then-branch is kept positive, the negation moves to the output.
        t           = ~t;
        e           = ~e;
        gate.output = ~gate.output;
      }
      return 1U;
    }

    constexpr bool run_congruence_closure()
    {
      const std::size_t                       lit_count {std::size_t {2} *num_vars()};
      std::vector<std::vector<std::uint32_t>> occ(lit_count);
      std::vector<std::uint64_t>              binaries;
      binaries.reserve(clauses_.size());
      for (const std::uint32_t c : clauses_) { // irredundant, live: `simplify` has just run
        for (std::uint32_t k {0}; k < size_of(c); ++k) {
          occ[lit(c, k).code].push_back(c);
        }
        if (size_of(c) == 2U) {
          binaries.push_back(binary_key(lit(c, 0), lit(c, 1)));
        }
      }
      std::ranges::sort(binaries);
      const auto duplicate_binaries {std::ranges::unique(binaries)};
      binaries.erase(duplicate_binaries.begin(), duplicate_binaries.end());

      std::vector<congruence_gate> gates;
      gates.reserve((clauses_.size() / 2U) + 1U);
      extract_congruence_gates(occ, binaries, gates);
      if (gates.empty()) {
        return true;
      }
      const std::uint32_t        n {num_vars()};
      std::vector<std::uint32_t> parent(n, 0);
      std::vector<std::uint8_t>  parity(n, 0);
      std::vector<std::uint32_t> uf_size(n, 1);
      for (std::uint32_t v {0}; v < n; ++v) {
        parent[v] = v;
      }
      // Worklist closure: a hash table of the normalised gates; a merge re-normalises only the gates reading the
      // merged class (`uses`, kept at each class's root), so the closure runs in about one pass over the gates.
      // Equivalences the formula states as two binary clauses seed the classes (their lemmas are those clauses).
      for (const std::uint64_t key : binaries) {
        const literal x {static_cast<std::uint32_t>(key >> 32U)};
        const literal y {static_cast<std::uint32_t>(key & 0xffffffffU)};
        if (has_binary_clause(binaries, ~x, ~y)) {
          bool changed {false};
          if (!congruence_union(x, ~y, parent, parity, uf_size, changed)) {
            // `x <=> ~y` and `x <=> y` both follow by RUP: `x` and `~x` follow, hence the empty clause.
            ok_ = false;
            log_addition(clause {x});
            log_addition({});
            return false;
          }
        }
      }
      const auto                              gate_count {static_cast<std::uint32_t>(gates.size())};
      std::vector<std::vector<std::uint32_t>> uses(n);
      for (std::uint32_t g {0}; g < gate_count; ++g) {
        for (const literal input : gates[g].inputs) {
          uses[congruence_find(input.var(), parent, parity).first].push_back(g);
        }
      }
      std::size_t bucket_count {1};
      while (bucket_count < 2U * std::size_t {gate_count}) {
        bucket_count <<= 1U;
      }
      std::vector<std::vector<std::uint32_t>> table(bucket_count);
      std::vector<std::uint64_t>              hash_of(gate_count, 0);
      std::vector<std::uint8_t>               state(gate_count, 3); // 0 dropped, 1 hashed, 2 queued, 3 new
      std::vector<std::uint32_t>              queue;
      std::uint64_t                           ticks  {0};
      const auto                              unlink {[&](std::uint32_t g) {
                                                        std::vector<std::uint32_t>& bucket {table[hash_of[g] & (bucket_count - 1U)]};
                                                        const auto                  it     {std::ranges::find(bucket, g)};
                                                        *it = bucket.back();
                                                        bucket.pop_back();
                                                      }};
      // Merges `x` and `y`, equal by `gate` (which also names the case split of the lemmas).
      // Merges `x` and `y`, equal by gates `gate` and `other` (whose kinds name the case splits of the lemmas).
      const auto merge {[&](const congruence_gate& gate, const congruence_gate& other, literal x, literal y) {
                          const literal o1 {congruence_repr_literal(x.code, parent, parity)};
                          const literal o2 {congruence_repr_literal(y.code, parent, parity)};
                          if (o1 == o2) {
                            return true;
                          }
                          ++stats_.congruent_vars;
                          // `o1 == ~o2` fails here: its lemmas are the units `~o1` and `o1`.
                          if (!emit_congruence_equivalence(gate, other, o1, o2)) {
                            return false;
                          }
                          bool changed               {false};
                          static_cast<void>(congruence_union(o1, o2, parent, parity, uf_size, changed));
                          const std::uint32_t loser  {parent[o1.var()] == o1.var() ? o2.var() : o1.var()};
                          const std::uint32_t winner {loser == o1.var() ? o2.var() : o1.var()};
                          for (const std::uint32_t k : uses[loser]) {
                            if (state[k] == 1U) {
                              unlink(k);
                              state[k] = 2U;
                              queue.push_back(k);
                            }
                            if (state[k] != 0U) {
                              uses[winner].push_back(k);
                            }
                          }
                          uses[loser].clear();
                          uses[loser].shrink_to_fit();
                          return true;
                        }};
      const auto insert {[&](std::uint32_t g) {
                           literal alias           {};
                           // NOLINTNEXTLINE(clang-analyzer-core.NonNullParamChecker): `g < gates.size()`
                           const std::uint8_t kind {normalize_congruence_gate(gates[g], parent, parity, alias)};
                           if (kind != 1U) {
                             state[g] = 0;
                             if (kind == 2U) {
                               return merge(gates[g], gates[g], gates[g].output, alias);
                             }
                             if (kind == 3U) {
                               // `y = x & ~x & ...`: assigning `y` propagates both `x` and `~x`.
                               const clause unit {~gates[g].output};
                               if (!emit_congruence_lemma(unit, gates[g], gates[g])) {
                                 return false;
                               }
                             }
                             return true;
                           }
                           std::uint64_t h {static_cast<std::uint64_t>(gates[g].kind) + 0x9e3779b97f4a7c15U};
                           for (const literal l : gates[g].inputs) {
                             h  = (h ^ l.code) * 0x100000001b3U;
                             h ^= h >> 29U;
                           }
                           std::vector<std::uint32_t>& bucket {table[h & (bucket_count - 1U)]};
                           for (const std::uint32_t other : bucket) {
                             ++ticks;
                             if (same_congruence_signature(gates[g], gates[other])) {
                               state[g] = 0;
                               return merge(gates[g], gates[other], gates[g].output, gates[other].output);
                             }
                           }
                           hash_of[g] = h;
                           state[g]   = 1;
                           bucket.push_back(g);
                           return true;
                         }};
      for (std::uint32_t g {0}; g < gate_count; ++g) {
        ++ticks;
        if (!insert(g)) {
          return false;
        }
        while (!queue.empty()) {
          const std::uint32_t k {queue.back()};
          queue.pop_back();
          ++ticks;
          if (!insert(k)) {
            return false;
          }
        }
      }
      stats_.congruence_ticks += ticks;
      return true; // a lemma that became a unit was propagated by `add_clause_raw`
    }

    //! \brief Adds the binary clauses `a <=> b` for the outputs `a` and `b` of gates `g` and `h` with the same
    //!        normalised signature. Returns false when the root assignment refutes them.
    constexpr bool emit_congruence_equivalence(const congruence_gate& g,
                                               const congruence_gate& h,
                                               literal                a,
                                               literal                b)
    {
      const clause forward  {~a, b};
      const clause backward {a, ~b};
      return emit_congruence_lemma(forward, g, h) && emit_congruence_lemma(backward, g, h);
    }

    //! \brief Adds `target`, implied by gates `g` and `h`, after the DRAT lemmas that make it RUP: case splits on
    //!        the condition of a gate extracted as an ITE and on all inputs but the last of an XOR, resolved level by
    //!        level (with those literals fixed, the gates' clauses propagate `target`). Returns false when the root
    //!        assignment refutes it.
    constexpr bool emit_congruence_lemma(const clause&          target,
                                         const congruence_gate& g,
                                         const congruence_gate& h)
    {
      if (options_.record_proof) {
        // A split on a variable of `target` is implied by the RUP check's negation of `target`: skipping it keeps the
        // steps non-tautological (and a target that repeats a literal, from `x <=> ~x`, is logged once).
        clause step_base;
        for (const literal l : target) {
          if (std::ranges::find(step_base, l) == step_base.end()) {
            step_base.push_back(l);
          }
        }
        std::vector<literal> split;
        const auto           add_split {[&split, &step_base](literal l) {
                                          const auto same_var {[l](literal m) { return m.var() == l.var(); }};
                                          if (std::ranges::none_of(split, same_var) && std::ranges::none_of(step_base, same_var)) {
                                            split.push_back(l);
                                          }
                                        }};
        for (const congruence_gate* gate : {&g, &h}) {
          if (gate->from_ite) {
            add_split(gate->condition);
          }
          if (gate->kind == congruence_gate_kind::xor_gate) {
            for (std::size_t i {0}; i + 1U < gate->inputs.size(); ++i) {
              add_split(gate->inputs[i]);
            }
          }
        }
        std::vector<clause> steps;
        for (std::size_t level {split.size()}; level > 0; --level) {
          for (std::uint32_t mask {0}; mask < (std::uint32_t {1} << level); ++mask) {
            clause step {step_base};
            for (std::size_t i {0}; i < level; ++i) {
              step.push_back(((mask >> i) & 1U) != 0U ? ~split[i] : split[i]);
            }
            log_addition(step);
            steps.push_back(std::move(step));
          }
        }
        log_addition(step_base);
        for (clause& step : steps) {
          proof_.push_back(proof_step {.deletion = true, .literals = std::move(step)});
        }
      }
      return add_clause_raw(target);
    }

    //! \brief Propagates root units queued on `trail_` from `prop_head` across `occ` while watches are disconnected.
    constexpr bool propagate_occ_units(std::vector<std::vector<occ_entry>>& occ,
                                       std::vector<std::uint32_t>&          worklist,
                                       std::size_t&                         prop_head)
    {
      while (prop_head < trail_.size()) {
        const literal true_lit  {trail_[prop_head]};
        const literal false_lit {~true_lit};
        ++prop_head;
        for (const occ_entry& e : occ[true_lit.code]) {
          if (!is_deleted(e.ref)) {
            remove_clause(e.ref);
          }
        }
        occ[true_lit.code].clear();
        const std::vector<occ_entry> affected {std::move(occ[false_lit.code])};
        occ[false_lit.code].clear();
        for (const occ_entry& e : affected) {
          const std::uint32_t c {e.ref};
          if (is_deleted(c)) {
            continue;
          }
          scratch_.clear();
          bool                satisfied {false};
          const std::uint32_t size      {size_of(c)};
          for (std::uint32_t k {0}; k < size; ++k) {
            const literal     l   {lit(c, k)};
            const std::int8_t val {values_[l.code]};
            if (val > 0) {
              satisfied = true;
              break;
            }
            if (val == 0) {
              scratch_.push_back(l);
            }
          }
          if (satisfied) {
            remove_clause(c);
            continue;
          }
          if (scratch_.empty()) {
            ok_ = false;
            log_addition({});
            return false;
          }
          if (scratch_.size() == 1) {
            const literal unit {scratch_[0]};
            log_addition(scratch_);
            remove_clause(c);
            assign(unit, no_clause);
            continue;
          }
          const bool          learnt {is_learnt(c)};
          const std::uint32_t lbd    {std::min(lbd_of(c), static_cast<std::uint32_t>(scratch_.size()))};
          const float         act    {activity_of(c)};
          const std::uint32_t nref   {allocate(scratch_, learnt, lbd)};
          set_activity(nref, act);
          log_addition(scratch_);
          remove_clause(c);
          if (learnt) {
            learnts_.push_back(nref);
          }
          else {
            clauses_.push_back(nref);
          }
          register_occ(nref, occ);
          worklist.push_back(nref);
        }
      }
      return true;
    }

    //! \brief Bounded forward subsumption and self-subsuming strengthening over `worklist`.
    constexpr bool run_subsumption(std::vector<std::vector<occ_entry>>& occ,
                                   std::vector<std::uint32_t>&          worklist,
                                   std::size_t&                         prop_head,
                                   std::uint64_t&                       checks,
                                   std::uint64_t                        check_budget)
    {
      constexpr std::uint32_t max_subsume_size                     {64};
      constexpr std::size_t   max_occ_scan                         {256};
      // Bucket-sort initial worklist by clause length in O(N) so shorter clauses subsume/strengthen longer ones first.
      std::array<std::size_t, max_subsume_size + 2> bucket_offsets {};
      std::uint32_t                                 max_len        {0};
      for (const std::uint32_t c : worklist) {
        const std::uint32_t sz {size_of(c)};
        if (!is_deleted(c) && sz <= max_subsume_size) {
          ++bucket_offsets[sz + 1U];
          max_len = std::max(max_len, sz);
        }
      }
      for (std::uint32_t s {1}; s <= max_len; ++s) {
        bucket_offsets[s + 1U] += bucket_offsets[s];
      }
      std::vector<std::uint32_t> ordered(bucket_offsets[max_len + 1U]);
      for (const std::uint32_t c : worklist) {
        const std::uint32_t sz {size_of(c)};
        if (!is_deleted(c) && sz <= max_subsume_size) {
          ordered[bucket_offsets[sz]++] = c;
        }
      }
      worklist = std::move(ordered);
      std::vector<occ_entry>* const occ_data {occ.data()};
      std::uint8_t* const           marks    {lit_marks_.data()};
      for (std::size_t wi {0}; wi < worklist.size() && checks < check_budget; ++wi) {
        const std::uint32_t c {worklist[wi]};
        if (is_deleted(c)) {
          continue;
        }
        const std::uint32_t* arena    {arena_.data()};
        const std::uint32_t  c_size   {arena[c]};
        const std::uint32_t* clits    {arena + c + header_words};
        std::uint32_t        l_min    {clits[0]};
        std::size_t          best_occ {occ_data[l_min].size() + occ_data[l_min ^ 1U].size()};
        std::uint64_t        c_sig    {std::uint64_t {1} << ((l_min >> 1U) & 63U)};
        for (std::uint32_t k {1}; k < c_size; ++k) {
          const std::uint32_t code  {clits[k]};
          c_sig |= std::uint64_t {1} << ((code >> 1U) & 63U);
          const std::size_t   count {occ_data[code].size() + occ_data[code ^ 1U].size()};
          if (count < best_occ) {
            best_occ = count;
            l_min    = code;
          }
        }
        for (std::uint32_t k {0}; k < c_size; ++k) {
          const std::uint32_t code {clits[k]};
          marks[code]      = 1;
          marks[code ^ 1U] = 2;
        }
        bool                               derived_unit {false};
        const std::array<std::uint32_t, 2> probe_codes  {l_min, l_min ^ 1U};
        for (const std::uint32_t probe_code : probe_codes) {
          const std::size_t limit {std::min(occ_data[probe_code].size(), max_occ_scan)};
          for (std::size_t oi {0}; oi < limit && checks < check_budget; ++oi) {
            const occ_entry e {occ_data[probe_code][oi]};
            if (e.size < c_size || (c_sig & ~e.sig) != 0 || e.ref == c || is_deleted(e.ref)) {
              continue;
            }
            ++checks;
            std::uint32_t        matched {0};
            std::uint32_t        flips   {0};
            std::uint32_t        flipped {0};
            const std::uint32_t  d       {e.ref};
            const std::uint32_t* dlits   {arena + d + header_words};
            for (std::uint32_t k {0}; k < e.size; ++k) {
              const std::uint32_t code {dlits[k]};
              const std::uint8_t  m    {marks[code]};
              if (m == 1) {
                ++matched;
              }
              else if (m == 2) {
                ++flips;
                flipped = code;
              }
            }
            if (matched + flips != c_size) {
              continue;
            }
            if (flips == 0) {
              if (is_learnt(c) && !is_learnt(d)) {
                arena_[c + 1] &= ~learnt_flag;
                clauses_.push_back(c);
              }
              remove_clause(d);
              ++stats_.subsumed_clauses;
            }
            else if (flips == 1) {
              scratch_.clear();
              for (std::uint32_t k {0}; k < e.size; ++k) {
                if (dlits[k] != flipped) {
                  scratch_.push_back(literal {dlits[k]});
                }
              }
              ++stats_.strengthened_clauses;
              if (scratch_.size() == 1) {
                const literal unit {scratch_[0]};
                log_addition(scratch_);
                remove_clause(d);
                assign(unit, no_clause);
                derived_unit = true;
                break;
              }
              const bool          d_learnt {is_learnt(d)};
              const std::uint32_t d_lbd    {std::min(lbd_of(d), static_cast<std::uint32_t>(scratch_.size()))};
              const float         d_act    {activity_of(d)};
              const std::uint32_t nref     {allocate(scratch_, d_learnt, d_lbd)};
              arena = arena_.data(); // `allocate` may have reallocated `arena_`
              set_activity(nref, d_act);
              log_addition(scratch_);
              remove_clause(d);
              if (d_learnt) {
                learnts_.push_back(nref);
              }
              else {
                clauses_.push_back(nref);
              }
              register_occ(nref, occ);
              worklist.push_back(nref);
            }
          }
          if (derived_unit) {
            break;
          }
        }
        clits = arena_.data() + c + header_words;
        for (std::uint32_t k {0}; k < c_size; ++k) {
          const std::uint32_t code {clits[k]};
          marks[code]      = 0;
          marks[code ^ 1U] = 0;
        }
        if (derived_unit && !propagate_occ_units(occ, worklist, prop_head)) {
          return false;
        }
      }
      return true;
    }

    //! \brief Detects a functional gate for `v`; AND/OR use three clauses, while the four-row form covers XOR, ITE
    //!        and every other two-input Boolean definition.
    constexpr std::size_t detect_gate(std::uint32_t                              v,
                                      const std::vector<std::vector<occ_entry>>& occ,
                                      std::array<std::uint32_t, 4>&              gate) const
    {
      const std::array<literal, 2> outputs {literal::positive(v), literal::negative(v)};
      for (std::size_t side {0}; side < outputs.size(); ++side) {
        const literal output   {outputs[side]};
        const literal opposite {outputs[side ^ 1U]};
        for (const occ_entry& entry : occ[output.code]) {
          if (is_deleted(entry.ref) || is_learnt(entry.ref) || entry.size != 3) {
            continue;
          }
          const std::uint32_t    c           {entry.ref};
          std::array<literal, 2> inputs      {};
          std::size_t            input_count {0};
          for (std::uint32_t k {0}; k < 3; ++k) {
            if (lit(c, k) != output) {
              inputs[input_count++] = lit(c, k);
            }
          }
          std::array<std::uint32_t, 2> binaries {};
          std::size_t                  found    {0};
          for (std::size_t i {0}; i < inputs.size(); ++i) {
            const literal input  {inputs[i]};
            const literal wanted {~input};
            for (const occ_entry& binary : occ[opposite.code]) {
              if (is_deleted(binary.ref) || is_learnt(binary.ref) || binary.size != 2) {
                continue;
              }
              bool has_wanted {false};
              for (std::uint32_t k {0}; k < 2; ++k) {
                has_wanted = has_wanted || lit(binary.ref, k) == wanted;
              }
              if (has_wanted) {
                binaries[found++] = binary.ref;
                break;
              }
            }
            if (found != i + 1U) {
              break;
            }
          }
          if (found == 2) {
            gate[0] = c;
            gate[1] = binaries[0];
            gate[2] = binaries[1];
            return 3;
          }
        }
      }
      std::vector<std::uint32_t> ternaries;
      for (const literal output : outputs) {
        for (const occ_entry& entry : occ[output.code]) {
          if (!is_deleted(entry.ref) && !is_learnt(entry.ref) && entry.size == 3) {
            ternaries.push_back(entry.ref);
          }
        }
      }
      for (const std::uint32_t anchor : ternaries) {
        std::array<std::uint32_t, 2> variables {no_var, no_var};
        for (std::uint32_t k {0}; k < 3; ++k) {
          const literal l {lit(anchor, k)};
          if (l.var() != v) {
            const std::size_t i {variables[0] == no_var ? 0U : 1U};
            variables[i] = l.var();
          }
        }
        std::array<std::uint32_t, 4> rows      {no_clause, no_clause, no_clause, no_clause};
        std::size_t                  row_count {0};
        for (const std::uint32_t c : ternaries) {
          std::array<int, 2> input_sign {-1, -1};
          bool               match      {true};
          for (std::uint32_t k {0}; k < 3; ++k) {
            const literal l {lit(c, k)};
            if (l.var() == v) {
              continue;
            }
            if (l.var() == variables[0]) {
              input_sign[0] = l.sign() ? 1 : 0;
            }
            else if (l.var() == variables[1]) {
              input_sign[1] = l.sign() ? 1 : 0;
            }
            else {
              match = false;
            }
          }
          if (!match) {
            continue;
          }
          const std::size_t row {static_cast<std::size_t>(input_sign[0] + (2 * input_sign[1]))};
          if (rows[row] == no_clause) {
            rows[row] = c;
            ++row_count;
          }
        }
        if (row_count == 4) {
          for (std::size_t k {0}; k < 4; ++k) {
            gate[k] = rows[k];
          }
          return 4;
        }
      }
      for (const std::uint32_t anchor : ternaries) {
        for (const std::uint32_t selector : {lit(anchor, 0).var(), lit(anchor, 1).var(), lit(anchor, 2).var()}) {
          if (selector == v) {
            continue;
          }
          std::array<std::vector<std::uint32_t>, 2> sides             {};
          bool                                      all_have_selector {true};
          for (const std::uint32_t c : ternaries) {
            bool found {false};
            for (std::uint32_t k {0}; k < 3; ++k) {
              const literal l {lit(c, k)};
              if (l.var() == selector) {
                sides[l.sign() ? 1U : 0U].push_back(c);
                found = true;
                break;
              }
            }
            all_have_selector = all_have_selector && found;
          }
          if (!all_have_selector || sides[0].size() != 2 || sides[1].size() != 2) {
            continue;
          }
          bool valid {true};
          for (const auto& side : sides) {
            std::uint32_t branch      {no_var};
            int           output_sign {-1};
            int           branch_sign {-1};
            for (const std::uint32_t c : side) {
              for (std::uint32_t k {0}; k < 3; ++k) {
                const literal l {lit(c, k)};
                if (l.var() == v) {
                  const bool first_output {output_sign < 0};
                  const auto output_ok    {
                    static_cast<unsigned>(first_output)
                    + static_cast<unsigned>(output_sign != static_cast<int>(l.sign()))};
                  valid       = (static_cast<unsigned>(valid) * static_cast<unsigned>(output_ok != 0U)) != 0U;
                  output_sign = l.sign() ? 1 : 0;
                }
                else if (l.var() != selector) {
                  const auto variable_ok {
                    static_cast<unsigned>(branch == no_var) + static_cast<unsigned>(branch == l.var())};
                  valid = (static_cast<unsigned>(valid) * static_cast<unsigned>(variable_ok != 0U)) != 0U;
                  const bool first_branch {branch_sign < 0};
                  const auto branch_ok    {
                    static_cast<unsigned>(first_branch)
                    + static_cast<unsigned>(branch_sign != static_cast<int>(l.sign()))};
                  valid       = (static_cast<unsigned>(valid) * static_cast<unsigned>(branch_ok != 0U)) != 0U;
                  branch      = l.var();
                  branch_sign = l.sign() ? 1 : 0;
                }
              }
            }
          }
          if (valid) {
            gate[0] = sides[0][0];
            gate[1] = sides[0][1];
            gate[2] = sides[1][0];
            gate[3] = sides[1][1];
            return 4;
          }
        }
      }
      return 0;
    }

    //! \brief Bounded variable elimination (clause distribution with non-increasing clause count and bounded
    //!        resolvent length / literal growth) over unfrozen variables in `touched`.
    constexpr bool run_bve(std::vector<std::vector<occ_entry>>& occ,
                           std::vector<std::uint32_t>&          next_subsume,
                           std::vector<std::uint8_t>&           touched,
                           std::size_t&                         prop_head,
                           std::uint64_t&                       work,
                           std::uint64_t                        work_budget,
                           std::uint64_t&                       eliminated_now)
    {
      constexpr std::size_t                      max_occ_per_side  {32};
      constexpr std::size_t                      max_bve_score     {max_occ_per_side * max_occ_per_side};
      constexpr std::size_t                      max_resolvent_len {32};
      constexpr std::size_t                      max_lit_growth    {32};
      const std::uint32_t                        n                 {num_vars()};
      const std::vector<occ_entry>* const        occ_data          {occ.data()};
      std::array<std::size_t, max_bve_score + 2> score_offsets     {};
      std::vector<std::uint32_t>                 raw_candidates;
      std::vector<std::size_t>                   raw_scores;
      raw_candidates.reserve(n);
      raw_scores.reserve(n);
      std::size_t max_sc {0};
      for (std::uint32_t v {0}; v < n; ++v) {
        if (touched[v] == 0 || eliminated_[v] != 0 || frozen_[v] != 0 || values_[literal::positive(v).code] != 0) {
          continue;
        }
        touched[v] = 0;
        const std::size_t pc {occ_data[literal::positive(v).code].size()};
        const std::size_t nc {occ_data[literal::negative(v).code].size()};
        if (pc + nc == 0) {
          continue;
        }
        if (pc <= max_occ_per_side && nc <= max_occ_per_side) {
          const std::size_t sc {pc * nc};
          raw_candidates.push_back(v);
          raw_scores.push_back(sc);
          ++score_offsets[sc + 1U];
          max_sc = std::max(max_sc, sc);
        }
      }
      for (std::size_t s {0}; s <= max_sc; ++s) {
        score_offsets[s + 1U] += score_offsets[s];
      }
      std::vector<std::uint32_t> candidates(raw_candidates.size());
      for (std::size_t i {0}; i < raw_candidates.size(); ++i) {
        candidates[score_offsets[raw_scores[i]]++] = raw_candidates[i];
      }
      std::vector<std::uint32_t> pos_clauses;
      std::vector<std::uint32_t> neg_clauses;
      pos_clauses.reserve(max_occ_per_side);
      neg_clauses.reserve(max_occ_per_side);
      std::vector<literal>                        res_buf;
      std::vector<std::size_t>                    res_ends;
      for (const std::uint32_t v : candidates) {
        if (work >= work_budget) {
          break;
        }
        const literal pos {literal::positive(v)};
        const literal neg {literal::negative(v)};
        if (values_[pos.code] != 0) {
          continue;
        }
        std::size_t p         {0};
        std::size_t q         {0};
        std::size_t orig_lits {0};
        pos_clauses.clear();
        neg_clauses.clear();
        for (const occ_entry& e : occ_data[pos.code]) {
          if (!is_deleted(e.ref) && !is_learnt(e.ref)) {
            pos_clauses.push_back(e.ref);
            ++p;
            orig_lits       += e.size;
          }
        }
        for (const occ_entry& e : occ_data[neg.code]) {
          if (!is_deleted(e.ref) && !is_learnt(e.ref)) {
            neg_clauses.push_back(e.ref);
            ++q;
            orig_lits       += e.size;
          }
        }
        if (p + q == 0) {
          continue;
        }
        std::array<std::uint32_t, 4> gate         {};
        const std::size_t            gate_size    {options_.gates ? detect_gate(v, occ, gate) : 0U};
        if (gate_size == 0 && (p > 10U || q > 10U)) {
          continue;
        }
        const std::size_t            orig_clauses    {p + q};
        const std::size_t            resolvent_limit {gate_size != 0 ? max_resolvent_len : 16U};
        const std::size_t            growth_limit    {gate_size != 0 ? max_lit_growth : 16U};
        // Zero-allocation dry-run: count non-tautological resolvents and literals before allocating anything.
        std::size_t                res_count         {0};
        std::size_t                res_lits          {0};
        bool                       too_big           {false};
        const std::uint32_t* const arena             {arena_.data()};
        std::uint8_t* const        marks             {lit_marks_.data()};
        for (std::size_t pi {0}; pi < p; ++pi) {
          const std::uint32_t  cp      {pos_clauses[pi]};
          const std::uint32_t  cp_size {arena[cp]};
          const std::uint32_t* cp_lits {arena + cp + header_words};
          for (std::uint32_t k {0}; k < cp_size; ++k) {
            if (cp_lits[k] != pos.code) {
              marks[cp_lits[k]] = 1;
            }
          }
          for (std::size_t ni {0}; ni < q; ++ni) {
            const std::uint32_t  cn        {neg_clauses[ni]};
            ++work;
            bool cp_gate                   {false};
            bool cn_gate                   {false};
            for (std::size_t g {0}; g < gate_size; ++g) {
              cp_gate = cp_gate || gate[g] == cp;
              cn_gate = cn_gate || gate[g] == cn;
            }
            if (gate_size != 0 && cp_gate == cn_gate) {
              continue;
            }
            std::size_t          len       {cp_size - 1U};
            bool                 tautology {false};
            const std::uint32_t  cn_size   {arena[cn]};
            const std::uint32_t* cn_lits   {arena + cn + header_words};
            for (std::uint32_t k {0}; k < cn_size; ++k) {
              const std::uint32_t code {cn_lits[k]};
              if (code == neg.code) {
                continue;
              }
              if (marks[code ^ 1U] != 0) {
                tautology = true;
                break;
              }
              if (marks[code] == 0) {
                ++len;
              }
            }
            if (!tautology) {
              if (len > resolvent_limit || res_count >= orig_clauses
                  || res_lits + len > orig_lits + growth_limit) {
                too_big = true;
                break;
              }
              ++res_count;
              res_lits += len;
            }
          }
          for (std::uint32_t k {0}; k < cp_size; ++k) {
            if (cp_lits[k] != pos.code) {
              marks[cp_lits[k]] = 0;
            }
          }
          if (too_big) {
            break;
          }
        }
        if (too_big) {
          continue;
        }
        // Build the accepted resolvents into the reused flat buffer.
        res_buf.clear();
        res_ends.clear();
        for (std::size_t pi {0}; pi < p; ++pi) {
          const std::uint32_t  cp      {pos_clauses[pi]};
          const std::uint32_t  cp_size {arena[cp]};
          const std::uint32_t* cp_lits {arena + cp + header_words};
          for (std::uint32_t k {0}; k < cp_size; ++k) {
            if (cp_lits[k] != pos.code) {
              marks[cp_lits[k]] = 1;
            }
          }
          for (std::size_t ni {0}; ni < q; ++ni) {
            const std::uint32_t  cn      {neg_clauses[ni]};
            bool                 cp_gate {false};
            bool                 cn_gate {false};
            for (std::size_t g {0}; g < gate_size; ++g) {
              cp_gate = cp_gate || gate[g] == cp;
              cn_gate = cn_gate || gate[g] == cn;
            }
            if (gate_size != 0 && cp_gate == cn_gate) {
              continue;
            }
            const std::size_t    start   {res_buf.size()};
            for (std::uint32_t k {0}; k < cp_size; ++k) {
              if (cp_lits[k] != pos.code) {
                res_buf.push_back(literal {cp_lits[k]});
              }
            }
            bool                 tautology {false};
            const std::uint32_t  cn_size   {arena[cn]};
            const std::uint32_t* cn_lits   {arena + cn + header_words};
            for (std::uint32_t k {0}; k < cn_size; ++k) {
              const std::uint32_t code {cn_lits[k]};
              if (code == neg.code) {
                continue;
              }
              if (marks[code ^ 1U] != 0) {
                tautology = true;
                break;
              }
              if (marks[code] == 0) {
                res_buf.push_back(literal {code});
              }
            }
            if (tautology) {
              res_buf.resize(start);
            }
            else {
              res_ends.push_back(res_buf.size());
            }
          }
          for (std::uint32_t k {0}; k < cp_size; ++k) {
            if (cp_lits[k] != pos.code) {
              marks[cp_lits[k]] = 0;
            }
          }
        }
        // Commit: log and add resolvents while parent clauses are still live in the proof, then push parents to the
        // reconstruction stack and detach them from the active database.
        std::size_t start {0};
        for (const std::size_t end : res_ends) {
          scratch_.clear();
          bool satisfied {false};
          for (std::size_t k {start}; k < end; ++k) {
            const literal     l   {res_buf[k]};
            const std::int8_t val {values_[l.code]};
            if (val > 0) {
              satisfied = true;
              break;
            }
            if (val == 0) {
              scratch_.push_back(l);
            }
          }
          start = end;
          if (satisfied) {
            continue;
          }
          if (scratch_.empty()) {
            ok_ = false;
            log_addition({});
            return false;
          }
          if (scratch_.size() == 1) {
            log_addition(scratch_);
            assign(scratch_[0], no_clause);
            continue;
          }
          log_addition(scratch_);
          const std::uint32_t nref {allocate(scratch_, false, 0)};
          clauses_.push_back(nref);
          register_occ(nref, occ);
          next_subsume.push_back(nref);
          for (const literal l : scratch_) {
            touched[l.var()] = 1;
          }
        }
        for (std::size_t pi {0}; pi < p; ++pi) {
          const std::uint32_t cp    {pos_clauses[pi]};
          clause              saved {literals_of(cp)};
          for (const literal l : saved) {
            touched[l.var()] = 1;
          }
          extend_stack_.push_back(extend_entry {.witness = pos, .lits = std::move(saved)});
          detach_eliminated(cp);
        }
        for (std::size_t ni {0}; ni < q; ++ni) {
          const std::uint32_t cn    {neg_clauses[ni]};
          clause              saved {literals_of(cn)};
          for (const literal l : saved) {
            touched[l.var()] = 1;
          }
          extend_stack_.push_back(extend_entry {.witness = neg, .lits = std::move(saved)});
          detach_eliminated(cn);
        }
        occ[pos.code].clear();
        occ[neg.code].clear();
        eliminated_[v] = 1;
        ++stats_.eliminated_vars;
        if (gate_size != 0) {
          ++stats_.gate_eliminated_vars;
        }
        ++eliminated_now;
        if (!propagate_occ_units(occ, next_subsume, prop_head)) {
          return false;
        }
      }
      return true;
    }

    //! \brief Disconnects watches, runs occurrence-list subsumption/strengthening and/or BVE, cleans learnt clauses,
    //!        and reconnects watches.
    constexpr bool run_occ_simplification(bool          do_subsume,
                                          bool          do_elim,
                                          std::uint64_t budget)
    {
      // Substitution would rename the variables of native pseudo-Boolean constraints, which keep their literals.
      if (options_.substitute && pb_.empty() && !substitute_binary_sccs()) {
        return false;
      }
      if (!do_subsume && !do_elim) {
        collect_garbage_if_needed();
        return true;
      }
      for (std::vector<bin_watcher>& list : bin_watches_) {
        list.clear();
      }
      for (std::vector<watcher>& list : watches_) {
        list.clear();
      }
      const std::size_t        lit_count {std::size_t {2} *num_vars()};
      std::vector<std::size_t> occ_counts(lit_count, 0);
      for (const std::uint32_t c : clauses_) {
        const std::uint32_t size {size_of(c)};
        for (std::uint32_t k {0}; k < size; ++k) {
          ++occ_counts[lit(c, k).code];
        }
      }
      for (const std::uint32_t c : learnts_) {
        const std::uint32_t size {size_of(c)};
        for (std::uint32_t k {0}; k < size; ++k) {
          ++occ_counts[lit(c, k).code];
        }
      }
      std::vector<std::vector<occ_entry>> occ(lit_count);
      for (std::size_t l {0}; l < lit_count; ++l) {
        occ[l].reserve(occ_counts[l]);
      }
      std::vector<std::uint32_t> worklist;
      worklist.reserve(clauses_.size() + learnts_.size());
      for (const std::uint32_t c : clauses_) {
        register_occ(c, occ);
        worklist.push_back(c);
      }
      for (const std::uint32_t c : learnts_) {
        register_occ(c, occ);
        worklist.push_back(c);
      }
      std::vector<std::uint8_t> touched(num_vars(), 1);
      std::size_t               prop_head {trail_.size()};
      std::uint64_t             work      {0};
      for (int round {0}; round < 2 && work < budget; ++round) {
        if (do_subsume && !worklist.empty()) {
          if (!run_subsumption(occ, worklist, prop_head, work, budget)) {
            return false;
          }
        }
        worklist.clear();
        std::uint64_t eliminated_now {0};
        if (do_elim && work < budget) {
          if (!run_bve(occ, worklist, touched, prop_head, work, budget, eliminated_now)) {
            return false;
          }
        }
        if (eliminated_now == 0) {
          break;
        }
      }
      // Compact irredundant clauses.
      std::size_t kept_clauses {0};
      for (const std::uint32_t c : clauses_) {
        if (!is_deleted(c)) {
          clauses_[kept_clauses] = c;
          ++kept_clauses;
        }
      }
      clauses_.resize(kept_clauses);
      // Compact learnt clauses: drop deleted, promoted-to-irredundant, and any clause touching an eliminated variable.
      // Root-satisfied and root-false literals were already simplified across `occ` by `propagate_occ_units`.
      std::size_t kept_learnts {0};
      for (const std::uint32_t c : learnts_) {
        if (is_deleted(c) || !is_learnt(c)) {
          continue;
        }
        bool                drop {false};
        const std::uint32_t size {size_of(c)};
        for (std::uint32_t k {0}; k < size; ++k) {
          if (eliminated_[lit(c, k).var()] != 0) {
            drop = true;
            break;
          }
        }
        if (drop) {
          remove_clause(c);
          continue;
        }
        learnts_[kept_learnts] = c;
        ++kept_learnts;
      }
      learnts_.resize(kept_learnts);
      for (const std::uint32_t c : clauses_) {
        attach(c);
      }
      for (const std::uint32_t c : learnts_) {
        attach(c);
      }
      propagated_       = trail_.size();
      logged_trail_     = trail_.size();
      simplified_trail_ = trail_.size();
      collect_garbage_if_needed();
      return true;
    }

    //! \brief Preprocessing before the first solve: root simplification, gate congruence closure, failed-literal
    //!        probing, subsumption / self-subsuming strengthening, and bounded variable elimination.
    constexpr void preprocess()
    {
      preprocessed_ = true;
      simplify();
      if (options_.congruence) {
        // The merges become binary equivalences, which the occurrence-list pass below substitutes.
        if (!run_congruence_closure()) {
          return;
        }
        simplify();
      }
      if (options_.probe) {
        const std::uint64_t p_budget {std::clamp<std::uint64_t>(std::uint64_t {clauses_.size()} *8U, 2000U, 200000U)};
        if (!probe_failed_literals(p_budget)) {
          return;
        }
      }
      if (options_.substitute || options_.subsume || options_.eliminate) {
        const std::uint64_t occ_budget {std::clamp<std::uint64_t>(std::uint64_t {clauses_.size()} *64U, 20000U, 2000000U)};
        static_cast<void>(run_occ_simplification(options_.subsume, options_.eliminate, occ_budget));
      }
      last_bve_trail_          = trail_.size();
      last_vivify_trail_       = trail_.size();
      last_inprocess_props_    = stats_.propagations;
      last_learn_vivify_props_ = stats_.propagations;
    }

    //! \brief Propagates during vivification, skipping clause `ignored` and any clause already marked deleted.
    constexpr std::uint32_t propagate_vivify(std::uint32_t  ignored,
                                             std::uint64_t& props)
    {
      std::uint32_t* const                  arena       {arena_.data()};
      const std::int8_t* const              values      {values_.data()};
      const std::vector<bin_watcher>* const bin_watches {bin_watches_.data()};
      std::vector<watcher>* const           watches     {watches_.data()};
      while (propagated_ < trail_.size()) {
        const literal false_lit {~trail_[propagated_]};
        ++propagated_;
        ++props;
        ++stats_.propagations;
        const std::vector<bin_watcher>& blist {bin_watches[false_lit.code]};
        for (const bin_watcher bw : blist) {
          if (bw.ref == ignored || is_deleted(bw.ref)) {
            continue;
          }
          const std::int8_t val {values[bw.implied.code]};
          if (val < 0) {
            propagated_ = trail_.size();
            return bw.ref;
          }
          if (val == 0) {
            assign(bw.implied, bw.ref);
          }
        }
        std::vector<watcher>& list     {watches[false_lit.code]};
        watcher* const        wdata    {list.data()};
        std::size_t           i        {0};
        std::size_t           j        {0};
        const std::size_t     end      {list.size()};
        std::uint32_t         conflict {no_clause};
        while (i < end) {
          const watcher w {wdata[i]};
          if (values[w.blocker.code] > 0 || w.ref == ignored || is_deleted(w.ref)) {
            wdata[j++] = w;
            ++i;
            continue;
          }
          const std::uint32_t c    {w.ref};
          std::uint32_t*      lits {arena + c + header_words};
          if (lits[0] == false_lit.code) {
            lits[0] = lits[1];
            lits[1] = false_lit.code;
          }
          ++i;
          const literal first {lits[0]};
          const watcher kept  {.ref = c, .blocker = first};
          if (first != w.blocker && values[first.code] > 0) {
            wdata[j++] = kept;
            continue;
          }
          bool                moved {false};
          const std::uint32_t size  {arena[c]};
          for (std::uint32_t k {2}; k < size; ++k) {
            const std::uint32_t cand_code {lits[k]};
            if (values[cand_code] >= 0) {
              lits[1] = cand_code;
              lits[k] = false_lit.code;
              watches[cand_code].push_back(kept);
              moved = true;
              break;
            }
          }
          if (moved) {
            continue;
          }
          wdata[j++] = kept;
          if (values[first.code] < 0) {
            conflict = c;
            break;
          }
          assign(first, c);
        }
        while (i < end) {
          wdata[j++] = wdata[i++];
        }
        list.resize(j);
        if (conflict != no_clause) {
          propagated_ = trail_.size();
          return conflict;
        }
      }
      return no_clause;
    }

    //! \brief Walks `reason_` backwards from `seed_clause` (skipping `skip_var`) to collect the decision literals
    //!        responsible for a vivification implication or conflict; appends their negations to `out`.
    constexpr void vivify_collect_decisions(std::uint32_t seed_clause,
                                            std::uint32_t skip_var,
                                            clause&       out)
    {
      const std::uint32_t  seed_size {size_of(seed_clause)};
      const std::uint32_t* seed_lits {arena_.data() + seed_clause + header_words};
      for (std::uint32_t k {0}; k < seed_size; ++k) {
        const std::uint32_t u {literal {seed_lits[k]}.var()};
        if (u != skip_var && level_[u] > 0) {
          seen_[u] = 1;
        }
      }
      for (std::size_t k {trail_.size()}; k > trail_limits_[0]; --k) {
        const literal       tl {trail_[k - 1]};
        const std::uint32_t v  {tl.var()};
        if (seen_[v] == 0) {
          continue;
        }
        const std::uint32_t r {reason_[v]};
        if (r == no_clause) {
          out.push_back(~tl);
        }
        else {
          for (const std::uint32_t code : reason_codes(r, v)) {
            const std::uint32_t u {literal {code}.var()};
            if (u != v && level_[u] > 0) {
              seen_[u] = 1;
            }
          }
        }
        seen_[v] = 0;
      }
    }

    //! \brief Maps a core over canonical assumptions back to the caller's original assumption literals.
    constexpr void remap_core()
    {
      // Each core literal is a (substituted) assumption; it maps back to the first original assumption it came from.
      // One index by literal code keeps this linear: a scan of the assumptions per core literal was quadratic (MaxSAT
      // on SeanSafarpour divider: a core of 14k literals among 810k assumptions took 1.5 s).
      constexpr std::uint32_t wanted {std::numeric_limits<std::uint32_t>::max()};
      std::uint32_t           top    {0};
      for (const literal c : core_) {
        top = std::max(top, c.code);
      }
      std::vector<std::uint32_t> first(static_cast<std::size_t>(top) + 1U, 0U);
      for (const literal c : core_) {
        first[c.code] = wanted;
      }
      for (std::size_t k {assumptions_.size()}; k > 0; --k) {
        const literal a {assumptions_[k - 1]};
        if (a.code <= top && first[a.code] != 0U) {
          first[a.code] = static_cast<std::uint32_t>(k); // the last write is the first occurrence
        }
      }
      std::vector<literal> original;
      original.reserve(core_.size());
      for (const literal c : core_) {
        original.push_back(assumptions_original_[first[c.code] - 1U]);
      }
      core_ = std::move(original);
    }

    //! \brief Assigns a unit discovered during vivification at level 0, propagates it (ignoring deleted clauses), and
    //!        immediately logs any implied root units so their reasons may safely be deleted later in the same pass.
    constexpr bool propagate_vivified_unit(literal        u,
                                           std::uint64_t& props)
    {
      const std::size_t before {trail_.size()};
      assign(u, no_clause);
      if (propagate_vivify(no_clause, props) != no_clause) {
        ok_ = false;
        log_addition({});
        return false;
      }
      if (options_.record_proof) {
        for (std::size_t k {before + 1}; k < trail_.size(); ++k) {
          proof_.push_back(proof_step {.deletion = false, .literals = clause {trail_[k]}});
        }
      }
      for (std::size_t k {before + 1}; k < trail_.size(); ++k) {
        reason_[trail_[k].var()] = no_clause;
      }
      return true;
    }

    //! \brief Applies the result of vivifying clause `c` to `new_lits`.
    constexpr bool finish_vivify(std::uint32_t  c,
                                 const clause&  new_lits,
                                 std::uint64_t& props)
    {
      const std::uint32_t orig_size {size_of(c)};
      if (new_lits.size() == 1) {
        log_addition(new_lits);
        remove_clause(c);
        ++stats_.vivified_clauses;
        return propagate_vivified_unit(new_lits[0], props);
      }
      if (new_lits.size() < orig_size) {
        const bool          learnt {is_learnt(c)};
        const std::uint32_t lbd    {std::min(lbd_of(c), static_cast<std::uint32_t>(new_lits.size()))};
        const float         act    {learnt ? std::max(activity_of(c), static_cast<float>(clause_increment_)) : 0.0F};
        const std::uint32_t nref   {allocate(new_lits, learnt, lbd)};
        arena_[nref + 1] |= vivified_flag;
        set_activity(nref, act);
        log_addition(new_lits);
        remove_clause(c);
        attach(nref);
        if (learnt) {
          learnts_.push_back(nref);
        }
        else {
          clauses_.push_back(nref);
          ++irred_changes_;
        }
        ++stats_.vivified_clauses;
        return true;
      }
      arena_[c + 1] |= vivified_flag;
      return true;
    }

    //! \brief Vivifies a batch of clauses up to `prop_limit` propagations.
    constexpr bool vivify_batch(const std::vector<std::uint32_t>& candidates,
                                std::uint64_t&                    props,
                                std::uint64_t                     prop_limit)
    {
      clause vlits;
      clause kept_lits;
      clause derived;
      for (const std::uint32_t c : candidates) {
        if (props >= prop_limit) {
          break;
        }
        const std::uint32_t orig_size {size_of(c)};
        vlits.clear();
        bool root_sat                 {false};
        for (std::uint32_t k {0}; k < orig_size; ++k) {
          const literal     l   {lit(c, k)};
          const std::int8_t val {values_[l.code]};
          if (val > 0) {
            root_sat = true;
            break;
          }
          if (val == 0) {
            vlits.push_back(l);
          }
        }
        if (root_sat) {
          remove_clause(c);
          continue;
        }
        // Try literals whose negation triggers more binary propagations (then higher activity) first.
        std::ranges::sort(vlits, [this](literal a, literal b) {
                            const std::size_t ba {bin_watches_[a.code].size()};
                            const std::size_t bb {bin_watches_[b.code].size()};
                            if (ba != bb) {
                              return ba > bb;
                            }
                            return activity_[a.var()] > activity_[b.var()];
                          });
        kept_lits.clear();
        bool finished {false};
        for (const literal l : vlits) {
          const std::int8_t val {values_[l.code]};
          if (val > 0) {
            derived.clear();
            derived.push_back(l);
            vivify_collect_decisions(reason_[l.var()], l.var(), derived);
            cancel_speculative();
            // `l` was unassigned at level 0 and implied at level >= 1, so `derived` has >= 2 literals.
            static_cast<void>(finish_vivify(c, derived, props));
            finished = true;
            break;
          }
          if (val < 0) {
            continue; // redundant literal implied false by earlier ones
          }
          kept_lits.push_back(l);
          trail_limits_.push_back(static_cast<std::uint32_t>(trail_.size()));
          assign(~l, no_clause);
          const std::uint32_t conflict {propagate_vivify(c, props)};
          if (conflict != no_clause) {
            derived.clear();
            vivify_collect_decisions(conflict, no_var, derived);
            cancel_speculative();
            if (!finish_vivify(c, derived, props)) {
              return false;
            }
            finished = true;
            break;
          }
        }
        if (finished) {
          continue;
        }
        cancel_speculative();
        if (kept_lits.size() < orig_size) {
          if (!finish_vivify(c, kept_lits, props)) {
            return false;
          }
        }
        else {
          arena_[c + 1] |= vivified_flag;
        }
      }
      return true;
    }

    //! \brief Bounded inprocessing vivification of low-LBD learnt clauses and irredundant clauses.
    constexpr bool vivify_clauses(std::uint64_t prop_budget)
    {
      constexpr std::uint32_t max_vivify_lbd  {12};
      constexpr std::uint32_t max_vivify_size {100};
      if (trail_.size() > last_vivify_trail_) {
        for (const std::uint32_t c : clauses_) {
          arena_[c + 1] &= ~vivified_flag;
        }
        for (const std::uint32_t c : learnts_) {
          arena_[c + 1] &= ~vivified_flag;
        }
        last_vivify_trail_ = trail_.size();
      }
      std::vector<std::uint32_t> learnt_candidates;
      for (const std::uint32_t c : learnts_) {
        if ((arena_[c + 1] & vivified_flag) == 0 && lbd_of(c) <= max_vivify_lbd) {
          learnt_candidates.push_back(c);
        }
      }
      std::ranges::sort(learnt_candidates, [this](std::uint32_t a, std::uint32_t b) {
                          if (lbd_of(a) != lbd_of(b)) {
                            return lbd_of(a) < lbd_of(b);
                          }
                          return size_of(a) < size_of(b);
                        });
      std::vector<std::uint32_t> irred_candidates;
      for (const std::uint32_t c : clauses_) {
        const std::uint32_t sz {size_of(c)};
        if ((arena_[c + 1] & vivified_flag) == 0 && sz >= 3 && sz <= max_vivify_size) {
          irred_candidates.push_back(c);
        }
      }
      std::ranges::sort(irred_candidates, [this](std::uint32_t a, std::uint32_t b) { return size_of(a) < size_of(b); });
      std::uint64_t       props        {0};
      const std::uint64_t learnt_limit {irred_candidates.empty() ? prop_budget : ((prop_budget * 3U) / 4U)};
      if (!vivify_batch(learnt_candidates, props, learnt_limit)) {
        return false;
      }
      if (!vivify_batch(irred_candidates, props, prop_budget)) {
        return false;
      }
      const auto compact {[this](std::vector<std::uint32_t>& list) {
                            std::size_t kept {0};
                            for (const std::uint32_t c : list) {
                              if (!is_deleted(c)) {
                                list[kept] = c;
                                ++kept;
                              }
                            }
                            list.resize(kept);
                          }};
      compact(clauses_);
      compact(learnts_);
      sweep_all_watches();
      simplify();
      collect_garbage_if_needed();
      return true;
    }

    //! \brief Bounded vivification of the low-LBD learnt clauses at a stable-mode entry, at level 0: the light
    //!        always-on counterpart of the inprocessing vivification (which also covers irredundant clauses).
    constexpr bool vivify_learnt_clauses(std::uint64_t prop_budget)
    {
      if (trail_.size() > last_vivify_trail_) {
        for (const std::uint32_t c : learnts_) {
          arena_[c + 1] &= ~vivified_flag;
        }
        last_vivify_trail_ = trail_.size();
      }
      std::vector<std::uint32_t> candidates;
      for (const std::uint32_t c : learnts_) {
        if ((arena_[c + 1] & vivified_flag) == 0 && lbd_of(c) <= learn_vivify_max_lbd
            && size_of(c) <= learn_vivify_max_size) {
          candidates.push_back(c);
        }
      }
      std::ranges::sort(candidates, [this](std::uint32_t a, std::uint32_t b) {
                          if (lbd_of(a) != lbd_of(b)) {
                            return lbd_of(a) < lbd_of(b);
                          }
                          if (size_of(a) != size_of(b)) {
                            return size_of(a) < size_of(b);
                          }
                          return a < b;
                        });
      std::uint64_t props {0};
      if (!vivify_batch(candidates, props, prop_budget)) {
        return false;
      }
      scratch_vars_.clear();
      std::size_t kept {0};
      for (const std::uint32_t c : learnts_) {
        if (is_deleted(c)) {
          mark_dirty_watches(c);
        }
        else {
          learnts_[kept] = c;
          ++kept;
        }
      }
      learnts_.resize(kept);
      if (!scratch_vars_.empty()) {
        sweep_dirty_all_watches();
        collect_garbage_if_needed();
      }
      maybe_simplify_at_root();
      return true;
    }

    //! \brief Periodic bounded inprocessing at level 0: vivification, learnt-clause subsumption/strengthening, and
    //!        an additional BVE round when new units or irredundant clause shortenings appeared.
    constexpr bool inprocess()
    {
      cancel_until(0);
      simplify();
      if (learnts_.size() > max_learnts_) {
        reduce_learnts();
      }
      const std::uint64_t delta_props {stats_.propagations - last_inprocess_props_};
      if (options_.vivify) {
        const std::uint64_t v_budget {std::clamp<std::uint64_t>(delta_props / 6U, 4000U, 400000U)};
        if (!vivify_clauses(v_budget)) {
          return false;
        }
      }
      const bool do_elim {options_.eliminate
                          && (trail_.size() > last_bve_trail_ || irred_changes_ >= last_bve_irred_ + 8U)};
      const bool do_sub  {options_.subsume};
      const bool do_occ  {static_cast<unsigned>(options_.substitute) + static_cast<unsigned>(do_sub)
                          + static_cast<unsigned>(do_elim) != 0U};
      if (do_occ) {
        const std::uint64_t occ_budget {std::clamp<std::uint64_t>(delta_props / 8U, 10000U, 400000U)};
        if (!run_occ_simplification(do_sub, do_elim, occ_budget)) {
          return false;
        }
        if (do_elim) {
          last_bve_trail_ = trail_.size();
          last_bve_irred_ = irred_changes_;
        }
      }
      last_inprocess_props_ = stats_.propagations;
      inprocess_interval_   = std::min<std::uint64_t>(inprocess_interval_ + (inprocess_interval_ / 4U) + 500U, 8000U);
      next_inprocess_       = stats_.conflicts + inprocess_interval_;
      return true;
    }

    //! \brief Trims the learnt clauses down to `max_learnts_ / 2`. Binary clauses and current reasons always stay;
    //!        non-binary glue clauses (`LBD <= 2`) survive after conflict use and are demoted to tier 2 (`LBD = 3`)
    //!        once idle, so assumption-specific glue clauses do not pile up. With `options().tiers`, tier 2
    //!        (`LBD <= tier2_max_lbd`) stays protected for two reductions after each conflict use (`used` counter)
    //!        and otherwise enters the reducible pool behind the local tier (`LBD > tier2_max_lbd`), which is reduced
    //!        by activity first; otherwise the whole database is sorted by LBD, then activity, and the worst clauses
    //!        go.
    constexpr void reduce_learnts()
    {
      ++stats_.reductions;
      const std::size_t cap_before {max_learnts_};
      max_learnts_   += options_.reduce_increment;
      learnt_growth_ += options_.reduce_increment;
      for (const std::uint32_t c : learnts_) {
        if (size_of(c) > 2 && lbd_of(c) <= 2) {
          const std::uint32_t used {(arena_[c + 1] & used_mask) >> used_shift};
          if (used > 0) {
            arena_[c + 1] = (arena_[c + 1] & ~used_mask) | ((used - 1U) << used_shift);
          }
          else {
            set_lbd(c, 3);
            if (options_.tiers) {
              arena_[c + 1] = (arena_[c + 1] & ~used_mask) | used_one;
            }
          }
        }
      }
      if (!options_.tiers) {
        const std::size_t target {learnts_.size() - (cap_before / 2U)};
        std::ranges::sort(learnts_, [this](std::uint32_t a, std::uint32_t b) {
                            if (lbd_of(a) != lbd_of(b)) {
                              return lbd_of(a) > lbd_of(b);
                            }
                            return activity_of(a) < activity_of(b);
                          });
        scratch_vars_.clear();
        std::size_t removed {0};
        std::size_t kept    {0};
        for (const std::uint32_t c : learnts_) {
          if (removed < target && lbd_of(c) > 2 && !locked(c)) {
            mark_dirty_watches(c);
            remove_clause(c);
            ++removed;
          }
          else {
            learnts_[kept] = c;
            ++kept;
          }
        }
        learnts_.resize(kept);
        sweep_dirty_long_watches();
        collect_garbage_if_needed();
        return;
      }
      local_scratch_.clear();
      std::size_t removed {0};
      std::size_t kept    {0};
      for (const std::uint32_t c : learnts_) {
        const std::uint32_t lbd {lbd_of(c)};
        if (lbd <= 2 || locked(c)) {
          learnts_[kept] = c;
          ++kept;
          continue;
        }
        const std::uint32_t used {(arena_[c + 1] & used_mask) >> used_shift};
        if (lbd <= tier2_max_lbd && used > 0) {
          arena_[c + 1]  = (arena_[c + 1] & ~used_mask) | ((used - 1U) << used_shift);
          learnts_[kept] = c;
          ++kept;
          continue;
        }
        local_scratch_.push_back(c);
      }
      std::ranges::sort(local_scratch_, [this](std::uint32_t a, std::uint32_t b) {
                          const bool la {lbd_of(a) > tier2_max_lbd};
                          const bool lb {lbd_of(b) > tier2_max_lbd};
                          if (la != lb) {
                            return la;
                          }
                          if (!la && lbd_of(a) != lbd_of(b)) {
                            return lbd_of(a) > lbd_of(b);
                          }
                          if (activity_of(a) != activity_of(b)) {
                            return activity_of(a) < activity_of(b);
                          }
                          if (lbd_of(a) != lbd_of(b)) {
                            return lbd_of(a) > lbd_of(b);
                          }
                          return a < b;
                        });
      scratch_vars_.clear();
      const std::size_t target {learnts_.size() - (cap_before / 2U)};
      for (const std::uint32_t c : local_scratch_) {
        if (removed < target) {
          mark_dirty_watches(c);
          remove_clause(c);
          ++removed;
        }
        else {
          learnts_[kept] = c;
          ++kept;
        }
      }
      learnts_.resize(kept);
      sweep_dirty_long_watches();
      collect_garbage_if_needed();
    }

    //! \brief Whether the restart policy asks to restart now.
    [[nodiscard]] constexpr bool restart_due() const
    {
      if (options_.restarts == restart_policy::luby) {
        return conflicts_since_restart_ >= detail::luby(luby_index_) * options_.luby_unit;
      }
      if (focused_mode_uses_vmtf()) {
        // Kissat's focused-mode rule, which VMTF decisions rely on: restart as soon as the recent glue exceeds the
        // long-run glue by a 10% margin, after `floor(log10(restarts + 9))` conflicts (one or two in practice).
        std::uint64_t min_conflicts {0};
        for (std::uint64_t x {stats_.restarts + 9U}; x >= 10U; x /= 10U) {
          ++min_conflicts;
        }
        return conflicts_since_restart_ >= min_conflicts && lbd_fast_ > 1.10 * lbd_slow_;
      }
      return conflicts_since_restart_ >= 50 && lbd_fast_ > 1.25 * lbd_slow_;
    }

    //! \brief Updates the moving averages that drive Glucose restarts with a new learnt clause's LBD.
    constexpr void record_conflict(std::uint32_t lbd)
    {
      ++solve_conflicts_;
      ++lbd_samples_;
      ++conflicts_since_restart_;
      const double sample {static_cast<double>(lbd)};
      const double warm   {1.0 / static_cast<double>(lbd_samples_)};
      lbd_fast_ += std::max(warm, 1.0 / 32.0) * (sample - lbd_fast_);
      lbd_slow_ += std::max(warm, 1.0 / 16384.0) * (sample - lbd_slow_);
      const double depth {static_cast<double>(trail_.size())};
      trail_average_ += std::max(warm, 1.0 / 5000.0) * (depth - trail_average_);
      // Glucose's restart blocking: an unusually deep trail suggests a model is near, so hold off restarting.
      // Blocking belongs to the focused mode; stable mode keeps its own reluctant schedule.
      // VMTF's focused mode follows Kissat, which never blocks.
      if (!stable_mode_ && !focused_mode_uses_vmtf() && options_.restarts == restart_policy::glucose
          && solve_conflicts_ > options_.blocking_after
          && conflicts_since_restart_ >= 50
          && depth > 1.4 * trail_average_) {
        conflicts_since_restart_ = 0;
        ++stats_.blocked_restarts;
      }
    }

    //! \brief Whether mode alternation is in force: the option, and Glucose restarts (Luby keeps one mode).
    [[nodiscard]] constexpr bool modes_active() const noexcept
    {
      return options_.modes && options_.restarts == restart_policy::glucose;
    }

    //! \brief Toggles between focused and stable mode, doubling the segment length after each focused/stable pair
    //!        so both modes share equal conflict budgets.
    constexpr void switch_mode()
    {
      stable_mode_ = !stable_mode_;
      ++stats_.mode_switches;
      mode_conflicts_start_ = stats_.conflicts;
      if (stable_mode_) {
        randec_       = 0;
        next_rephase_ = stats_.conflicts + (rephase_interval_init * (rephase_count_ + 1U));
      }
      else {
        mode_interval_ = std::min(mode_interval_ * 2U, mode_interval_max);
      }
    }

    //! \brief Copies the newly changed suffix of the trail into `phases` (3-state: 0 unset, 1 false, 2 true).
    constexpr void save_phases(std::vector<std::uint8_t>& phases,
                               std::size_t                from) const
    {
      std::uint8_t* const  out   {phases.data()};
      const literal* const trail {trail_.data()};
      const std::size_t    depth {trail_.size()};
      for (std::size_t k {from}; k < depth; ++k) {
        const literal l {trail[k]};
        out[l.var()] = static_cast<std::uint8_t>(2U - static_cast<std::uint8_t>(l.sign()));
      }
    }

    //! \brief Updates the target (deepest since last rephase) and best phase records when the current trail sets a
    //!        new high-water mark.
    constexpr void record_phases()
    {
      const std::size_t depth {trail_.size()};
      if (depth > target_trail_) {
        save_phases(target_phase_, target_dirty_trail_);
        target_trail_       = depth;
        target_dirty_trail_ = depth;
      }
      if (depth > best_trail_) {
        save_phases(best_phase_, best_dirty_trail_);
        best_trail_       = depth;
        best_dirty_trail_ = depth;
      }
    }

    [[nodiscard]] constexpr std::uint64_t walk_random_u64() noexcept
    {
      std::uint64_t x {walk_random_state_};
      x                 ^= x >> 12U;
      x                 ^= x << 25U;
      x                 ^= x >> 27U;
      walk_random_state_ = x;
      return x * 2685821657736338717ULL;
    }

    [[nodiscard]] constexpr std::uint64_t walk_random_below(std::uint64_t bound) noexcept
    {
      return bound <= 1U ? 0U : (walk_random_u64() % bound);
    }

    [[nodiscard]] constexpr double walk_random_unit() noexcept
    {
      return static_cast<double>(walk_random_u64() >> 11U) * (1.0 / 9007199254740992.0);
    }

    [[nodiscard]] static constexpr double walk_cb_from_average_clause_size(double average) noexcept
    {
      constexpr std::array<double, 6> cb_table {2.50, 2.85, 3.70, 5.10, 7.40, 10.10};
      const auto                      bucket   {std::clamp<std::size_t>(static_cast<std::size_t>(average), 3U, 8U)};
      return cb_table[bucket - 3U];
    }

    //! \brief Whether a stable-mode walk may run in the current state (root only, without assumptions).
    [[nodiscard]] constexpr bool can_walk_rephase() const noexcept
    {
      return options_.walk && assumptions_.empty() && decision_level() == 0;
    }

    //! \brief A bounded ProbSAT walk over root-unsatisfied irredundant clauses (plus learnt binary clauses).
    //! \return Whether a walk completed and saved phases; false if it was unaffordable or interrupted.
    constexpr bool walk_rephase(stop_flag stop)
    {
      const std::uint64_t delta_ticks {stats_.search_ticks - last_walk_search_ticks_};
      const std::uint64_t tick_budget {((delta_ticks / 1000U) * walk_effort_per_mille)
                                       + (((delta_ticks % 1000U) * walk_effort_per_mille) / 1000U)};
      if (tick_budget == 0) {
        return false;
      }

      std::uint64_t literal_count {0};
      std::uint32_t clause_count  {0};
      const auto    estimate_clause {[this, &literal_count, &clause_count](std::uint32_t c, bool binary_only) {
                                       if (is_deleted(c) || (binary_only && size_of(c) != 2)) {
                                         return;
                                       }
                                       literal_count += size_of(c);
                                       ++clause_count;
                                     }};
      const std::size_t clause_refs {clauses_.size() + learnts_.size()};
      for (std::size_t i {0}; i < clause_refs; ++i) {
        if (i < clauses_.size()) {
          estimate_clause(clauses_[i], false);
        }
        else {
          estimate_clause(learnts_[i - clauses_.size()], true);
        }
      }
      const std::uint64_t setup_estimate {(literal_count * 6U) + num_vars() + clause_count};
      if (tick_budget < setup_estimate * 2U) {
        return false;
      }

      std::uint64_t ticks {0};
      const auto    spend {[&ticks](std::uint64_t amount) constexpr {
                             ticks += amount;
                           }};
      std::vector<std::uint32_t> clause_offsets;
      std::vector<std::uint32_t> clause_literals;
      clause_offsets.reserve(clause_count + 1U);
      clause_literals.reserve(static_cast<std::size_t>(literal_count));
      clause_offsets.push_back(0);
      const auto add_clause {[this, &spend, &clause_offsets, &clause_literals](std::uint32_t c) {
                               if (is_deleted(c)) {
                                 return;
                               }
                               const std::size_t start             {clause_literals.size()};
                               bool              satisfied_at_root {false};
                               for (std::uint32_t k {0}; k < size_of(c); ++k) {
                                 spend(1);
                                 const literal l {lit(c, k)};
                                 if (eliminated_[l.var()] != 0) {
                                   continue;
                                 }
                                 const std::int8_t value {values_[l.code]};
                                 if (value > 0) {
                                   satisfied_at_root = true;
                                   break;
                                 }
                                 if (value < 0) {
                                   continue;
                                 }
                                 clause_literals.push_back(l.code);
                               }
                               if (satisfied_at_root || clause_literals.size() == start) {
                                 clause_literals.resize(start);
                               }
                               else {
                                 clause_offsets.push_back(static_cast<std::uint32_t>(clause_literals.size()));
                               }
                             }};
      for (std::size_t i {0}; i < clause_refs; ++i) {
        if (i < clauses_.size()) {
          add_clause(clauses_[i]);
        }
        else {
          const std::uint32_t c {learnts_[i - clauses_.size()]};
          if (size_of(c) == 2) {
            add_clause(c);
          }
        }
      }
      if (clause_offsets.size() <= 1U) {
        return false;
      }

      const std::uint32_t        nvars       {num_vars()};
      const std::uint32_t        nclauses    {static_cast<std::uint32_t>(clause_offsets.size() - 1U)};
      std::vector<std::uint32_t> pos_occ_offsets(nvars + 1U, 0);
      std::vector<std::uint32_t> neg_occ_offsets(nvars + 1U, 0);
      std::vector<std::uint8_t>  active(nvars, 0);
      std::vector<std::uint32_t> active_vars;
      for (const std::uint32_t code : clause_literals) {
        spend(1);
        const std::uint32_t var {code >> 1U};
        if (active[var] == 0) {
          active[var] = 1;
          active_vars.push_back(var);
        }
        if ((code & 1U) == 0U) {
          ++pos_occ_offsets[var + 1U];
        }
        else {
          ++neg_occ_offsets[var + 1U];
        }
      }
      for (std::uint32_t v {0}; v < nvars; ++v) {
        spend(1);
        pos_occ_offsets[v + 1U] += pos_occ_offsets[v];
        neg_occ_offsets[v + 1U] += neg_occ_offsets[v];
      }
      std::vector<std::uint32_t> pos_occ_entries(pos_occ_offsets.back(), 0);
      std::vector<std::uint32_t> neg_occ_entries(neg_occ_offsets.back(), 0);
      std::vector<std::uint32_t> pos_occ_fill {pos_occ_offsets};
      std::vector<std::uint32_t> neg_occ_fill {neg_occ_offsets};
      for (std::uint32_t c {0}; c < nclauses; ++c) {
        for (std::uint32_t p {clause_offsets[c]}; p < clause_offsets[c + 1U]; ++p) {
          spend(1);
          const std::uint32_t code {clause_literals[p]};
          const std::uint32_t var  {code >> 1U};
          if ((code & 1U) == 0U) {
            pos_occ_entries[pos_occ_fill[var]++] = c;
          }
          else {
            neg_occ_entries[neg_occ_fill[var]++] = c;
          }
        }
      }

      std::vector<std::uint8_t>  assign(nvars, 0);
      std::vector<std::uint32_t> unassigned(nclauses, 0);
      std::vector<std::uint32_t> sat_count(nclauses, 0);
      std::vector<std::uint32_t> force_queue;
      std::vector<std::uint32_t> queued(nvars, no_clause);
      force_queue.reserve(active_vars.size());
      const auto queue_force {[&queued, &force_queue](std::uint32_t code) {
                                const std::uint32_t v {code >> 1U};
                                if (queued[v] == no_clause) {
                                  queued[v] = code;
                                  force_queue.push_back(code);
                                }
                              }};
      for (std::uint32_t c {0}; c < nclauses; ++c) {
        unassigned[c] = clause_offsets[c + 1U] - clause_offsets[c];
        spend(unassigned[c]);
        if (unassigned[c] == 1U) {
          const std::uint32_t code {clause_literals[clause_offsets[c]]};
          queue_force(code);
        }
      }
      const auto warm_assign {[this, &spend, &assign, &unassigned, &sat_count, &clause_offsets, &clause_literals,
                               &pos_occ_offsets, &neg_occ_offsets, &pos_occ_entries, &neg_occ_entries, &queue_force
                              ](std::uint32_t code, bool forced) {
                                const std::uint32_t v {code >> 1U};
                                assign[v] = static_cast<std::uint8_t>((code & 1U) == 0U ? 2U : 1U);
                                if (forced) {
                                  ++stats_.walk_warmup_props;
                                }
                                const auto visit_occ {[&](const std::vector<std::uint32_t>& entries,
                                                          std::uint32_t begin, std::uint32_t end,
                                                          bool true_lit) {
                                                        for (std::uint32_t i {begin}; i < end; ++i) {
                                                          spend(1);
                                                          const std::uint32_t c {entries[i]};
                                                          --unassigned[c];
                                                          if (true_lit) {
                                                            ++sat_count[c];
                                                          }
                                                          if (sat_count[c] == 0 && unassigned[c] == 1U) {
                                                            std::uint32_t p {clause_offsets[c]};
                                                            while (assign[clause_literals[p] >> 1U] != 0) {
                                                              spend(1);
                                                              ++p;
                                                            }
                                                            spend(1);
                                                            queue_force(clause_literals[p]);
                                                          }
                                                        }
                                                      }};
                                if (assign[v] == 2U) {
                                  visit_occ(pos_occ_entries, pos_occ_offsets[v], pos_occ_offsets[v + 1U], true);
                                  visit_occ(neg_occ_entries, neg_occ_offsets[v], neg_occ_offsets[v + 1U], false);
                                }
                                else {
                                  visit_occ(pos_occ_entries, pos_occ_offsets[v], pos_occ_offsets[v + 1U], false);
                                  visit_occ(neg_occ_entries, neg_occ_offsets[v], neg_occ_offsets[v + 1U], true);
                                }
                              }};
      std::size_t queue_head  {0};
      const auto  drain_queue {[&queue_head, &force_queue, &warm_assign] {
                                 while (queue_head < force_queue.size()) {
                                   const std::uint32_t code {force_queue[queue_head++]};
                                   warm_assign(code, true);
                                 }
                               }};
      drain_queue();
      std::ranges::sort(active_vars, [this](std::uint32_t a, std::uint32_t b) {
                          return activity_[a] == activity_[b] ? a < b : activity_[a] > activity_[b];
                        });
      for (const std::uint32_t v : active_vars) {
        spend(1);
        if (assign[v] == 0) {
          const std::uint32_t code {literal::make(v, phase_[v] == 0U).code};
          warm_assign(code, false);
          drain_queue();
        }
      }

      ++stats_.walks;
      std::vector<std::uint32_t> unsat;
      std::vector<std::uint32_t> unsat_pos(nclauses, no_clause);
      unsat.reserve(nclauses);
      for (std::uint32_t c {0}; c < nclauses; ++c) {
        if (sat_count[c] == 0) {
          unsat_pos[c] = static_cast<std::uint32_t>(unsat.size());
          unsat.push_back(c);
        }
      }
      std::vector<std::uint8_t> best_values {assign};
      std::size_t               best_unsat {unsat.size()};
      const double              average_clause_size {static_cast<double>(clause_literals.size()) / nclauses};
      const double              cb                   {walk_cb_from_average_clause_size(average_clause_size)};
      std::vector<double>       score_table          {1.0};
      const auto                score_from_break {[&score_table, cb](std::uint32_t breaks) {
                                                    while (score_table.size() <= breaks) {
                                                      score_table.push_back(score_table.back() / cb);
                                                    }
                                                    return score_table[breaks];
                                                  }};
      const auto update_unsat {[&unsat, &unsat_pos](std::uint32_t c, std::uint32_t before, std::uint32_t after) {
                                 if (before == 0) {
                                   const std::uint32_t pos  {unsat_pos[c]};
                                   const std::uint32_t last {unsat.back()};
                                   unsat[pos]      = last;
                                   unsat_pos[last] = pos;
                                   unsat.pop_back();
                                   unsat_pos[c] = no_clause;
                                 }
                                 else if (after == 0) {
                                   unsat_pos[c] = static_cast<std::uint32_t>(unsat.size());
                                   unsat.push_back(c);
                                 }
                               }};
      std::vector<std::uint32_t> flip_trail;
      std::size_t                best_trail_pos {0};
      bool                       trail_valid    {true};
      const std::size_t          trail_limit    {(active_vars.size() / 4U) + 1U};
      const auto                 apply_trail {[&best_values, &flip_trail](std::size_t length) {
                                                for (std::size_t k {0}; k < length; ++k) {
                                                  const std::uint32_t v {flip_trail[k]};
                                                  best_values[v] = static_cast<std::uint8_t>(3U - best_values[v]);
                                                }
                                              }};
      std::vector<double> weights;
      for (std::uint64_t flip {0}; !unsat.empty(); ++flip) {
        if ((flip & 255U) == 0 && stop_requested(stop)) {
          break;
        }
        const std::uint32_t picked_unsat {unsat[walk_random_below(unsat.size())]};
        const std::uint32_t begin        {clause_offsets[picked_unsat]};
        const std::uint32_t end          {clause_offsets[picked_unsat + 1U]};
        weights.assign(end - begin, 0.0);
        double total_weight              {0.0};
        for (std::uint32_t p {begin}; p < end; ++p) {
          spend(1);
          const std::uint32_t  code      {clause_literals[p]};
          const std::uint32_t  v         {code >> 1U};
          const bool           value     {assign[v] == 2U};
          const std::uint32_t  occ_begin {value ? pos_occ_offsets[v] : neg_occ_offsets[v]};
          const std::uint32_t  occ_end   {value ? pos_occ_offsets[v + 1U] : neg_occ_offsets[v + 1U]};
          std::uint32_t        breaks    {0};
          const std::uint32_t* occ_ptr   {(value ? pos_occ_entries : neg_occ_entries).data()};
          for (std::uint32_t i {occ_begin}; i < occ_end && ticks < tick_budget; ++i) {
            spend(1);
            breaks += static_cast<std::uint32_t>(sat_count[occ_ptr[i]] == 1U);
          }
          weights[static_cast<std::size_t>(p - begin)] = score_from_break(breaks);
          total_weight                                += weights[static_cast<std::size_t>(p - begin)];
          if (ticks >= tick_budget) {
            break;
          }
        }
        if (ticks >= tick_budget) {
          break;
        }
        const double threshold {walk_random_unit() * total_weight};
        for (std::size_t i {1}; i < weights.size(); ++i) {
          weights[i] += weights[i - 1U];
        }
        const auto          selected    {std::ranges::lower_bound(weights, threshold)};
        const std::uint32_t chosen      {
          begin + static_cast<std::uint32_t>(static_cast<std::size_t>(selected - weights.begin()))};
        const std::uint32_t v           {clause_literals[chosen] >> 1U};
        const bool          old_true    {assign[v] == 2U};
        const std::uint64_t update_cost {
          (pos_occ_offsets[v + 1U] - pos_occ_offsets[v]) + (neg_occ_offsets[v + 1U] - neg_occ_offsets[v])};
        if (update_cost > tick_budget - ticks) {
          break;
        }
        const auto apply_occ {[&sat_count, &update_unsat, &spend](const std::uint32_t* entries, std::uint32_t b,
                                                                  std::uint32_t e, bool dec) {
                                for (std::uint32_t i {b}; i < e; ++i) {
                                  spend(1);
                                  const std::uint32_t c      {entries[i]};
                                  const std::uint32_t before {sat_count[c]};
                                  const std::uint32_t after  {dec ? before - 1U : before + 1U};
                                  sat_count[c] = after;
                                  update_unsat(c, before, after);
                                }
                              }};
        apply_occ(pos_occ_entries.data(), pos_occ_offsets[v], pos_occ_offsets[v + 1U], old_true);
        apply_occ(neg_occ_entries.data(), neg_occ_offsets[v], neg_occ_offsets[v + 1U], !old_true);
        assign[v] = static_cast<std::uint8_t>(old_true ? 1U : 2U);
        ++stats_.walk_flips;
        if (flip_trail.size() >= trail_limit) {
          apply_trail(best_trail_pos);
          trail_valid    = best_trail_pos != 0;
          flip_trail.clear();
          best_trail_pos = 0;
        }
        flip_trail.push_back(v);
        if (unsat.size() < best_unsat) {
          best_unsat = unsat.size();
          if (trail_valid) {
            best_trail_pos = flip_trail.size();
          }
          else {
            best_values = assign;
            flip_trail.clear();
            best_trail_pos = 0;
            trail_valid    = true;
          }
        }
      }
      apply_trail(best_trail_pos);
      for (const std::uint32_t v : active_vars) {
        phase_[v] = static_cast<std::uint8_t>(best_values[v] == 2U);
      }
      last_walk_search_ticks_ = stats_.search_ticks;
      return true;
    }

    //! \brief Diverse Kissat-style rephasing with the `B, W, I, B, W, O` schedule when walking is enabled, preserving
    //!        the legacy `B, O, B, I, B, F` schedule when it is disabled.
    constexpr void rephase(stop_flag stop)
    {
      ++stats_.rephases;
      const std::uint64_t kind             {rephase_count_++ % 6U};
      // A solution phase, when set, replaces the best phase (one value per variable, 0 unset, else phase + 1).
      const auto          apply_best_phase {[this] {
                                              const std::vector<std::uint8_t>& best {solution_phase_.empty() ? best_phase_ : solution_phase_};
                                              const std::uint32_t              n    {std::min(num_vars(), static_cast<std::uint32_t>(best.size()))};
                                              for (std::uint32_t v {0}; v < n; ++v) {
                                                if (best[v] != 0U) {
                                                  phase_[v] = static_cast<std::uint8_t>(best[v] - 1U);
                                                }
                                              }
                                            }};
      const auto apply_flipped_phase {[this] {
                                        for (std::uint8_t & p : phase_) {
                                          p ^= std::uint8_t {1};
                                        }
                                        std::ranges::fill(best_phase_, std::uint8_t {0});
                                        best_trail_       = 0;
                                        best_dirty_trail_ = 0;
                                      }};
      if (!options_.walk) {
        switch (kind) {
          case 0U:
          case 2U:
          case 4U: apply_best_phase(); break;
          case 1U: std::ranges::fill(phase_, std::uint8_t {0}); break;
          case 3U: std::ranges::fill(phase_, std::uint8_t {1}); break;
          default: apply_flipped_phase(); break;
        }
      }
      else {
        switch (kind) {
          case 0U:
          case 3U: apply_best_phase(); break;
          case 1U:
          case 4U:
            if (!can_walk_rephase() || !walk_rephase(stop)) {
              apply_best_phase();
            }
            break;
          case 2U: std::ranges::fill(phase_, std::uint8_t {1}); break;
          default: std::ranges::fill(phase_, std::uint8_t {0}); break;
        }
      }
      std::ranges::fill(target_phase_, std::uint8_t {0});
      target_trail_       = 0;
      target_dirty_trail_ = 0;
      next_rephase_       = stats_.conflicts + (rephase_interval_init * (rephase_count_ + 1U));
    }

    //! \brief Whether variable `v` is currently unassigned and not eliminated.
    [[nodiscard]] constexpr bool is_branchable(std::uint32_t v) const noexcept
    {
      return values_[std::size_t {v} *2U] == 0
             && ((!preprocessing() && !options_.inprocess) || eliminated_[v] == 0);
    }

    //! \brief Partial-restart backtrack level: keeps decision levels whose decision variable still outranks the next
    //!        unassigned variable to be branched on, by the order the current mode decides with (VMTF enqueue stamps
    //!        in focused mode with VMTF, EVSIDS activity otherwise: in focused mode the activities are not bumped).
    [[nodiscard]] constexpr std::uint32_t reuse_level()
    {
      const auto base {static_cast<std::uint32_t>(assumptions_.size())};
      if (focused_mode_uses_vmtf()) {
        const std::uint32_t next {vmtf_last_branchable()};
        if (next == no_var) {
          return decision_level();
        }
        const std::uint64_t next_stamp {vmtf_stamp_[next]};
        std::uint32_t       lvl        {base};
        while (lvl < decision_level() && vmtf_stamp_[trail_[trail_limits_[lvl]].var()] > next_stamp) {
          ++lvl;
        }
        return lvl;
      }
      while (!heap_.empty() && !is_branchable(heap_[0])) {
        static_cast<void>(heap_pop());
      }
      if (heap_.empty()) {
        return decision_level();
      }
      const double  next_act {activity_[heap_[0]]};
      std::uint32_t lvl      {base};
      while (lvl < decision_level()) {
        const std::uint32_t dvar {trail_[trail_limits_[lvl]].var()};
        if (activity_[dvar] < next_act) {
          break;
        }
        ++lvl;
      }
      return lvl;
    }

    //! \brief The next branching literal, or none when every variable is assigned.
    [[nodiscard]] constexpr bool pick_branch(literal& out)
    {
      if (focused_mode_uses_vmtf()) {
        if (should_start_randec_sequence()) {
          start_randec_sequence();
        }
        if (randec_ > 0 && pick_randec_branch(out)) {
          return true;
        }
        const std::uint32_t v {vmtf_last_branchable()};
        if (v == no_var) {
          return false;
        }
        vmtf_update_search(v);
        out = literal::make(v, phase_[v] == 0U);
        return true;
      }
      while (!heap_.empty()) {
        const std::uint32_t v {heap_pop()};
        if (is_branchable(v)) {
          const std::uint8_t tp  {stable_mode_ ? target_phase_[v] : std::uint8_t {0}};
          const bool         pol {tp != 0U ? (tp == 2U) : (phase_[v] != 0U)};
          out = literal::make(v, !pol);
          return true;
        }
      }
      return false;
    }

    //! \brief Searches until an answer or the end of the conflict budget (`unknown`).
    // The external propagator's lemmas, added in turn: a conflict among them is returned (the trail then at its
    // level), else no_clause, with `added` set when any came.
    constexpr std::uint32_t propagate_external(bool& added)
    {
      lemmas_.clear();
      external_->propagate(*this, lemmas_);
      for (std::vector<literal>& lemma : lemmas_) {
        added = true;
        ++stats_.external_lemmas;
        const std::uint32_t conflict {add_lemma(lemma)};
        if (conflict != no_clause) {
          return conflict;
        }
      }
      return no_clause;
    }

    // Adds a lemma during the search: watched on its two best literals (true, then unassigned, then false at the
    // highest levels), propagating its last free literal at the level of the others, or a conflict at the level of
    // its two highest false literals.
    constexpr std::uint32_t add_lemma(std::vector<literal>& lemma)
    {
      if (lemma.empty()) {
        throw std::logic_error("logical::sat::solver: a propagator returned an empty lemma");
      }
      for (const literal l : lemma) {
        if (l.var() >= num_vars()) {
          throw std::length_error("logical::sat::solver: a lemma's variable is not below num_vars()");
        }
      }
      const auto rank = [&](literal l) {
                          const std::int8_t v {values_[l.code]};
                          if (v != 0) {
                            return v > 0 ? std::uint64_t {unlimited} : std::uint64_t {level_[l.var()]};
                          }
                          return std::uint64_t {unlimited} - 1U;
                        };
      for (std::size_t k {0}; k < 2 && k < lemma.size(); ++k) {
        const auto best {std::ranges::max_element(lemma.begin() + static_cast<std::ptrdiff_t>(k), lemma.end(), {}, rank)};
        std::iter_swap(lemma.begin() + static_cast<std::ptrdiff_t>(k), best);
      }
      const literal first {lemma.front()};
      if (lemma.size() == 1) {
        // A unit: a fact, at the root.
        if (values_[first.code] <= 0) {
          cancel_until(0);
        }
        if (values_[first.code] < 0) {
          return conflict_at_root(lemma);
        }
        if (values_[first.code] == 0) {
          assign(first, no_clause);
        }
        return no_clause;
      }
      const literal second {lemma[1]};
      if (values_[second.code] >= 0 || values_[first.code] > 0) {
        attach_lemma(lemma); // not unit, or satisfied
        return no_clause;
      }
      const std::uint32_t low {level_[second.var()]};
      if (values_[first.code] == 0) {
        // Implied at the current level rather than at `low`, as a chronological backtracking solver does: the work
        // above `low` is kept, and a propagator finds the implication again if a backtrack loses it.
        assign(first, attach_lemma(lemma));
        return no_clause;
      }
      if (level_[first.var()] > low) {
        // Only `first` at its level: undone by backtracking one level (not down to `low`), then implied there.
        cancel_until(level_[first.var()] - 1U);
        assign(first, attach_lemma(lemma));
        return no_clause;
      }
      cancel_until(low);
      if (low == 0) {
        return conflict_at_root(lemma);
      }
      return attach_lemma(lemma);
    }

    // The clauses other solvers shared since the last restart, added as lemmas over this solver's active literals: a
    // clause naming a variable unknown here or eliminated, a tautology after substitution or a clause satisfied at the
    // root is skipped, literals false at the root are dropped. A conflict is returned as `propagate_external`'s.
    constexpr std::uint32_t import_shared()
    {
      shared_.clear();
      exchange_->receive(shared_);
      for (std::vector<literal>& received : shared_) {
        bool        keep      {!received.empty()};
        std::size_t kept      {0};
        literal     falsified {};
        for (const literal l : received) {
          if (l.var() >= num_vars()) {
            keep = false;
            break;
          }
          const literal     active {substitute_literal(l)};
          const std::int8_t root   {level_[active.var()] == 0 ? values_[active.code] : std::int8_t {0}};
          if (eliminated_[active.var()] != 0 || root > 0) {
            keep = false;
            break;
          }
          if (root < 0) {
            falsified = active;
            continue;
          }
          if (lit_marks_[active.code] != 0) {
            continue;     // a duplicate
          }
          if (lit_marks_[(~active).code] != 0) {
            keep = false; // a tautology
            break;
          }
          lit_marks_[active.code]   = 1;
          received[kept++]          = active;
        }
        for (std::size_t k {0}; k < kept; ++k) {
          lit_marks_[received[k].code] = 0;
        }
        if (!keep) {
          continue;
        }
        // Every literal false at the root: one of them, a unit `add_lemma` turns into the root conflict.
        received.resize(std::max<std::size_t>(kept, 1U));
        if (kept == 0) {
          received[0] = falsified;
        }
        ++stats_.imported_clauses;
        const std::uint32_t conflict {add_lemma(received)};
        if (conflict != no_clause) {
          return conflict;
        }
      }
      return no_clause;
    }

    constexpr std::uint32_t attach_lemma(const std::vector<literal>& lemma)
    {
      // Its size as its LBD: the levels of its unassigned literals mean nothing yet.
      const std::uint32_t c {allocate(lemma, true, static_cast<std::uint32_t>(std::min<std::size_t>(lemma.size(), lemma_lbd_cap)))};
      learnts_.push_back(c);
      attach(c);
      set_activity(c, static_cast<float>(clause_increment_));
      return c;
    }

    // A lemma false at the root, as the conflict the search then reports unsatisfiable (never analysed or watched).
    constexpr std::uint32_t conflict_at_root(const std::vector<literal>& lemma)
    {
      return allocate(lemma, true, 1U);
    }

    constexpr status search(stop_flag stop)
    {
      // Poll the stop flag at every conflict and every decision (one relaxed atomic load): a conflict or a decision
      // over large pseudo-Boolean constraints can take milliseconds, so coarser polling overshoots the deadline.
      bool model {false};
      while (!model) {
        std::uint32_t conflict {std::exchange(pending_conflict_, no_clause)};
        if (conflict == no_clause && exchange_ != nullptr && stats_.restarts != imported_at_restart_) {
          imported_at_restart_ = stats_.restarts;
          conflict             = import_shared();
        }
        if (conflict == no_clause) {
          conflict = propagate();
        }
        if (conflict == no_clause && external_ != nullptr) {
          bool added {false};
          conflict = propagate_external(added);
          if (conflict == no_clause && added) {
            continue; // propagate what the lemmas imply, then ask again
          }
        }
        if (conflict != no_clause) {
          ++stats_.conflicts;
          if (stop_requested(stop)) {
            return status::unknown;
          }
          if (decision_level() == 0) {
            ok_ = false;
            log_addition({});
            return status::unsatisfiable;
          }
          if (level_stamps_.size() <= decision_level()) {
            level_stamps_.resize(std::size_t {decision_level()} + 1, 0);
          }
          if (modes_active()) {
            record_phases();
          }
          const std::uint32_t backtrack {analyze(conflict)};
          const std::uint32_t lbd       {block_distance(learnt_)};
          cancel_until(backtrack);
          log_addition(learnt_);
          if (exchange_ != nullptr && (learnt_.size() == 1 || lbd <= share_lbd_)) {
            ++stats_.exported_clauses;
            exchange_->send(learnt_, learnt_.size() == 1 ? 1U : lbd);
          }
          if (learnt_.size() == 1) {
            assign(learnt_[0], no_clause);
          }
          else {
            const std::uint32_t c {allocate(learnt_, true, lbd)};
            learnts_.push_back(c);
            attach(c);
            set_activity(c, static_cast<float>(clause_increment_));
            assign(learnt_[0], c);
          }
          decay_activities();
          record_conflict(lbd);
          if (randec_ > 0) {
            --randec_;
          }
          if (stats_.conflicts >= budget_end_) {
            return status::unknown;
          }
          continue;
        }
        if (decision_level() > assumptions_.size()) {
          // Mode alternation: at the end of a mode segment, backtrack cleanly, switch mode and (on stable entry)
          // vivify low-LBD learnt clauses within a tight propagation budget.
          if (modes_active() && stats_.conflicts - mode_conflicts_start_ >= mode_interval_) {
            ++stats_.restarts;
            conflicts_since_restart_ = 0;
            cancel_until(static_cast<std::uint32_t>(assumptions_.size())); // keep the assumptions propagated
            switch_mode();
            if (stable_mode_ && options_.vivify) {
              cancel_until(0);
              const std::uint64_t delta  {stats_.propagations - last_learn_vivify_props_};
              const std::uint64_t budget {std::clamp<std::uint64_t>(delta / 16U, 2000U, 200000U)};
              if (!vivify_learnt_clauses(budget)) {
                return status::unsatisfiable;
              }
              last_learn_vivify_props_ = stats_.propagations;
            }
            continue;
          }
          if (stable_mode_) {
            // Stable mode: pure reluctant-doubling (Luby) restarts with trail reuse, target-phase branching, and
            // diverse periodic rephasing.
            if (conflicts_since_restart_ >= detail::luby(stable_luby_index_) * stable_period_init) {
              ++stats_.restarts;
              ++stable_luby_index_;
              conflicts_since_restart_ = 0;
              cancel_until(reuse_level());
              continue;
            }
            if (stats_.conflicts >= next_rephase_) {
              ++stats_.restarts;
              conflicts_since_restart_ = 0;
              cancel_until(static_cast<std::uint32_t>(assumptions_.size()));
              rephase(stop);
              continue;
            }
          }
          else if (restart_due()) {
            ++stats_.restarts;
            ++luby_index_;
            conflicts_since_restart_ = 0;
            if (options_.inprocess && stats_.conflicts >= next_inprocess_) {
              cancel_until(static_cast<std::uint32_t>(assumptions_.size()));
              if (!inprocess()) {
                return status::unsatisfiable;
              }
            }
            else if (modes_active()) {
              cancel_until(reuse_level());
            }
            else {
              cancel_until(static_cast<std::uint32_t>(assumptions_.size())); // keep the assumptions propagated
            }
            continue;
          }
        }
        if (decision_level() == 0) {
          maybe_simplify_at_root();
        }
        if (learnts_.size() > decision_level() + max_learnts_) {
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
          // A full assignment: with a propagator, its last word before it becomes the model (lemmas, propagated
          // by the next round, keep the search going).
          model = true;
          if (external_ != nullptr) {
            bool added {false};
            complete_         = true;
            pending_conflict_ = propagate_external(added);
            complete_         = false;
            model             = !added;
          }
        }
        else {
          if (stop_requested(stop)) {
            return status::unknown;
          }
          ++stats_.decisions;
          trail_limits_.push_back(static_cast<std::uint32_t>(trail_.size()));
          assign(next, no_clause);
        }
      }
      return status::satisfiable;
    }

    solver_options                        options_      {};
    bool                                  ok_           {true};
    bool                                  continued_    {false};
    bool                                  preprocessed_ {false};
    bool                                  has_solved_   {false};
    std::vector<std::uint32_t>            arena_;
    std::size_t                           wasted_       {0};
    std::vector<std::uint32_t>            clauses_;
    std::vector<std::uint32_t>            learnts_;
    std::vector<std::vector<bin_watcher>> bin_watches_;
    std::vector<std::vector<watcher>>     watches_;
    std::vector<std::int8_t>              values_;
    std::vector<std::uint32_t>            level_;
    std::vector<std::uint32_t>            reason_;
    std::vector<double>                   activity_;
    std::vector<std::uint8_t>             phase_;
    std::vector<std::uint8_t>             seen_;
    std::vector<std::uint8_t>             frozen_;
    std::vector<std::uint8_t>             eliminated_;
    std::vector<literal>                  substitution_;
    std::vector<std::uint8_t>             lit_marks_;
    std::vector<literal>                  trail_;
    std::vector<std::uint32_t>            trail_limits_;
    std::size_t                           propagated_   {0};
    std::vector<std::uint32_t>            trail_pos_;
    //! \brief A literal on the search path of `redundant`: its reason literals are `minimise_codes_[begin..]`,
    //!        those before `next` already checked.
    struct minimise_frame
    {
      literal     lit   {};
      std::size_t begin {0};
      std::size_t next  {0};
    };
    //! \brief A native pseudo-Boolean constraint: its terms `pb_coefs_` / `pb_lits_` from `begin`, by decreasing
    //!        coefficient (at most `degree` but in a bound, summing to `total`), and its slack over the literals it
    //!        has seen false.
    struct pb_row
    {
      std::size_t   begin  {0};
      std::size_t   size   {0};
      std::uint64_t degree {0};
      std::uint64_t total  {0};
      std::int64_t  slack  {0};
    };
    //! \brief An occurrence of a literal in pseudo-Boolean constraint `id`, with its coefficient.
    struct pb_watch
    {
      std::uint32_t id          {0};
      std::uint64_t coefficient {0};
    };
    std::vector<pb_row>                   pb_;
    std::vector<std::uint64_t>            pb_coefs_;
    std::vector<literal>                  pb_lits_;
    std::vector<std::vector<pb_watch>>    pb_occ_;                 //!< Occurrences by literal code, once `pb_` is not empty.
    std::vector<std::uint32_t>            pb_owner_;               //!< The constraint that implied a `pb_reason` variable.
    std::vector<std::uint32_t>            pb_explanation_;
    std::size_t                           pb_propagated_      {0}; //!< Trail literals the slacks have seen.
    std::uint32_t                         pb_conflict_        {0};
    std::uint64_t                         pb_explain_work_    {0}; //!< Terms the last explanation scanned.
    std::uint64_t                         pb_minimise_budget_ {0}; //!< Terms minimisation may still scan.
    std::vector<std::uint32_t>            heap_;
    std::vector<std::uint32_t>            heap_position_;
    std::vector<std::uint32_t>            vmtf_prev_;
    std::vector<std::uint32_t>            vmtf_next_;
    std::vector<std::uint64_t>            vmtf_stamp_;
    std::uint32_t                         vmtf_first_         {no_var};
    std::uint32_t                         vmtf_last_          {no_var};
    std::uint32_t                         vmtf_search_idx_    {no_var};
    std::uint64_t                         vmtf_search_stamp_  {0};
    std::uint64_t                         vmtf_stamp_counter_ {0};
    double                                variable_increment_ {1.0};
    double                                clause_increment_   {1.0};
    clause                                scratch_;
    std::vector<std::uint32_t>            scratch_vars_;
    std::vector<literal>                  learnt_;
    std::vector<minimise_frame>           minimise_frames_; //!< The search path of `redundant`.
    std::vector<std::uint32_t>            minimise_codes_;  //!< The reason literals of its frames, in path order.
    std::vector<literal>                  to_clear_;
    std::vector<std::uint32_t>            analyzed_vars_;
    std::vector<vmtf_rank>                vmtf_ranks_;
    std::vector<std::uint64_t>            level_stamps_;
    std::uint64_t                         stamp_                   {0};
    double                                lbd_fast_                {0.0};
    double                                lbd_slow_                {0.0};
    double                                trail_average_           {0.0};
    std::uint64_t                         lbd_samples_             {0};
    std::uint64_t                         queries_                 {0};
    std::uint64_t                         solve_conflicts_         {0};
    std::uint64_t                         conflicts_since_restart_ {0};
    std::uint64_t                         luby_index_              {0};
    propagator*                           external_                {nullptr};
    std::uint32_t                         pending_conflict_        {no_clause};
    bool                                  complete_                {false};
    std::vector<std::vector<literal>>     lemmas_;
    clause_exchange*                      exchange_                {nullptr};
    std::uint32_t                         share_lbd_               {2};
    std::uint64_t                         imported_at_restart_     {0};
    std::vector<std::vector<literal>>     shared_;
    bool                                  stable_mode_             {false};
    std::uint64_t                         mode_conflicts_start_    {0};
    std::uint64_t                         mode_interval_           {1024};
    std::uint64_t                         randec_                  {0};
    std::uint64_t                         random_sequences_        {0};
    std::uint64_t                         next_randec_             {randec_init};
    std::uint64_t                         stable_luby_index_       {0};
    std::uint64_t                         rephase_count_           {0};
    std::uint64_t                         next_rephase_            {rephase_interval_init};
    std::uint64_t                         last_walk_search_ticks_  {0};
    std::uint64_t                         walk_random_state_       {walk_seed};
    std::vector<std::uint8_t>             best_phase_;
    std::vector<std::uint8_t>             solution_phase_;
    std::size_t                           best_trail_              {0};
    std::size_t                           best_dirty_trail_        {0};
    std::vector<std::uint8_t>             target_phase_;
    std::size_t                           target_trail_            {0};
    std::size_t                           target_dirty_trail_      {0};
    std::uint64_t                         last_learn_vivify_props_ {0};
    std::vector<std::uint32_t>            local_scratch_;
    std::size_t                           max_learnts_             {2000};
    std::size_t                           learnt_growth_           {0}; //!< Cap growth from reductions, kept across queries.
    std::uint64_t                         budget_end_              {unlimited};
    std::uint64_t                         rand_state_              {0xC0FFEE123456789ULL};
    std::size_t                           logged_trail_            {0};
    std::size_t                           simplified_trail_        {0};
    std::uint64_t                         next_simplify_props_     {0};
    std::uint32_t                         probe_cursor_            {0};
    std::uint64_t                         next_inprocess_          {2000};
    std::uint64_t                         inprocess_interval_      {2000};
    std::uint64_t                         last_inprocess_props_    {0};
    std::size_t                           last_bve_trail_          {0};
    std::uint64_t                         irred_changes_           {0};
    std::uint64_t                         last_bve_irred_          {0};
    std::size_t                           last_vivify_trail_       {0};
    std::vector<extend_entry>             extend_stack_;
    std::vector<literal>                  assumptions_;
    std::vector<literal>                  assumptions_original_;
    std::vector<bool>                     model_;
    std::vector<literal>                  core_;
    std::vector<proof_step>               proof_;
    statistics                            stats_ {};
  };
} // namespace logical::sat

#endif // LOGICAL_SAT_SOLVER_HPP

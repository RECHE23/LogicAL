/*!
 * \file portfolio.hpp
 * \brief A parallel portfolio of CDCL solvers: several differently configured solvers decide the same formula on as
 *        many threads, share their short learnt clauses, and the first answer ends the others.
 *
 *        Its one key idea: the members' searches diverge (seeds, decision heuristics, restart modes) yet every clause
 *        any of them learns is implied by the common formula, so the units and glue clauses one finds prune the others'
 *        searches. This header, with `core/race.hpp`, `asp/portfolio.hpp` and `csp/portfolio.hpp`, is the library's
 *        run-time-only part:
 *        threads cannot run in a constant expression, so it stands beside the `constexpr` solver, which it drives
 *        through `solver::share` and a stop flag. Which model or core comes back can vary from run to run.
 */
#ifndef LOGICAL_SAT_PORTFOLIO_HPP
#define LOGICAL_SAT_PORTFOLIO_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

#include "../core/error.hpp"
#include "../core/race.hpp"
#include "../core/stop.hpp"
#include "cnf.hpp"
#include "literal.hpp"
#include "solver.hpp"

namespace logical::sat {

  //! \brief The most members an automatic `portfolio_options::threads` gives: each member holds its own copy of the
  //!        formula, and past four the members slow one another down (memory bandwidth, caches) more than their
  //!        diversity helps on the SAT Competition instances measured.
  inline constexpr std::size_t automatic_portfolio_threads {4};

  //! \brief The parameters of a `portfolio`.
  struct portfolio_options
  {
    std::size_t    threads       {0};         //!< Members, one thread each; 0 means the hardware's concurrency, at most
                                              //!< `automatic_portfolio_threads`. Memory grows with each member.
    std::uint32_t  share_lbd     {2};         //!< The largest LBD of a shared learnt clause (units are always shared).
    std::size_t    inbox_limit   {1U << 22U}; //!< Literals a member's inbox holds at most; past it, clauses are dropped.
    solver_options base          {};          //!< The first member's options; the others vary them (see `portfolio`).
  };

  namespace detail {

    //! \brief The clauses sent to one member and not yet received, behind their own lock.
    struct portfolio_inbox
    {
      std::mutex                        mutex;
      std::vector<std::vector<literal>> clauses;
      std::size_t                       literals {0};
    };

    //! \brief A member's side of the sharing: its learnt clauses wait in an outbox until its next restart, then go to
    //!        every other member's inbox.
    class portfolio_exchange final : public clause_exchange
    {
    public:

      portfolio_exchange(std::vector<std::unique_ptr<portfolio_inbox>>& inboxes,
                         std::size_t                                    self,
                         std::size_t                                    limit) : inboxes_ {&inboxes}, self_ {self}, limit_ {limit}
      {}

      void send(std::span<const literal> clause,
                std::uint32_t /*lbd*/) override
      {
        outbox_.emplace_back(clause.begin(), clause.end());
        outbox_literals_ += clause.size();
      }

      void receive(std::vector<std::vector<literal>>& clauses) override
      {
        if (!outbox_.empty()) {
          for (std::size_t k {0}; k < inboxes_->size(); ++k) {
            if (k == self_) {
              continue;
            }
            portfolio_inbox&       inbox {*(*inboxes_)[k]};
            const std::scoped_lock lock  {inbox.mutex};
            if (inbox.literals + outbox_literals_ <= limit_) {
              inbox.clauses.insert(inbox.clauses.end(), outbox_.begin(), outbox_.end());
              inbox.literals += outbox_literals_;
            }
          }
          outbox_.clear();
          outbox_literals_ = 0;
        }
        portfolio_inbox&       own  {*(*inboxes_)[self_]};
        const std::scoped_lock lock {own.mutex};
        clauses.swap(own.clauses);
        own.literals = 0;
      }

    private:

      std::vector<std::unique_ptr<portfolio_inbox>>* inboxes_;
      std::size_t                                    self_;
      std::size_t                                    limit_;
      std::vector<std::vector<literal>>              outbox_;
      std::size_t                                    outbox_literals_ {0};
    };
  } // namespace detail

  /*!
   * \brief Several CDCL solvers deciding the same clauses in parallel and sharing short learnt clauses.
   *
   *        Member 0 runs with `portfolio_options::base`; member k > 0 adds the seed k (`solver_options::seed`) and, by
   *        k modulo 4, keeps the base's other options (0), flips VMTF decisions in focused mode (1), turns mode
   *        alternation off (2) or flat-LBD reduction on (3). Each holds its own copy of the clauses, so memory grows
   *        with the number of members. Learnt units and clauses of LBD at most `share_lbd` are shared at restarts.
   *        `solve` returns the first definite answer; which member gives it, and so which model or core, can vary from
   *        run to run. With one member, no thread is started and the search is that solver's.
   */
  class portfolio
  {
  public:

    /*!
     * \brief An empty portfolio.
     * \param options The parameters; `threads` is resolved and kept at least 1.
     * \throws std::invalid_argument If `options.base` is invalid (see `solver`).
     * \throws std::logic_error If `options.base` records a DRAT proof (members share clauses).
     */
    explicit portfolio(const portfolio_options& options = {})
    {
      if (options.base.record_proof) {
        throw state_error("logical::sat::portfolio: a DRAT proof cannot follow shared clauses");
      }
      const std::size_t hardware {std::thread::hardware_concurrency()};
      const std::size_t count    {options.threads != 0 ? options.threads
                                                       : std::clamp<std::size_t>(hardware, 1U, automatic_portfolio_threads)};
      members_.reserve(count);
      for (std::size_t k {0}; k < count; ++k) {
        members_.emplace_back(member_options(options.base, k));
        inboxes_.push_back(std::make_unique<detail::portfolio_inbox>());
      }
      exchanges_.reserve(count);
      for (std::size_t k {0}; k < count && count > 1; ++k) {
        exchanges_.emplace_back(inboxes_, k, options.inbox_limit);
      }
      for (std::size_t k {0}; k < exchanges_.size(); ++k) {
        members_[k].share(&exchanges_[k], options.share_lbd);
      }
    }

    /*!
     * \brief A portfolio holding the clauses of `formula`.
     * \param formula The clauses.
     * \param options The parameters.
     * \throws As the other constructor.
     */
    explicit portfolio(const cnf&               formula,
                       const portfolio_options& options = {}) : portfolio {options}
    {
      for (solver& member : members_) {
        member.add_cnf(formula);
      }
    }

    portfolio(const portfolio&)            = delete;
    portfolio& operator=(const portfolio&) = delete;
    portfolio(portfolio&&)                 = delete;
    portfolio& operator=(portfolio&&)      = delete;
    ~portfolio()                           = default;

    //! \brief The number of members (threads used by `solve`).
    [[nodiscard]] std::size_t size() const noexcept
    {
      return members_.size();
    }

    //! \brief Member `k`, for its statistics.
    //! \throws std::out_of_range If `k >= size()`.
    [[nodiscard]] const solver& member(std::size_t k) const
    {
      return members_.at(k);
    }

    /*!
     * \brief Adds a clause to every member (between `solve` calls).
     * \param literals The clause.
     * \return False if the clauses are now unsatisfiable at the root.
     * \throws std::length_error If a variable is not below `max_variables`.
     */
    bool add_clause(std::span<const literal> literals)
    {
      bool ok {true};
      for (solver& member : members_) {
        if (!member.add_clause(literals)) {
          ok = false;
        }
      }
      return ok;
    }

    //! \brief Adds a clause to every member; as the other overload.
    bool add_clause(std::initializer_list<literal> literals)
    {
      return add_clause(std::span<const literal> {literals.begin(), literals.size()});
    }

    /*!
     * \brief Decides the clauses under `assumptions` with every member at once.
     *
     *        The first member to answer stops the others. On `satisfiable`, `model()` is its model; on
     *        `unsatisfiable`, `core()` its failed assumptions. On `unknown`, every member spent its budget or `stop`
     *        was raised.
     * \param assumptions   Literals forced true for this call only.
     * \param max_conflicts Each member's conflict budget for this call, or `unlimited`.
     * \param stop          A stop flag, or nullptr; polled every few milliseconds (by the member itself when alone).
     * \return The answer.
     * \throws Whatever a member throws (the first such exception, once every member has stopped; see `race`).
     */
    status solve(std::span<const literal> assumptions   = {},
                 std::uint64_t            max_conflicts = unlimited,
                 stop_flag                stop          = nullptr)
    {
      std::vector<status> answers(members_.size(), status::unknown);
      const auto          search = [&](std::size_t k, stop_flag flag) {
                                     answers[k] = members_[k].solve(assumptions, max_conflicts, flag);
                                     return answers[k] != status::unknown;
                                   };
      winner_ = race(members_.size(), search, stop).winner;
      return answers[winner_];
    }

    //! \brief The model of the last `satisfiable` answer (indexed by variable).
    [[nodiscard]] const std::vector<bool>& model() const noexcept
    {
      return members_[winner_].model();
    }

    //! \brief The failed assumptions of the last `unsatisfiable` answer.
    [[nodiscard]] const std::vector<literal>& core() const noexcept
    {
      return members_[winner_].core();
    }

    //! \brief The member that gave the last answer.
    [[nodiscard]] std::size_t winner() const noexcept
    {
      return winner_;
    }

  private:

    static solver_options member_options(const solver_options& base,
                                         std::size_t           k)
    {
      solver_options options {base};
      if (k == 0) {
        return options;
      }
      options.seed = k;
      switch (k % 4U) {
        case 1U:
          options.vmtf = !options.vmtf;
          break;
        case 2U:
          options.modes = !options.modes;
          break;
        case 3U:
          options.tiers = !options.tiers;
          break;
        default:
          break;
      }
      return options;
    }

    std::vector<solver>                                     members_;
    std::vector<std::unique_ptr<detail::portfolio_inbox>>   inboxes_;
    std::vector<detail::portfolio_exchange>                 exchanges_;
    std::size_t                                             winner_ {0};
  };
} // namespace logical::sat

#endif // LOGICAL_SAT_PORTFOLIO_HPP

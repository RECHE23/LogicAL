// Tests of the SAT solver's external propagator: lemmas added during the search in every state they can meet.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {
  namespace sat = logical::sat;
  using sat::literal;

  [[nodiscard]] constexpr literal pos(std::uint32_t v)
  {
    return literal::positive(v);
  }

  [[nodiscard]] constexpr literal neg(std::uint32_t v)
  {
    return literal::negative(v);
  }

  // Returns `lemmas` once, at the first fixpoint where every literal of `when` is true (and the trail complete, if
  // asked); remembers the calls and the smallest trail it was told about.
  class scripted final : public sat::propagator
  {
  public:

    constexpr scripted(std::vector<literal>              when,
                       std::vector<std::vector<literal>> lemmas,
                       bool                              complete = false)
      : when_ {std::move(when)}, lemmas_ {std::move(lemmas)}, complete_ {complete}
    {}

    constexpr void propagate(const sat::solver&                 s,
                             std::vector<std::vector<literal>>& lemmas) override
    {
      ++calls;
      if (done_ || (complete_ && !s.complete())) {
        return;
      }
      for (const literal l : when_) {
        if (s.value(l) <= 0) {
          return;
        }
      }
      done_  = true;
      lemmas = lemmas_;
    }

    constexpr void backtrack(std::size_t size) override
    {
      smallest = size < smallest ? size : smallest;
    }

    std::size_t calls    {0};
    std::size_t smallest {std::numeric_limits<std::size_t>::max()};

  private:

    std::vector<literal>              when_;
    std::vector<std::vector<literal>> lemmas_;
    bool                              complete_ {false};
    bool                              done_     {false};
  };

  // Excludes every full assignment of variables 0 and 1 it is shown, one lemma each time.
  class blocker final : public sat::propagator
  {
  public:

    constexpr void propagate(const sat::solver&                 s,
                             std::vector<std::vector<literal>>& lemmas) override
    {
      if (s.complete()) {
        lemmas.push_back({literal::make(0, s.value(pos(0)) > 0), literal::make(1, s.value(pos(1)) > 0)});
      }
    }

    constexpr void backtrack(std::size_t /*size*/) override
    {
    }
  };

  // A solver over `n` frozen variables and the clauses given.
  [[nodiscard]] constexpr sat::solver frozen(std::uint32_t                            n,
                                             const std::vector<std::vector<literal>>& clauses = {})
  {
    sat::solver s;
    for (std::uint32_t v {0}; v < n; ++v) {
      s.freeze(s.new_var());
    }
    for (const std::vector<literal>& c : clauses) {
      static_cast<void>(s.add_clause(c));
    }
    return s;
  }

  [[nodiscard]] constexpr sat::status run(sat::solver&         s,
                                          sat::propagator&     p,
                                          std::vector<literal> assumptions = {})
  {
    return s.solve(assumptions, sat::unlimited, nullptr, &p);
  }

  constexpr bool constexpr_lemma()
  {
    sat::solver s {frozen(2, {{pos(0), pos(1)}})};
    scripted    p {{}, {{neg(0)}, {neg(1)}}};
    return run(s, p) == sat::status::unsatisfiable;
  }

  static_assert(constexpr_lemma());
} // namespace

TEST(sat_propagator_units)
{
  {
    // Unassigned: a fact at the root, under the assumption made before it.
    sat::solver s {frozen(4)};
    scripted    p {{pos(0)}, {{pos(3)}}};
    EXPECT(run(s, p, {pos(0)}) == sat::status::satisfiable);
    EXPECT(s.model_value(pos(3)));
    EXPECT_EQ(s.stats().external_lemmas, 1U);
    EXPECT(p.smallest == 0U); // back to the root for it
  }
  {
    // False above the root: the root then refutes the assumption.
    sat::solver s {frozen(2)};
    scripted    p {{pos(0)}, {{neg(0)}}};
    EXPECT(run(s, p, {pos(0)}) == sat::status::unsatisfiable);
    EXPECT(s.core() == std::vector<literal> {pos(0)});
    EXPECT(s.solve() == sat::status::satisfiable); // the lemma stays
    EXPECT(!s.model_value(pos(0)));
  }
  {
    // False at the root: unsatisfiable.
    sat::solver s {frozen(2, {{pos(0)}})};
    scripted    p {{}, {{neg(0)}}};
    EXPECT(run(s, p) == sat::status::unsatisfiable);
    EXPECT(s.core().empty());
  }
  {
    // Already true.
    sat::solver s {frozen(2, {{pos(0)}})};
    scripted    p {{}, {{pos(0)}}};
    EXPECT(run(s, p) == sat::status::satisfiable);
  }
}

TEST(sat_propagator_watched_lemmas)
{
  {
    // Satisfied, and with two unassigned literals: watched, then respected by the model.
    sat::solver s {frozen(4)};
    scripted    p {{pos(0)}, {{pos(0), pos(1)}, {neg(2), neg(3)}}};
    EXPECT(run(s, p, {pos(0), pos(2), pos(3)}) == sat::status::unsatisfiable);
    EXPECT_EQ(s.stats().external_lemmas, 2U);
  }
  {
    // One literal left unassigned: implied at the current level.
    sat::solver s {frozen(3)};
    scripted    p {{pos(0), pos(1)}, {{neg(0), neg(1), pos(2)}}};
    EXPECT(run(s, p, {pos(0), pos(1)}) == sat::status::satisfiable);
    EXPECT(s.model_value(pos(2)));
  }
  {
    // False, its highest literal alone at its level: undone one level down and implied there, refuting the
    // assumption x1 with x0.
    sat::solver s             {frozen(2)};
    scripted    p             {{pos(0), pos(1)}, {{neg(1), neg(0)}}};
    EXPECT(run(s, p, {pos(0), pos(1)}) == sat::status::unsatisfiable);
    std::vector<literal> core {s.core()};
    std::ranges::sort(core);
    EXPECT(core == (std::vector<literal> {pos(0), pos(1)}));
  }
}

TEST(sat_propagator_conflicts)
{
  {
    // False with two literals at the current level: a conflict, analysed into the unit ~x0.
    sat::solver s {frozen(2, {{neg(0), pos(1)}})};
    scripted    p {{pos(0)}, {{neg(0), neg(1)}}};
    EXPECT(run(s, p, {pos(0)}) == sat::status::unsatisfiable);
    EXPECT(s.core() == std::vector<literal> {pos(0)});
    EXPECT_EQ(s.stats().conflicts, 1U);
  }
  {
    // False at the root.
    sat::solver s {frozen(2, {{pos(0)}, {pos(1)}})};
    scripted    p {{}, {{neg(0), neg(1)}}};
    EXPECT(run(s, p) == sat::status::unsatisfiable);
  }
  {
    // On full assignments only: each excluded in turn, the last one a conflict.
    sat::solver s {frozen(2)};
    blocker     p;
    EXPECT(run(s, p) == sat::status::unsatisfiable);
    EXPECT_EQ(s.stats().external_lemmas, 4U);
  }
  {
    // A lemma on a full assignment that it does not falsify: the search goes on and accepts the model.
    sat::solver s {frozen(3)};
    scripted    p {{}, {{pos(0), pos(1), pos(2)}}, true};
    EXPECT(run(s, p) == sat::status::satisfiable);
    EXPECT(s.model_value(pos(0)) || s.model_value(pos(1)) || s.model_value(pos(2)));
    EXPECT(p.calls >= 2U);
  }
}

TEST(sat_propagator_observed_variables)
{
  {
    // Equivalent variables: the observed one is the representative kept, the other replaced.
    sat::solver s;
    s.observe(1);
    static_cast<void>(s.add_clause({neg(0), pos(1)}));
    static_cast<void>(s.add_clause({pos(0), neg(1)}));
    static_cast<void>(s.add_clause({pos(0), pos(2)}));
    static_cast<void>(s.add_clause({neg(0), neg(2)}));
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(s.is_frozen(1));
    EXPECT(s.stats().substituted_vars >= 1U);
    EXPECT_THROWS(s.observe(0), std::logic_error);
    s.observe(1); // again: nothing to do
    scripted p {{pos(1)}, {{neg(1)}}};
    EXPECT(run(s, p, {pos(1)}) == sat::status::unsatisfiable);
  }
  {
    // Both observed: both stay.
    sat::solver s;
    s.observe(0);
    s.observe(1);
    static_cast<void>(s.add_clause({neg(0), pos(1)}));
    static_cast<void>(s.add_clause({pos(0), neg(1)}));
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(s.model_value(pos(0)) == s.model_value(pos(1)));
    s.observe(0);
    s.observe(1);
  }
}

TEST(sat_propagator_misuse)
{
  {
    sat::solver s {frozen(1)};
    scripted    p {{}, {{}}};
    EXPECT_THROWS((void)run(s, p), std::logic_error);
  }
  {
    sat::solver s {frozen(1)};
    scripted    p {{}, {{pos(5)}}};
    EXPECT_THROWS((void)run(s, p), std::length_error);
  }
  {
    sat::solver_options o {};
    o.record_proof = true;
    sat::solver s         {o};
    scripted    p         {{}, {}};
    EXPECT_THROWS((void)run(s, p), std::logic_error);
  }
  {
    // A unit lemma stays a fact for the later calls, without the propagator.
    sat::solver s {frozen(1)};
    scripted    p {{}, {{neg(0)}}};
    EXPECT(run(s, p) == sat::status::satisfiable);
    EXPECT(s.solve({pos(0)}) == sat::status::unsatisfiable);
  }
}

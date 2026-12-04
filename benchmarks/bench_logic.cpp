// logical::logic benchmarks, collected by <sciforge/bench.hpp> and written as one sciforge.bench run (JSON) on standard
// output: naive reverse of 30- and 100-element lists by SLD resolution (the classic LIPS measure; the inferences of one
// run are recorded beside its time), the splits of a list by append/3 enumerated, the transitive closure of chains
// and random graphs in Datalog, the unification of large terms, and Tseitin's encoding and truth tables of
// propositional formulas. Instances are deterministic (logical::splitmix64 seeds), so runs compare.
//
//   bench_logic [samples]      default 10 samples per case
#include <logical/logic/logic.hpp>
#include <sciforge/bench.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {
  namespace logic = logical::logic;
  namespace bench = sciforge::bench;
  using fields    = std::vector<std::pair<std::string, std::string>>;

  constexpr std::string_view lists {R"(
    app([], L, L).
    app([H|T], L, [H|R]) :- app(T, L, R).
    nrev([], []).
    nrev([H|T], R) :- nrev(T, RT), app(RT, [H], R).
  )"};

  //! \brief The Prolog list `[1, 2, …, n]`.
  std::string numbers(std::size_t n)
  {
    std::string out {"["};
    for (std::size_t k {1}; k <= n; ++k) {
      out += (k == 1 ? "" : ",") + std::to_string(k);
    }
    return out + "]";
  }

  //! \brief A Datalog program: the edges of a graph and the closure rules.
  std::string graph_program(const std::vector<std::pair<std::size_t, std::size_t>>& edges)
  {
    std::string out;
    for (const auto& [a, b] : edges) {
      out += "e(" + std::to_string(a) + ", " + std::to_string(b) + ").\n";
    }
    return out + "p(X, Y) :- e(X, Y).\np(X, Y) :- e(X, Z), p(Z, Y).\n";
  }

  //! \brief A random formula over `n` variables with `size` connectives.
  logic::formula random_formula(logical::splitmix64& random,
                                std::size_t          n,
                                std::size_t          size)
  {
    std::vector<logic::formula> pool;
    for (std::size_t k {0}; k < n; ++k) {
      pool.push_back(logic::formula::variable("x" + std::to_string(k)));
    }
    for (std::size_t k {0}; k < size; ++k) {
      const logic::formula& a {pool[random.below(pool.size())]};
      const logic::formula& b {pool[random.below(pool.size())]};
      switch (random.below(5)) {
        case 0:
          pool.push_back(a & b);
          break;
        case 1:
          pool.push_back(a | b);
          break;
        case 2:
          pool.push_back(a ^ b);
          break;
        case 3:
          pool.push_back(implies(a, !b));
          break;
        default:
          pool.push_back(iff(a, b));
          break;
      }
    }
    return pool.back();
  }
} // namespace

int main(int    argc,
         char** argv)
{
  const int                samples {argc > 1 ? std::atoi(argv[1]) : 10};
  std::vector<std::string> cases;
  const logic::program     p       {lists};

  for (const std::size_t n : {30U, 100U}) {
    const std::string       goal {"nrev(" + numbers(n) + ", R)"};
    const logic::sld_result once {p.solve(goal)};
    const auto              raw  {bench::collect([&] { return p.solve(goal).inferences; }, samples)};
    cases.push_back(bench::emit_case("nrev_" + std::to_string(n), "s", raw,
                                     fields {{"length", bench::json_integer(n)},
                                       {"inferences", bench::json_integer(once.inferences)}}));
  }
  {
    const std::string goal {"app(X, Y, " + numbers(200) + ")"};
    const auto        raw  {bench::collect([&] { return p.solve(goal).answers.size(); }, samples)};
    cases.push_back(bench::emit_case("append_splits_200", "s", raw,
                                     fields {{"answers", bench::json_integer(201)}}));
  }

  for (const std::size_t n : {100U, 300U}) {
    std::vector<std::pair<std::size_t, std::size_t>> chain;
    for (std::size_t k {0}; k < n; ++k) {
      chain.emplace_back(k, k + 1);
    }
    const std::string text  {graph_program(chain)};
    const std::size_t facts {logic::datalog {text}.facts("p", 2).size()};
    const auto        raw   {bench::collect([&] { return logic::datalog {text}.fact_count(); }, samples, 1)};
    cases.push_back(bench::emit_case("datalog_chain_" + std::to_string(n), "s", raw,
                                     fields {{"nodes", bench::json_integer(n + 1)},
                                       {"closure", bench::json_integer(facts)}}));
  }
  for (const std::size_t n : {200U, 500U}) {
    logical::splitmix64                              random {n};
    std::vector<std::pair<std::size_t, std::size_t>> edges;
    for (std::size_t k {0}; k < 2 * n; ++k) {
      edges.emplace_back(random.below(n), random.below(n));
    }
    const std::string text  {graph_program(edges)};
    const std::size_t facts {logic::datalog {text}.facts("p", 2).size()};
    const auto        raw   {bench::collect([&] { return logic::datalog {text}.fact_count(); }, samples, 1)};
    cases.push_back(bench::emit_case("datalog_random_" + std::to_string(n), "s", raw,
                                     fields {{"nodes", bench::json_integer(n)},
                                       {"edges", bench::json_integer(2 * n)},
                                       {"closure", bench::json_integer(facts)}}));
  }

  {
    // f(X1, …, Xn) against f(g(Y1), …, g(Yn)) and two long lists sharing a variable tail.
    logic::term_store           s;
    std::vector<logic::term_id> xs;
    std::vector<logic::term_id> gs;
    for (std::size_t k {0}; k < 20000; ++k) {
      xs.push_back(s.variable());
      const logic::term_id y {s.variable()};
      gs.push_back(s.compound("g", std::span<const logic::term_id> {&y, 1}));
    }
    const logic::term_id a   {s.compound("f", xs)};
    const logic::term_id b   {s.compound("f", gs)};
    const logic::term_id l1  {s.list(gs, s.variable())};
    const logic::term_id l2  {s.list(gs, s.variable())};
    const auto           raw {bench::collect(
                                [&] {
                                  logic::bindings binds;
                                  return logic::unify(s, binds, a, b) && logic::unify(s, binds, l1, l2);
                                },
                                samples)};
    cases.push_back(bench::emit_case("unify_20000", "s", raw, fields {{"arguments", bench::json_integer(20000)}}));
  }

  {
    // The closure of a random graph of 1000 vertices and 3000 edges, read, computed and listed sorted, as the
    // Python binding's `Datalog(text).facts("path", 2)` does.
    logical::splitmix64                              random {4};
    std::vector<std::pair<std::size_t, std::size_t>> edges;
    for (std::size_t k {0}; k < 3000; ++k) {
      edges.emplace_back(random.below(1000), random.below(1000));
    }
    const std::string text  {graph_program(edges)};
    const std::size_t facts {logic::datalog {text}.facts("p", 2).size()};
    const auto        raw   {bench::collect([&] { return logic::datalog {text}.facts("p", 2).size(); }, samples, 1)};
    cases.push_back(bench::emit_case("datalog_closure_facts_1000", "s", raw,
                                     fields {{"nodes", bench::json_integer(1000)},
                                       {"edges", bench::json_integer(3000)},
                                       {"closure", bench::json_integer(facts)}}));
  }

  {
    // A 200 000-term formula read, put in negation normal form and encoded by Tseitin.
    std::string text {"x0"};
    for (std::size_t k {1}; k < 200'000; ++k) {
      text += (k % 3 == 0 ? " | x" : " & x") + std::to_string(k % 1000);
    }
    const auto raw {bench::collect(
                      [&] {
                        const logic::formula f {logic::formula::parse(text)};
                        return f.nnf().size() + f.tseitin().clauses.size();
                      },
                      samples, 1)};
    cases.push_back(bench::emit_case("formula_read_nnf_tseitin_200000", "s", raw,
                                     fields {{"terms", bench::json_integer(200'000)}}));
  }

  {
    logical::splitmix64  random  {42};
    const logic::formula f       {random_formula(random, 40, 5000)};
    const std::size_t    clauses {f.tseitin().clauses.size()};
    const auto           raw     {bench::collect([&] { return f.tseitin().clauses.size(); }, samples)};
    cases.push_back(bench::emit_case("tseitin_5000", "s", raw,
                                     fields {{"nodes", bench::json_integer(f.size())},
                                       {"clauses", bench::json_integer(clauses)}}));
    logical::splitmix64  random20  {20};
    const logic::formula g         {random_formula(random20, 20, 300)};
    const auto           table_raw {bench::collect([&] { return g.model_count(); }, samples)};
    cases.push_back(bench::emit_case("model_count_20_vars", "s", table_raw,
                                     fields {{"nodes", bench::json_integer(g.size())},
                                       {"models", bench::json_integer(g.model_count())}}));
  }

  const std::string meta {
    bench::json_object({{"library", bench::json_string("logical")}, {"layer", bench::json_string("logic")}})};
  const std::string run  {bench::emit_run(meta, cases)};
  std::fwrite(run.data(), 1, run.size(), stdout);
  std::fputc('\n', stdout);
  return 0;
}

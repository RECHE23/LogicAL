// logical::sat benchmarks, collected by <sciforge/bench.hpp> and written as one sciforge.bench run (JSON) on standard
// output: the CDCL solver on uniform random 3-SAT at the threshold ratio 4.26 (each sample solves a fixed set of
// instances), on pigeonhole formulas, under assumptions (an incremental sequence on one solver), and the DIMACS
// reader on a large formula. Instances are deterministic (logical::splitmix64 seeds), so runs compare.
//
//   bench_sat [samples]      default 10 samples per case
#include <logical/sat/sat.hpp>
#include <sciforge/bench.hpp>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

  namespace sat   = logical::sat;
  namespace bench = sciforge::bench;

  using fields = std::vector<std::pair<std::string, std::string>>;

  //! \brief Solves every formula once; returns the number found satisfiable.
  int solve_all(const std::vector<sat::cnf>& formulas)
  {
    int satisfiable {0};
    for (const sat::cnf& formula : formulas) {
      sat::solver solver {formula};
      satisfiable += solver.solve() == sat::status::satisfiable ? 1 : 0;
    }
    return satisfiable;
  }
} // namespace

int main(int    argc,
         char** argv)
{
  const int                samples {argc > 1 ? std::atoi(argv[1]) : 10};
  std::vector<std::string> cases;

  for (const std::uint32_t n : {100U, 150U, 200U}) {
    std::vector<sat::cnf> formulas;
    for (std::uint64_t seed {0}; seed < 10; ++seed) {
      formulas.push_back(sat::random_k_cnf(n, (n * 426) / 100, 3, seed));
    }
    const int  satisfiable {solve_all(formulas)};
    const auto raw         {bench::collect([&] { return solve_all(formulas); }, samples, 1)};
    cases.push_back(bench::emit_case("random_3sat_" + std::to_string(n), "s", raw,
                                     fields {{"variables", bench::json_integer(n)},
                                       {"instances", bench::json_integer(formulas.size())},
                                       {"satisfiable", bench::json_integer(satisfiable)}}));
  }

  for (const std::uint32_t holes : {6U, 7U, 8U}) {
    const sat::cnf formula {sat::pigeonhole(holes + 1, holes)};
    const auto     raw     {bench::collect([&] { return solve_all({formula}); }, samples, 1)};
    cases.push_back(bench::emit_case("pigeonhole_" + std::to_string(holes + 1) + "_" + std::to_string(holes), "s", raw,
                                     fields {{"holes", bench::json_integer(holes)}}));
  }

  {
    // One solver, 200 solves under random assumptions of 10 literals each: the incremental use the layers above make.
    const sat::cnf formula {sat::random_k_cnf(150, 600, 3, 7)};
    const auto     run     {[&] {
                              sat::solver            solver {formula};
                              logical::splitmix64    random {11};
                              std::vector<sat::literal> assumptions;
                              int                    satisfiable {0};
                              for (int k {0}; k < 200; ++k) {
                                assumptions.clear();
                                for (int a {0}; a < 10; ++a) {
                                  const auto variable {static_cast<std::uint32_t>(random.below(150))};
                                  assumptions.push_back(sat::literal::make(variable, (random.next() & 1U) != 0));
                                }
                                satisfiable += solver.solve(assumptions) == sat::status::satisfiable ? 1 : 0;
                              }
                              return satisfiable;
                            }};
    const auto raw {bench::collect(run, samples, 1)};
    cases.push_back(bench::emit_case("assumptions_200_solves", "s", raw, fields {{"variables", bench::json_integer(150)}}));
  }

  {
    // One solver, 200 solves under assumptions interleaved with clause additions.
    const sat::cnf base  {sat::random_k_cnf(180, 610, 3, 42)};
    const sat::cnf extra {sat::random_k_cnf(180, 100, 3, 99)};
    const auto     run   {[&] {
                            sat::solver               solver {base};
                            logical::splitmix64       random {17};
                            std::vector<sat::literal> assumptions;
                            int                       satisfiable {0};
                            for (std::size_t k {0}; k < 200; ++k) {
                              if (k % 2 == 0) {
                                solver.add_clause(extra.clauses()[k / 2]);
                              }
                              assumptions.clear();
                              for (int a {0}; a < 5; ++a) {
                                const auto variable {static_cast<std::uint32_t>(random.below(180))};
                                assumptions.push_back(sat::literal::make(variable, (random.next() & 1U) != 0));
                              }
                              satisfiable += solver.solve(assumptions) == sat::status::satisfiable ? 1 : 0;
                            }
                            return satisfiable;
                          }};
    const auto raw {bench::collect(run, samples, 1)};
    cases.push_back(bench::emit_case("incremental_200_solves", "s", raw, fields {{"variables", bench::json_integer(180)}}));
  }

  {
    const std::string text {sat::to_dimacs(sat::random_k_cnf(20000, 85200, 3, 3))};
    const auto        raw  {bench::collect([&] { return sat::parse_dimacs(text).num_clauses(); }, samples, 1)};
    cases.push_back(bench::emit_case("parse_dimacs_85200_clauses", "s", raw,
                                     fields {{"bytes", bench::json_integer(text.size())}}));
  }

  const std::string meta {bench::json_object({{"library", bench::json_string("logical")}, {"layer", bench::json_string("sat")}})};
  const std::string run  {bench::emit_run(meta, cases)};
  std::fwrite(run.data(), 1, run.size(), stdout);
  std::fputc('\n', stdout);
  return 0;
}

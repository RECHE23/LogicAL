// logical::sets benchmarks, collected by <sciforge/bench.hpp> and written as one sciforge.bench run (JSON) on standard
// output: the transitive closure (Warshall over bitset rows) of random sparse relations of 256 to 2048 elements, the
// Hasse diagram and a maximum antichain (Dilworth by matching) of random partial orders, equivalence classes, and the
// power-set and set-partition enumerators. Instances are deterministic (logical::splitmix64 seeds), so runs compare.
//
//   bench_sets [samples]      default 10 samples per case
#include <logical/sets/sets.hpp>
#include <sciforge/bench.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

  namespace sets  = logical::sets;
  namespace bench = sciforge::bench;
  using fields    = std::vector<std::pair<std::string, std::string>>;

  //! \brief A random relation on n elements with about `degree` pairs per element.
  sets::relation random_relation(std::size_t   n,
                                 std::uint64_t degree,
                                 std::uint64_t seed)
  {
    logical::splitmix64 random {seed};
    sets::relation      r      {n};
    for (std::size_t k {0}; k < n * degree; ++k) {
      r.add(static_cast<sets::element>(random.below(n)), static_cast<sets::element>(random.below(n)));
    }
    return r;
  }

  //! \brief A random partial order on n elements: random pairs i < j of a hidden ranking, closed.
  sets::relation random_order(std::size_t   n,
                              std::uint64_t degree,
                              std::uint64_t seed)
  {
    logical::splitmix64 random {seed};
    sets::relation      r      {n};
    for (std::size_t k {0}; k < n * degree; ++k) {
      const auto a {static_cast<sets::element>(random.below(n))};
      const auto b {static_cast<sets::element>(random.below(n))};
      if (a < b) {
        r.add(a, b);
      }
    }
    return reflexive_transitive_closure(r);
  }
} // namespace

int main(int    argc,
         char** argv)
{
  const int                samples {argc > 1 ? std::atoi(argv[1]) : 10};
  std::vector<std::string> cases;

  for (const std::size_t n : {256U, 512U, 1024U, 2048U}) {
    const sets::relation r      {random_relation(n, 2, n)};
    const std::size_t    closed {transitive_closure(r).size()};
    const auto           raw    {bench::collect([&] { return transitive_closure(r).size(); }, samples, 1)};
    cases.push_back(bench::emit_case("transitive_closure_" + std::to_string(n), "s", raw,
                                     fields {{"elements", bench::json_integer(n)},
                                       {"pairs", bench::json_integer(r.size())},
                                       {"closure_pairs", bench::json_integer(closed)}}));
  }

  for (const std::size_t n : {128U, 256U}) {
    const sets::relation order     {random_order(n, 2, 7 * n)};
    const std::size_t    covers    {hasse_diagram(order).size()};
    const auto           hasse_raw {bench::collect([&] { return hasse_diagram(order).size(); }, samples, 1)};
    cases.push_back(bench::emit_case("hasse_diagram_" + std::to_string(n), "s", hasse_raw,
                                     fields {{"elements", bench::json_integer(n)},
                                       {"covers", bench::json_integer(covers)}}));
    const std::size_t width         {maximum_antichain(order).size()};
    const auto        antichain_raw {bench::collect([&] { return maximum_antichain(order).size(); }, samples, 1)};
    cases.push_back(bench::emit_case("maximum_antichain_" + std::to_string(n), "s", antichain_raw,
                                     fields {{"elements", bench::json_integer(n)},
                                       {"width", bench::json_integer(width)}}));
  }

  {
    std::vector<sets::element> labels(1024);
    logical::splitmix64        random {5};
    for (sets::element& label : labels) {
      label = static_cast<sets::element>(random.below(32));
    }
    const sets::relation equivalence {sets::equivalence_from_labels(labels)};
    const auto           raw         {bench::collect([&] { return sets::equivalence_classes(equivalence).size(); }, samples, 1)};
    cases.push_back(bench::emit_case("equivalence_classes_1024", "s", raw,
                                     fields {{"elements", bench::json_integer(1024)}}));
  }

  {
    const auto raw {bench::collect(
                      [] {
                        std::size_t total {0};
                        for (sets::power_set_enumerator e {20, sets::subset_order::gray}; !e.done(); e.next()) {
                          total += e.current().size();
                        }
                        return total;
                      },
                      samples, 1)};
    cases.push_back(bench::emit_case("power_set_gray_20", "s", raw, fields {{"subsets", bench::json_integer(1U << 20U)}}));
  }

  {
    const auto raw {bench::collect(
                      [] {
                        std::size_t total {0};
                        for (sets::partition_enumerator e {11}; !e.done(); e.next()) {
                          total += e.block_count();
                        }
                        return total;
                      },
                      samples, 1)};
    cases.push_back(bench::emit_case("set_partitions_11", "s", raw,
                                     fields {{"partitions", bench::json_integer(sets::bell(11))}}));
  }

  const std::string meta {
    bench::json_object({{"library", bench::json_string("logical")}, {"layer", bench::json_string("sets")}})};
  const std::string run  {bench::emit_run(meta, cases)};
  std::fwrite(run.data(), 1, run.size(), stdout);
  std::fputc('\n', stdout);
  return 0;
}

// The sets layer solved by the compiler: equivalence classes, closures, counts, Hasse diagrams and Dilworth
// decompositions computed in constant expressions, then frozen into the program with logical::freeze.
#include <array>
#include <cstddef>
#include <vector>

#include <logical/core/freeze.hpp>
#include <logical/sets/sets.hpp>
#include <sciforge/test/framework.hpp>

using logical::sets::element;
using logical::sets::finite_set;
using logical::sets::pair;
using logical::sets::relation;

namespace {
  // Congruence modulo 3 on {0, …, 11}.
  constexpr relation congruence_mod_3()
  {
    relation r {12};
    for (element a {0}; a < 12; ++a) {
      for (element b {0}; b < 12; ++b) {
        if (a % 3 == b % 3) {
          r.add(a, b);
        }
      }
    }
    return r;
  }

  // The successor relation of a chain 0 → 1 → … → n-1.
  constexpr relation chain(std::size_t n)
  {
    relation r {n};
    for (std::size_t i {1}; i < n; ++i) {
      r.add(static_cast<element>(i - 1), static_cast<element>(i));
    }
    return r;
  }

  // Divisibility on {1, …, 12}, element i standing for i + 1.
  constexpr relation divisibility_12()
  {
    relation r {12};
    for (element a {1}; a <= 12; ++a) {
      for (element b {a}; b <= 12; b += a) {
        r.add(a - 1, b - 1);
      }
    }
    return r;
  }

  constexpr bool mod_3_classes_hold()
  {
    const std::vector<finite_set> classes {equivalence_classes(congruence_mod_3())};
    return classes.size() == 3 && classes[0] == finite_set {12, {0, 3, 6, 9}}
           && classes[1] == finite_set {12, {1, 4, 7, 10}} && classes[2] == finite_set {12, {2, 5, 8, 11}};
  }

  constexpr bool chain_closure_holds()
  {
    const relation closure {transitive_closure(chain(20))};
    for (element a {0}; a < 20; ++a) {
      for (element b {0}; b < 20; ++b) {
        if (closure.contains(a, b) != (a < b)) {
          return false;
        }
      }
    }
    return closure.size() == 190 && closure.is_transitive() && closure.is_asymmetric();
  }

  constexpr bool divisibility_order_holds()
  {
    const relation d {divisibility_12()};
    return d.is_partial_order() && !is_lattice(d) && maximum_antichain(d).size() == 6
           && minimum_chain_partition(d).size() == 6 && longest_chain(d) == std::vector<element> {0, 1, 3, 7}
           && supremum(d, finite_set {12, {3, 5}}) == element {11};
  }
} // namespace

static_assert(mod_3_classes_hold());
static_assert(chain_closure_holds());
static_assert(divisibility_order_holds());
static_assert(logical::sets::bell(10) == 115975);
static_assert(logical::sets::stirling2(10, 2) == 511 && logical::sets::stirling2(12, 6) == 1323652);
static_assert(hasse_diagram(divisibility_12()).size() == 14);

constexpr auto frozen_labels {logical::freeze<[] { return equivalence_labels(congruence_mod_3()); }>()};
constexpr auto frozen_hasse  {logical::freeze<[] { return hasse_diagram(divisibility_12()).pairs(); }>()};
constexpr auto frozen_widest {logical::freeze<[] { return maximum_antichain(divisibility_12()).elements(); }>()};

static_assert(frozen_labels == std::array<element, 12> {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2});
static_assert(frozen_hasse.size() == 14 && frozen_hasse[0] == pair {0, 1} && frozen_hasse[13] == pair {5, 11});
static_assert(frozen_widest.size() == 6);

TEST(sets_compile_time_frozen_results)
{
  EXPECT(mod_3_classes_hold());
  EXPECT(chain_closure_holds());
  EXPECT(divisibility_order_holds());
  EXPECT_EQ(frozen_labels[11], 2);
  EXPECT_EQ(frozen_hasse.size(), 14);
  const relation          d      {divisibility_12()};
  const std::vector<pair> covers {hasse_diagram(d).pairs()};
  EXPECT(std::vector<pair>(frozen_hasse.begin(), frozen_hasse.end()) == covers);
  EXPECT(is_antichain(d, finite_set {12, std::vector<element>(frozen_widest.begin(), frozen_widest.end())}));
}

// Tests of the partial-order algorithms of logical::sets: Hasse diagrams, extremal elements, bounds, lattices,
// linear extensions, chains and antichains (Dilworth).
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include <logical/core/random.hpp>
#include <logical/sets/order.hpp>
#include <sciforge/test/framework.hpp>

using logical::sets::element;
using logical::sets::finite_set;
using logical::sets::pair;
using logical::sets::relation;

namespace {
  // Divisibility on {1, …, n}, element i standing for i + 1.
  relation divisibility(std::size_t n)
  {
    relation r {n};
    for (std::size_t a {1}; a <= n; ++a) {
      for (std::size_t b {a}; b <= n; b += a) {
        r.add(static_cast<element>(a - 1), static_cast<element>(b - 1));
      }
    }
    return r;
  }

  // A random partial order: a random relation between i < j, closed, then relabelled by a random permutation.
  relation random_order(logical::splitmix64& rng,
                        std::size_t          n,
                        std::uint64_t        percent)
  {
    std::vector<element> label(n);
    for (std::size_t i {0}; i < n; ++i) {
      label[i] = static_cast<element>(i);
    }
    for (std::size_t i {n}; i > 1; --i) {
      std::swap(label[i - 1], label[rng.below(i)]);
    }
    relation r {n};
    for (std::size_t i {0}; i < n; ++i) {
      for (std::size_t j {i + 1}; j < n; ++j) {
        if (rng.below(100) < percent) {
          r.add(label[i], label[j]);
        }
      }
    }
    return reflexive_transitive_closure(r);
  }

  std::size_t brute_force_width(const relation& order)
  {
    const std::size_t n    {order.source_size()};
    std::size_t       best {0};
    for (std::uint64_t mask {0}; mask < (std::uint64_t {1} << n); ++mask) {
      finite_set s {n};
      for (std::size_t i {0}; i < n; ++i) {
        if (((mask >> i) & 1U) != 0) {
          s.insert(static_cast<element>(i));
        }
      }
      if (s.size() > best && is_antichain(order, s)) {
        best = s.size();
      }
    }
    return best;
  }

  std::size_t brute_force_height(const relation& order)
  {
    const std::size_t n    {order.source_size()};
    std::size_t       best {0};
    for (std::uint64_t mask {0}; mask < (std::uint64_t {1} << n); ++mask) {
      finite_set s {n};
      for (std::size_t i {0}; i < n; ++i) {
        if (((mask >> i) & 1U) != 0) {
          s.insert(static_cast<element>(i));
        }
      }
      if (s.size() > best && is_chain(order, s)) {
        best = s.size();
      }
    }
    return best;
  }
} // namespace

TEST(sets_order_hasse)
{
  const relation covers {hasse_diagram(divisibility(12))};
  EXPECT_EQ(covers.pairs(), (std::vector<pair> {{0, 1}, {0, 2}, {0, 4}, {0, 6}, {0, 10}, {1, 3}, {1, 5}, {1, 9},
                               {2, 5}, {2, 8}, {3, 7}, {3, 11}, {4, 9}, {5, 11}}));
  EXPECT(reflexive_transitive_closure(covers) == divisibility(12));
  EXPECT(hasse_diagram(relation {0}).empty());
  EXPECT_THROWS((void)hasse_diagram(relation::from_pairs(2, {{0, 1}})), std::invalid_argument);
  EXPECT_THROWS((void)hasse_diagram(relation {2, 3}), std::invalid_argument);
}

TEST(sets_order_extremal_elements)
{
  const relation d {divisibility(12)};
  EXPECT_EQ(minimal_elements(d), (finite_set {12, {0}}));
  EXPECT_EQ(maximal_elements(d), (finite_set {12, {6, 7, 8, 9, 10, 11}}));
  EXPECT_EQ(least_element(d), std::optional<element> {0});
  EXPECT(!greatest_element(d).has_value());

  const finite_set from_two {12, {1, 2, 3, 5, 7, 11}}; // 2 3 4 6 8 12
  EXPECT_EQ(minimal_elements(d, from_two), (finite_set {12, {1, 2}}));
  EXPECT_EQ(maximal_elements(d, from_two), (finite_set {12, {7, 11}}));
  EXPECT(!least_element(d, from_two).has_value());
  EXPECT(!greatest_element(d, from_two).has_value());
  const finite_set divisors_of_12 {12, {0, 1, 2, 3, 5, 11}};
  EXPECT_EQ(least_element(d, divisors_of_12), std::optional<element> {0});
  EXPECT_EQ(greatest_element(d, divisors_of_12), std::optional<element> {11});
  EXPECT(minimal_elements(d, finite_set {12}).empty());

  const relation   not_order {relation::from_pairs(2, {{0, 1}})};
  const finite_set wrong     {5};
  EXPECT_THROWS((void)minimal_elements(not_order), std::invalid_argument);
  EXPECT_THROWS((void)maximal_elements(not_order), std::invalid_argument);
  EXPECT_THROWS((void)least_element(not_order), std::invalid_argument);
  EXPECT_THROWS((void)greatest_element(not_order), std::invalid_argument);
  EXPECT_THROWS((void)minimal_elements(d, wrong), std::invalid_argument);
  EXPECT_THROWS((void)maximal_elements(d, wrong), std::invalid_argument);
  EXPECT_THROWS((void)least_element(d, wrong), std::invalid_argument);
  EXPECT_THROWS((void)greatest_element(d, wrong), std::invalid_argument);
}

TEST(sets_order_bounds)
{
  const relation   d         {divisibility(12)};
  const finite_set two_three {12, {1, 2}};
  EXPECT_EQ(upper_bounds(d, two_three), (finite_set {12, {5, 11}}));
  EXPECT_EQ(lower_bounds(d, two_three), (finite_set {12, {0}}));
  EXPECT_EQ(supremum(d, two_three), std::optional<element> {5});
  EXPECT_EQ(infimum(d, two_three), std::optional<element> {0});
  EXPECT_EQ(infimum(d, finite_set {12, {3, 5}}), std::optional<element> {1}); // gcd(4, 6) = 2
  EXPECT(!supremum(d, finite_set {12, {6, 7}}).has_value());                  // lcm(7, 8) = 56
  // The empty set: every element bounds it, so its supremum is the least element and its infimum the greatest.
  EXPECT_EQ(upper_bounds(d, finite_set {12}).size(), 12);
  EXPECT_EQ(supremum(d, finite_set {12}), std::optional<element> {0});
  EXPECT(!infimum(d, finite_set {12}).has_value());

  const relation not_order {relation::from_pairs(2, {{0, 1}})};
  EXPECT_THROWS((void)upper_bounds(not_order, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)lower_bounds(not_order, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)supremum(not_order, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)infimum(not_order, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)upper_bounds(d, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)lower_bounds(d, finite_set {2}), std::invalid_argument);
}

TEST(sets_order_lattices)
{
  EXPECT(!is_lattice(divisibility(12)));
  // The divisors of 12 under divisibility, relabelled 0..5 = 1 2 3 4 6 12.
  const std::vector<std::size_t> divisors {1, 2, 3, 4, 6, 12};
  relation                       lattice  {6};
  for (std::size_t a {0}; a < 6; ++a) {
    for (std::size_t b {0}; b < 6; ++b) {
      if (divisors[b] % divisors[a] == 0) {
        lattice.add(static_cast<element>(a), static_cast<element>(b));
      }
    }
  }
  EXPECT(is_lattice(lattice));
  EXPECT(is_lattice(relation {0}));
  EXPECT(is_lattice(reflexive_transitive_closure(relation::from_pairs(4, {{0, 1}, {1, 2}, {2, 3}}))));
  // Two incomparable elements with a common upper bound but no lower one: joins exist, a meet does not.
  EXPECT(!is_lattice(relation::from_pairs(3, {{0, 0}, {1, 1}, {2, 2}, {0, 2}, {1, 2}})));
  // An antichain of two: neither.
  EXPECT(!is_lattice(relation::identity(2)));
  EXPECT_THROWS((void)is_lattice(relation::from_pairs(2, {{0, 1}})), std::invalid_argument);
}

TEST(sets_order_linear_extension)
{
  std::vector<element> natural(12);
  for (std::size_t i {0}; i < 12; ++i) {
    natural[i] = static_cast<element>(i);
  }
  EXPECT_EQ(linear_extension(divisibility(12)), natural);
  EXPECT_EQ(linear_extension(relation::from_pairs(4, {{3, 1}, {1, 0}, {2, 2}})), (std::vector<element> {2, 3, 1, 0}));
  EXPECT(linear_extension(relation {0}).empty());
  EXPECT_THROWS((void)linear_extension(relation::from_pairs(3, {{0, 1}, {1, 2}, {2, 0}})), std::invalid_argument);
  EXPECT_THROWS((void)linear_extension(relation {2, 3}), std::invalid_argument);
}

TEST(sets_order_chains_and_antichains)
{
  const relation d {divisibility(12)};
  EXPECT(is_chain(d, finite_set {12, {0, 1, 3, 7}}));
  EXPECT(!is_chain(d, finite_set {12, {0, 1, 2}}));
  EXPECT(is_antichain(d, finite_set {12, {6, 7, 8, 9, 10, 11}}));
  EXPECT(!is_antichain(d, finite_set {12, {1, 3}}));
  EXPECT(is_chain(d, finite_set {12}) && is_antichain(d, finite_set {12}));

  EXPECT_EQ(longest_chain(d), (std::vector<element> {0, 1, 3, 7}));
  const finite_set widest {maximum_antichain(d)};
  EXPECT_EQ(widest.size(), 6);
  EXPECT(is_antichain(d, widest));
  const std::vector<std::vector<element>> chains {minimum_chain_partition(d)};
  EXPECT_EQ(chains.size(), 6);
  for (const std::vector<element>& chain : chains) {
    EXPECT(is_chain(d, finite_set {12, chain}));
  }
  EXPECT(longest_chain(relation {0}).empty());
  EXPECT(maximum_antichain(relation {0}).empty());
  EXPECT(minimum_chain_partition(relation {0}).empty());

  const relation not_order {relation::from_pairs(2, {{0, 1}})};
  EXPECT_THROWS((void)is_chain(not_order, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)is_antichain(not_order, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)is_chain(d, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)is_antichain(d, finite_set {2}), std::invalid_argument);
  EXPECT_THROWS((void)longest_chain(not_order), std::invalid_argument);
  EXPECT_THROWS((void)maximum_antichain(not_order), std::invalid_argument);
  EXPECT_THROWS((void)minimum_chain_partition(not_order), std::invalid_argument);
}

TEST(sets_order_dilworth_random)
{
  logical::splitmix64 rng {2024};
  for (int round {0}; round < 300; ++round) {
    const std::size_t n         {static_cast<std::size_t>(1 + rng.below(10))};
    const relation    order     {random_order(rng, n, 10 + rng.below(60))};
    EXPECT(order.is_partial_order());
    const std::size_t width     {brute_force_width(order)};
    const finite_set  antichain {maximum_antichain(order)};
    EXPECT_EQ(antichain.size(), width);
    EXPECT(is_antichain(order, antichain));
    const std::vector<std::vector<element>> chains {minimum_chain_partition(order)};
    EXPECT_EQ(chains.size(), width);
    finite_set covered                             {n};
    for (const std::vector<element>& chain : chains) {
      const finite_set members {n, chain};
      EXPECT(is_chain(order, members));
      EXPECT(members.is_disjoint_from(covered));
      covered |= members;
    }
    EXPECT_EQ(covered.size(), n);
    const std::vector<element> tallest {longest_chain(order)};
    EXPECT_EQ(tallest.size(), brute_force_height(order));
    for (std::size_t i {1}; i < tallest.size(); ++i) {
      EXPECT(order.contains(tallest[i - 1], tallest[i]));
    }
    const std::vector<element> line {linear_extension(order)};
    std::vector<std::size_t>   position(n);
    for (std::size_t i {0}; i < n; ++i) {
      position[line[i]] = i;
    }
    for (const auto& [a, b] : order.pairs()) {
      EXPECT(position[a] <= position[b]);
    }
    EXPECT(reflexive_transitive_closure(hasse_diagram(order)) == order);
  }
}

TEST(sets_order_linear_extension_long_path)
{
  // Kahn's algorithm on a covering path: the ready set is a bitset, not a call stack. Relation rows are dense
  // bitsets (Θ(n²) bits), so n stays within the quadratic memory budget.
  constexpr std::size_t n {1500};
  relation              r {n};
  for (std::size_t i {0}; i + 1 < n; ++i) {
    r.add(static_cast<element>(i), static_cast<element>(i + 1));
  }
  const std::vector<element> line {linear_extension(r)};
  EXPECT_EQ(line.size(), n);
  EXPECT_EQ(line.front(), 0);
  EXPECT_EQ(line.back(), static_cast<element>(n - 1));
}

TEST(sets_order_dilworth_long_chain)
{
  // Dilworth matching (Kuhn with an explicit stack) on a total order of 1500 elements: n − 1 matched pairs, one chain.
  constexpr std::size_t n     {1500};
  relation              order {n};
  for (std::size_t i {0}; i < n; ++i) {
    for (std::size_t j {i}; j < n; ++j) {
      order.add(static_cast<element>(i), static_cast<element>(j));
    }
  }
  const std::vector<std::vector<element>> chains {minimum_chain_partition(order)};
  EXPECT_EQ(chains.size(), 1);
  EXPECT_EQ(chains[0].size(), n);
  EXPECT_EQ(maximum_antichain(order).size(), 1);
  EXPECT_EQ(longest_chain(order).size(), n);
}

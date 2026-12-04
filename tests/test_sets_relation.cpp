// Tests of logical::sets::relation: construction, images, properties, algebra, closures and equivalences.
#include <cstddef>
#include <stdexcept>
#include <vector>

#include <logical/sets/relation.hpp>
#include <sciforge/test/framework.hpp>

using logical::sets::element;
using logical::sets::equivalence_from_partition;
using logical::sets::finite_set;
using logical::sets::max_universe;
using logical::sets::pair;
using logical::sets::relation;

namespace {
  relation make(std::size_t              n,
                const std::vector<pair>& pairs)
  {
    return relation::from_pairs(n, pairs);
  }
} // namespace

TEST(sets_relation_construction)
{
  const relation none;
  EXPECT_EQ(none.source_size(), 0);
  EXPECT_EQ(none.target_size(), 0);
  EXPECT(none.is_homogeneous());
  EXPECT(none.empty());

  const relation r {relation::from_pairs(3, 4, {{0, 3}, {2, 1}, {0, 3}, {0, 0}})};
  EXPECT_EQ(r.source_size(), 3);
  EXPECT_EQ(r.target_size(), 4);
  EXPECT(!r.is_homogeneous());
  EXPECT_EQ(r.size(), 3);
  EXPECT(!r.empty());
  EXPECT_EQ(r.pairs(), (std::vector<pair> {{0, 0}, {0, 3}, {2, 1}}));
  EXPECT(r.contains(2, 1));
  EXPECT(!r.contains(1, 1));
  EXPECT(!r.contains(5, 1));
  EXPECT(!r.contains(2, 9));

  EXPECT_EQ(relation::identity(3).pairs(), (std::vector<pair> {{0, 0}, {1, 1}, {2, 2}}));
  EXPECT_EQ(relation::universal(2, 3).size(), 6);
  EXPECT_EQ(relation {5}.target_size(), 5);

  EXPECT_THROWS(relation(max_universe + 1, 1), std::length_error);
  EXPECT_THROWS(relation(1, max_universe + 1), std::length_error);
  EXPECT_THROWS(relation::from_pairs(2, {{0, 2}}), std::out_of_range);
  EXPECT_THROWS(relation::from_pairs(2, {{2, 0}}), std::out_of_range);
}

TEST(sets_relation_edit_and_views)
{
  relation r {3, 4};
  EXPECT(r.add(1, 2));
  EXPECT(!r.add(1, 2));
  EXPECT(r.add(1, 3));
  EXPECT(r.add(2, 3));
  EXPECT(r.remove(1, 3));
  EXPECT(!r.remove(1, 3));
  EXPECT_THROWS(r.add(3, 0), std::out_of_range);
  EXPECT_THROWS(r.remove(0, 4), std::out_of_range);

  EXPECT_EQ(r.row(1), (finite_set {4, {2}}));
  EXPECT_EQ(r.column(3), (finite_set {3, {2}}));
  EXPECT_THROWS((void)r.row(3), std::out_of_range);
  EXPECT_THROWS((void)r.column(4), std::out_of_range);

  EXPECT_EQ(r.domain(), (finite_set {3, {1, 2}}));
  EXPECT_EQ(r.range(), (finite_set {4, {2, 3}}));
  EXPECT_EQ(r.image(finite_set {3, {0, 1}}), (finite_set {4, {2}}));
  EXPECT_EQ(r.preimage(finite_set {4, {3}}), (finite_set {3, {2}}));
  EXPECT_THROWS((void)r.image(finite_set {4}), std::invalid_argument);
  EXPECT_THROWS((void)r.preimage(finite_set {3}), std::invalid_argument);
}

TEST(sets_relation_endo_properties)
{
  const relation equality {relation::identity(4)};
  EXPECT(equality.is_reflexive());
  EXPECT(!equality.is_irreflexive());
  EXPECT(equality.is_symmetric());
  EXPECT(equality.is_antisymmetric());
  EXPECT(!equality.is_asymmetric());
  EXPECT(equality.is_transitive());
  EXPECT(!equality.is_connex());
  EXPECT(equality.is_equivalence());
  EXPECT(equality.is_preorder());
  EXPECT(equality.is_partial_order());
  EXPECT(!equality.is_total_order());

  const relation less {make(3, {{0, 1}, {0, 2}, {1, 2}})};
  EXPECT(!less.is_reflexive());
  EXPECT(less.is_irreflexive());
  EXPECT(!less.is_symmetric());
  EXPECT(less.is_antisymmetric());
  EXPECT(less.is_asymmetric());
  EXPECT(less.is_transitive());
  EXPECT(!less.is_connex());
  EXPECT(!less.is_equivalence());

  const relation less_equal {reflexive_closure(less)};
  EXPECT(less_equal.is_connex());
  EXPECT(less_equal.is_total_order());
  EXPECT(less_equal.is_partial_order());

  const relation mixed {make(3, {{0, 0}, {0, 1}, {1, 0}, {1, 2}})};
  EXPECT(!mixed.is_reflexive());
  EXPECT(!mixed.is_irreflexive());
  EXPECT(!mixed.is_antisymmetric());
  EXPECT(!mixed.is_asymmetric());
  EXPECT(!mixed.is_transitive());

  // Short circuits of the composite properties.
  const relation symmetric_not_transitive {make(3, {{0, 0}, {1, 1}, {2, 2}, {0, 1}, {1, 0}, {1, 2}, {2, 1}})};
  EXPECT(!symmetric_not_transitive.is_equivalence());
  const relation reflexive_not_symmetric  {reflexive_closure(less)};
  EXPECT(!reflexive_not_symmetric.is_equivalence());
  const relation preorder                 {make(2, {{0, 0}, {1, 1}, {0, 1}, {1, 0}})};
  EXPECT(preorder.is_preorder());
  EXPECT(!preorder.is_partial_order());
  EXPECT(!make(2, {{0, 0}, {1, 1}, {0, 1}, {1, 0}, {0, 1}}).is_total_order());
  const relation reflexive_antisymmetric_intransitive {make(3, {{0, 0}, {1, 1}, {2, 2}, {0, 1}, {1, 2}})};
  EXPECT(!reflexive_antisymmetric_intransitive.is_partial_order());
  EXPECT(!reflexive_antisymmetric_intransitive.is_preorder());
  EXPECT(!less.is_preorder());
  EXPECT(!less.is_partial_order());

  const relation empty {0};
  EXPECT(empty.is_reflexive() && empty.is_irreflexive() && empty.is_connex() && empty.is_total_order());

  const relation hetero {2, 3};
  EXPECT_THROWS((void)hetero.is_reflexive(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_irreflexive(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_symmetric(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_antisymmetric(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_asymmetric(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_transitive(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_connex(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_equivalence(), std::invalid_argument);
  EXPECT_THROWS((void)hetero.is_partial_order(), std::invalid_argument);
}

TEST(sets_relation_function_properties)
{
  const relation bijection {relation::from_pairs(3, 3, {{0, 2}, {1, 0}, {2, 1}})};
  EXPECT(bijection.is_functional());
  EXPECT(bijection.is_left_total());
  EXPECT(bijection.is_function());
  EXPECT(bijection.is_injective());
  EXPECT(bijection.is_surjective());
  EXPECT(bijection.is_bijective());

  const relation into {relation::from_pairs(2, 3, {{0, 0}, {1, 2}})};
  EXPECT(into.is_function());
  EXPECT(into.is_injective());
  EXPECT(!into.is_surjective());
  EXPECT(!into.is_bijective());

  const relation onto {relation::from_pairs(3, 2, {{0, 0}, {1, 1}, {2, 1}})};
  EXPECT(onto.is_function());
  EXPECT(!onto.is_injective());
  EXPECT(onto.is_surjective());
  EXPECT(!onto.is_bijective());

  const relation multi {relation::from_pairs(2, 2, {{0, 0}, {0, 1}})};
  EXPECT(!multi.is_functional());
  EXPECT(!multi.is_left_total());
  EXPECT(!multi.is_function());
  EXPECT(!multi.is_bijective());

  const relation partial {relation::from_pairs(2, 2, {{0, 1}})};
  EXPECT(partial.is_functional());
  EXPECT(!partial.is_function());
  // A bijective-looking relation that is injective and surjective but not functional.
  const relation spread {relation::from_pairs(1, 2, {{0, 0}, {0, 1}})};
  EXPECT(spread.is_injective());
  EXPECT(spread.is_surjective());
  EXPECT(!spread.is_bijective());
  // Functional and total and surjective but not injective.
  EXPECT(!relation::from_pairs(2, 1, {{0, 0}, {1, 0}}).is_bijective());
}

TEST(sets_relation_algebra)
{
  const relation r {make(3, {{0, 1}, {1, 2}})};
  const relation s {make(3, {{0, 1}, {2, 0}})};
  EXPECT_EQ((r | s).pairs(), (std::vector<pair> {{0, 1}, {1, 2}, {2, 0}}));
  EXPECT_EQ((r & s).pairs(), (std::vector<pair> {{0, 1}}));
  EXPECT(r == r);
  EXPECT(r != s);
  EXPECT((relation {2, 3} != relation {2, 2}));
  EXPECT_THROWS(r | relation {4}, std::invalid_argument);
  EXPECT_THROWS((r & relation {3, 4}), std::invalid_argument);

  const relation a_to_b {relation::from_pairs(2, 3, {{0, 1}, {1, 2}, {1, 0}})};
  const relation b_to_c {relation::from_pairs(3, 2, {{1, 1}, {2, 0}})};
  const relation a_to_c {compose(a_to_b, b_to_c)};
  EXPECT_EQ(a_to_c.source_size(), 2);
  EXPECT_EQ(a_to_c.target_size(), 2);
  EXPECT_EQ(a_to_c.pairs(), (std::vector<pair> {{0, 1}, {1, 0}}));
  EXPECT_THROWS(compose(a_to_b, a_to_b), std::invalid_argument);

  const relation back {inverse(a_to_b)};
  EXPECT_EQ(back.source_size(), 3);
  EXPECT_EQ(back.target_size(), 2);
  EXPECT_EQ(back.pairs(), (std::vector<pair> {{0, 1}, {1, 0}, {2, 1}}));
  EXPECT(inverse(back) == a_to_b);
}

TEST(sets_relation_closures)
{
  const relation chain {make(4, {{0, 1}, {1, 2}, {2, 3}})};
  EXPECT_EQ(transitive_closure(chain).pairs(), (std::vector<pair> {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}}));
  EXPECT_EQ(reflexive_transitive_closure(chain).size(), 10);
  EXPECT_EQ(reflexive_closure(chain).size(), 7);
  EXPECT_EQ(symmetric_closure(chain).size(), 6);
  EXPECT(symmetric_closure(chain).is_symmetric());

  const relation cycle {make(3, {{0, 1}, {1, 2}, {2, 0}})};
  EXPECT(transitive_closure(cycle) == relation::universal(3, 3));
  EXPECT(logical::sets::transitive_closure(chain).is_transitive());

  const relation hetero {2, 3};
  EXPECT_THROWS(reflexive_closure(hetero), std::invalid_argument);
  EXPECT_THROWS(symmetric_closure(hetero), std::invalid_argument);
  EXPECT_THROWS(transitive_closure(hetero), std::invalid_argument);
  EXPECT_THROWS(reflexive_transitive_closure(hetero), std::invalid_argument);
}

TEST(sets_relation_equivalences)
{
  relation mod3 {9};
  for (element a {0}; a < 9; ++a) {
    for (element b {0}; b < 9; ++b) {
      if (a % 3 == b % 3) {
        mod3.add(a, b);
      }
    }
  }
  const std::vector<finite_set> classes {equivalence_classes(mod3)};
  EXPECT_EQ(classes.size(), 3);
  EXPECT_EQ(classes[0], (finite_set {9, {0, 3, 6}}));
  EXPECT_EQ(classes[2], (finite_set {9, {2, 5, 8}}));
  EXPECT_EQ(equivalence_labels(mod3), (std::vector<element> {0, 1, 2, 0, 1, 2, 0, 1, 2}));
  EXPECT(equivalence_from_partition(9, classes) == mod3);
  EXPECT(logical::sets::equivalence_from_labels({0, 1, 2, 0, 1, 2, 0, 1, 2}) == mod3);
  EXPECT(logical::sets::equivalence_from_labels({7, 7}) == relation::universal(2, 2));
  EXPECT(equivalence_classes(relation {0}).empty());

  EXPECT_THROWS((void)equivalence_classes(make(2, {{0, 1}})), std::invalid_argument);
  EXPECT_THROWS((void)equivalence_labels(make(2, {{0, 1}})), std::invalid_argument);
  const finite_set a {4, {0, 1}};
  const finite_set b {4, {2, 3}};
  EXPECT_THROWS((void)equivalence_from_partition(4, {a, finite_set {5, {2, 3}}}), std::invalid_argument);
  EXPECT_THROWS((void)equivalence_from_partition(4, {a, b, finite_set {4}}), std::invalid_argument);
  EXPECT_THROWS((void)equivalence_from_partition(4, {a, finite_set {4, {1, 2, 3}}}), std::invalid_argument);
  EXPECT_THROWS((void)equivalence_from_partition(4, {a}), std::invalid_argument);
  EXPECT(equivalence_from_partition(4, {b, a}).is_equivalence());
}

// Tests of logical::sets::function: conversion from relations, composition, inverses, fixed points and cycles.
#include <cstddef>
#include <stdexcept>
#include <vector>

#include <logical/sets/function.hpp>
#include <sciforge/test/framework.hpp>

using logical::sets::element;
using logical::sets::finite_set;
using logical::sets::function;
using logical::sets::max_universe;
using logical::sets::pair;
using logical::sets::relation;

TEST(sets_function_construction)
{
  const function none;
  EXPECT_EQ(none.domain_size(), 0);
  EXPECT_EQ(none.codomain_size(), 0);
  EXPECT(none.is_permutation());

  const function f {4, {3, 3, 0}};
  EXPECT_EQ(f.domain_size(), 3);
  EXPECT_EQ(f.codomain_size(), 4);
  EXPECT_EQ(f(0), 3);
  EXPECT_EQ(f(2), 0);
  EXPECT_EQ(f.images(), (std::vector<element> {3, 3, 0}));
  EXPECT_THROWS((void)f(3), std::out_of_range);
  EXPECT_THROWS((function {2, {0, 2}}), std::out_of_range);
  EXPECT_THROWS((function {max_universe + 1, {}}), std::length_error);
  EXPECT_THROWS(function::identity(max_universe + 1), std::length_error);
  EXPECT_EQ(function::identity(3).images(), (std::vector<element> {0, 1, 2}));

  EXPECT_EQ(f.to_relation().pairs(), (std::vector<pair> {{0, 3}, {1, 3}, {2, 0}}));
  EXPECT(function::from_relation(f.to_relation()) == f);
  EXPECT_THROWS(function::from_relation(relation::from_pairs(2, 2, {{0, 0}})), std::invalid_argument);
  EXPECT_THROWS(function::from_relation(relation::from_pairs(1, 2, {{0, 0}, {0, 1}})), std::invalid_argument);
  EXPECT(!(f == function {3, {0, 0, 0}}));
  EXPECT(!(f == function {4, {3, 3}}));
}

TEST(sets_function_images)
{
  const function f {4, {3, 3, 0}};
  EXPECT_EQ(f.image(finite_set {3, {0, 1}}), (finite_set {4, {3}}));
  EXPECT_EQ(f.preimage(finite_set {4, {3, 1}}), (finite_set {3, {0, 1}}));
  EXPECT_THROWS((void)f.image(finite_set {4}), std::invalid_argument);
  EXPECT_THROWS((void)f.preimage(finite_set {3}), std::invalid_argument);
}

TEST(sets_function_properties)
{
  const function shift {3, {1, 2, 0}};
  EXPECT(shift.is_injective() && shift.is_surjective() && shift.is_bijective() && shift.is_permutation());
  const function into  {4, {1, 2, 0}};
  EXPECT(into.is_injective());
  EXPECT(!into.is_surjective());
  EXPECT(!into.is_bijective());
  EXPECT(!into.is_permutation());
  const function onto {2, {1, 0, 1}};
  EXPECT(!onto.is_injective());
  EXPECT(onto.is_surjective());
  EXPECT(!onto.is_bijective());
  const function collapse {3, {1, 1, 0}};
  EXPECT(!collapse.is_permutation());
}

TEST(sets_function_algebra)
{
  const function f         {3, {2, 0}};    // {0,1} → {0,1,2}
  const function g         {2, {1, 1, 0}}; // {0,1,2} → {0,1}
  const function g_after_f {compose(f, g)};
  EXPECT_EQ(g_after_f.images(), (std::vector<element> {0, 1}));
  EXPECT_EQ(g_after_f.codomain_size(), 2);
  EXPECT(compose(f, g).to_relation() == compose(f.to_relation(), g.to_relation()));
  EXPECT_THROWS(compose(f, f), std::invalid_argument);

  const function shift {4, {1, 2, 3, 0}};
  EXPECT_EQ(inverse(shift).images(), (std::vector<element> {3, 0, 1, 2}));
  EXPECT(compose(shift, inverse(shift)) == function::identity(4));
  EXPECT_THROWS(inverse(f), std::invalid_argument);
}

TEST(sets_function_fixed_points_and_cycles)
{
  const function p {7, {0, 2, 3, 1, 4, 6, 5}};
  EXPECT_EQ(fixed_points(p), (std::vector<element> {0, 4}));
  EXPECT_EQ(cycles(p), (std::vector<std::vector<element>> {{0}, {1, 2, 3}, {4}, {5, 6}}));
  EXPECT_EQ(fixed_points(function {3, {1, 1, 0}}), (std::vector<element> {1}));
  EXPECT(cycles(function {}).empty());
  EXPECT_THROWS(fixed_points(function {3, {1, 1}}), std::invalid_argument);
  EXPECT_THROWS(cycles(function {3, {1, 1, 0}}), std::invalid_argument);
}

// logical::csp's domain store: interval and sparse domains, removals, bound moves and assignment with the change each
// reports, iteration, backtrackable state, and the trail restoring all of it; plus the rounding divisions.
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/domain.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::detail::change;
  using csp::detail::domain_store;

  using values = std::vector<std::int64_t>;

  constexpr bool divisions()
  {
    using csp::detail::ceil_div;
    using csp::detail::floor_div;
    return floor_div(7, 2) == 3 && floor_div(-7, 2) == -4 && floor_div(7, -2) == -4 && floor_div(-7, -2) == 3
           && floor_div(6, 3) == 2 && floor_div(-6, 3) == -2 && ceil_div(7, 2) == 4 && ceil_div(-7, 2) == -3
           && ceil_div(7, -2) == -3 && ceil_div(-7, -2) == 4 && ceil_div(6, -3) == -2;
  }

  static_assert(divisions());

  // A domain spanning several words, shrunk from both ends, then restored by the trail.
  constexpr bool wide_domain_round_trip()
  {
    domain_store d;
    const auto   x     {d.add_interval(-100, 200)};
    const auto   start {d.mark()};
    bool         ok    {d.restrict_min(x, 70) == change::bounds && d.restrict_max(x, 130) == change::bounds};
    ok = ok && d.size(x) == 61 && d.min(x) == 70 && d.max(x) == 130;
    d.undo(start);
    return ok && d.size(x) == 301 && d.min(x) == -100 && d.max(x) == 200;
  }

  static_assert(wide_domain_round_trip());
} // namespace

TEST(csp_domain_interval)
{
  domain_store d;
  const auto   x {d.add_interval(-3, 4)};
  EXPECT_EQ(d.var_count(), 1);
  EXPECT_EQ(d.min(x), -3);
  EXPECT_EQ(d.max(x), 4);
  EXPECT_EQ(d.size(x), 8);
  EXPECT(!d.fixed(x));
  EXPECT(d.contains(x, 0));
  EXPECT(!d.contains(x, 5));
  EXPECT(!d.contains(x, -4));
  EXPECT_EQ(d.values(x), (values {-3, -2, -1, 0, 1, 2, 3, 4}));
  // A whole number of words, then one more bit.
  const auto y {d.add_interval(0, 63)};
  EXPECT_EQ(d.size(y), 64);
  EXPECT_EQ(d.max(y), 63);
  const auto z {d.add_interval(0, 64)};
  EXPECT_EQ(d.size(z), 65);
  EXPECT(d.contains(z, 64));
}

TEST(csp_domain_sparse)
{
  domain_store d;
  const auto   x {d.add_values({9, 2, 5, 2, 130})};
  EXPECT_EQ(d.size(x), 4);
  EXPECT_EQ(d.min(x), 2);
  EXPECT_EQ(d.max(x), 130);
  EXPECT_EQ(d.values(x), (values {2, 5, 9, 130}));
  EXPECT_EQ(d.next(x, 9), 130);
  EXPECT_EQ(d.next(x, 1), 2);
  EXPECT_EQ(d.next(x, 130), 131);
  EXPECT_EQ(d.prev(x, 130), 9);
  EXPECT_EQ(d.prev(x, 2), 1);
  EXPECT_EQ(d.prev(x, 500), 130);
  EXPECT_EQ(d.nth(x, 0), 2);
  EXPECT_EQ(d.nth(x, 3), 130);
  EXPECT_EQ(d.nth(x, 2), 9);
}

TEST(csp_domain_errors)
{
  domain_store d;
  EXPECT_THROWS((void)d.add_interval(3, 2), std::invalid_argument);
  EXPECT_THROWS((void)d.add_interval(-csp::value_limit - 1, 0), std::out_of_range);
  EXPECT_THROWS((void)d.add_interval(0, csp::value_limit + 1), std::out_of_range);
  EXPECT_THROWS((void)d.add_interval(0, csp::max_domain_width), std::length_error);
  EXPECT_THROWS((void)d.add_values({}), std::invalid_argument);
  EXPECT_THROWS((void)d.add_values({0, csp::value_limit + 1}), std::out_of_range);
  EXPECT_EQ(d.var_count(), 0);
}

TEST(csp_domain_remove)
{
  domain_store d;
  const auto   x {d.add_interval(0, 3)};
  EXPECT(d.remove(x, 7) == change::none);
  EXPECT(d.remove(x, 1) == change::domain);
  EXPECT(d.remove(x, 1) == change::none);
  EXPECT(d.remove(x, 0) == change::bounds);
  EXPECT_EQ(d.min(x), 2);
  EXPECT(d.remove(x, 3) == change::fixed);
  EXPECT(d.fixed(x));
  EXPECT_EQ(d.max(x), 2);
  EXPECT(d.remove(x, 2) == change::failed);
  EXPECT_EQ(d.size(x), 1);
  // Removing the maximum moves it down across a word.
  const auto y {d.add_values({0, 1, 100})};
  EXPECT(d.remove(y, 100) == change::bounds);
  EXPECT_EQ(d.max(y), 1);
}

TEST(csp_domain_bounds_and_assign)
{
  domain_store d;
  const auto   x {d.add_values({0, 3, 70, 140, 200})};
  EXPECT(d.restrict_min(x, -5) == change::none);
  EXPECT(d.restrict_min(x, 201) == change::failed);
  EXPECT(d.restrict_min(x, 4) == change::bounds);
  EXPECT_EQ(d.min(x), 70);
  EXPECT(d.restrict_max(x, 500) == change::none);
  EXPECT(d.restrict_max(x, 10) == change::failed);
  EXPECT(d.restrict_max(x, 199) == change::bounds);
  EXPECT_EQ(d.max(x), 140);
  EXPECT(d.restrict_max(x, 139) == change::fixed);
  const auto y {d.add_values({0, 3, 70, 140, 200})};
  EXPECT(d.restrict_min(y, 141) == change::fixed);
  EXPECT_EQ(d.min(y), 200);
  // Clearing below 150 crosses the empty middle word of {0, 3, 200}.
  const auto w {d.add_values({0, 3, 200})};
  EXPECT(d.restrict_min(w, 150) == change::fixed);
  EXPECT_EQ(d.size(w), 1);
  const auto z {d.add_interval(0, 300)};
  EXPECT(d.assign(z, -1) == change::failed);
  EXPECT(d.assign(z, 301) == change::failed);
  EXPECT(d.assign(z, 150) == change::fixed);
  EXPECT_EQ(d.size(z), 1);
  EXPECT_EQ(d.min(z), 150);
  EXPECT(d.assign(z, 150) == change::none);
  // Assigning a hole fails; assigning on a multi-word sparse domain skips already-empty middle words.
  const auto sp {d.add_values({0, 3, 200})};
  EXPECT(d.assign(sp, 2) == change::failed);
  EXPECT(d.assign(sp, 200) == change::fixed);
  EXPECT_EQ(d.size(sp), 1);
  EXPECT_EQ(d.min(sp), 200);
}

TEST(csp_domain_disjoint_and_trail_had_value)
{
  domain_store d;
  const auto   a {d.add_values({0, 4, 8})};
  const auto   b {d.add_values({2, 6, 10})};
  const auto   c {d.add_values({12, 14})};
  const auto   e {d.add_values({4, 10})};
  EXPECT(d.disjoint(a, c));  // intervals disjoint (a < c)
  EXPECT(d.disjoint(c, a));  // intervals disjoint (c > a)
  EXPECT(d.disjoint(a, b));  // overlapping intervals, disjoint values (|a| == |b|, lo not in a)
  EXPECT(d.disjoint(b, a));  // reversed order (b.min > a.min)
  EXPECT(!d.disjoint(a, e)); // |e| < |a|, shared value 4
  EXPECT(!d.disjoint(e, a)); // |e| < |a|, reversed order
  EXPECT(!d.disjoint(b, e)); // shared value 10 at upper end

  const auto st {d.add_state(1)};
  const auto m0 {d.mark()};
  d.set_state(st, 1U);
  (void)d.remove(b, 6);
  (void)d.remove(a, 4);
  const auto m1 {d.mark()};
  EXPECT(d.trail_had_value(m0, m1, a, 4));
  EXPECT(!d.trail_had_value(m0, m1, a, 2)); // bit 2 was never set in a's saved word
  EXPECT(!d.trail_had_value(m0, m1, c, 12));
}

TEST(csp_domain_trail)
{
  domain_store d;
  const auto   x {d.add_interval(0, 9)};
  const auto   s {d.add_state(2)};
  EXPECT_EQ(s, 0);
  EXPECT_EQ(d.state(1), 0);
  const auto m0 {d.mark()};
  d.set_state(1, 5);
  d.set_state(1, 5); // no change, no trail entry
  (void)d.remove(x, 4);
  const auto m1 {d.mark()};
  (void)d.assign(x, 7);
  d.set_state(0, 9);
  EXPECT_EQ(d.size(x), 1);
  d.undo(m1);
  EXPECT_EQ(d.size(x), 9);
  EXPECT(!d.contains(x, 4));
  EXPECT_EQ(d.state(0), 0);
  EXPECT_EQ(d.state(1), 5);
  d.undo(m0);
  EXPECT_EQ(d.size(x), 10);
  EXPECT(d.contains(x, 4));
  EXPECT_EQ(d.state(1), 0);
}

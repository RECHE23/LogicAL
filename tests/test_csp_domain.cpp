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
  EXPECT_THROWS((void)d.add_values({}), std::invalid_argument);
  EXPECT_THROWS((void)d.add_values({0, csp::value_limit + 1}), std::out_of_range);
  EXPECT_EQ(d.var_count(), 0);
}

TEST(csp_domain_wide)
{
  domain_store d;
  const auto   x {d.add_interval(0, csp::max_domain_width)};
  EXPECT_EQ(d.size(x), static_cast<std::uint32_t>(csp::max_domain_width + 1));
  EXPECT(d.contains(x, csp::max_domain_width));
  EXPECT(d.remove(x, csp::max_domain_width / 2) == change::domain);
  EXPECT(!d.contains(x, csp::max_domain_width / 2));
  EXPECT(d.restrict_min(x, csp::max_domain_width / 2) == change::bounds);
  EXPECT(d.restrict_max(x, (csp::max_domain_width / 2) + 5) == change::bounds);
  EXPECT_EQ(d.nth(x, 0), (csp::max_domain_width / 2) + 1);
  EXPECT_EQ(d.values(x), (values {(csp::max_domain_width / 2) + 1, (csp::max_domain_width / 2) + 2,
                                  (csp::max_domain_width / 2) + 3, (csp::max_domain_width / 2) + 4,
                                  (csp::max_domain_width / 2) + 5}));
  const auto assigned {d.add_interval(0, csp::max_domain_width * 2)};
  EXPECT_EQ(d.prev(assigned, csp::max_domain_width), csp::max_domain_width - 1);
  EXPECT(d.assign(assigned, csp::max_domain_width) == change::fixed);
  const auto enormous {d.add_interval(-csp::value_limit, csp::value_limit)};
  const auto width    {(static_cast<std::uint64_t>(csp::value_limit) * 2U) + 1U};
  EXPECT_EQ(d.size(enormous), width);
  EXPECT_EQ(d.nth(enormous, width - 1U), csp::value_limit);
  EXPECT(d.restrict_min(enormous, 0) == change::bounds);
  EXPECT_EQ(d.size(enormous), static_cast<std::uint64_t>(csp::value_limit) + 1U);
}

TEST(csp_domain_width_past_32_bits)
{
  // A width past a 32-bit std::size_t is a wide domain, whatever it leaves modulo 2^32: 0, 1 or a few values were taken
  // for a narrow one there, whose bitset held too few of them.
  constexpr std::int64_t past {std::int64_t {1} << 32U};
  for (const std::int64_t span : {past - 1, past, past + 9, 2 * past}) {
    domain_store d;
    const auto   x {d.add_interval(-5, span - 5)};
    EXPECT(d.wide(x));
    EXPECT_EQ(d.size(x), static_cast<std::uint64_t>(span) + 1U);
    EXPECT(d.contains(x, 1000));
    EXPECT(d.contains(x, span - 5));
    EXPECT_EQ(d.next(x, -5), -4);
    const auto y {d.add_values({0, 3, span})};
    EXPECT(d.wide(y));
    EXPECT_EQ(d.values(y), (values {0, 3, span}));
    EXPECT_EQ(d.next(y, 3), span);
  }
}

TEST(csp_domain_wide_interval_holes_and_trail)
{
  domain_store d;
  const auto   x {d.add_interval(0, csp::max_domain_width)};
  EXPECT_EQ(d.min(x), 0);
  EXPECT_EQ(d.max(x), csp::max_domain_width);
  EXPECT_EQ(d.size(x), static_cast<std::uint64_t>(csp::max_domain_width) + 1U);
  const auto m0 {d.mark()};
  EXPECT(d.remove(x, 1) == change::domain);
  EXPECT(d.remove(x, 2) == change::domain);
  EXPECT(d.remove(x, 100) == change::domain);
  EXPECT(d.remove(x, 101) == change::domain);
  EXPECT_EQ(d.next(x, 0), 3);
  EXPECT_EQ(d.next(x, 99), 102);
  EXPECT_EQ(d.prev(x, 3), 0);
  EXPECT_EQ(d.prev(x, 102), 99);
  EXPECT_EQ(d.prev(x, 1), 0);
  EXPECT_EQ(d.nth(x, 1), 3);
  EXPECT(d.remove(x, 2) == change::none);
  EXPECT(d.remove(x, csp::max_domain_width + 1) == change::none);
  const auto m1 {d.mark()};
  EXPECT(d.trail_had_value(m0, m1, x, 2));
  EXPECT(!d.trail_had_value(m0, m1, x, csp::max_domain_width));
  EXPECT(d.restrict_min(x, 1) == change::bounds);
  EXPECT(d.restrict_max(x, 3) == change::fixed);
  EXPECT(d.assign(x, 3) == change::none);
  EXPECT_EQ(d.values(x), (values {3}));
  d.undo(m1);
  EXPECT_EQ(d.min(x), 0);
  EXPECT(!d.contains(x, 1));
  d.undo(m0);
  EXPECT(d.contains(x, 1));
  EXPECT(d.remove(x, 0) == change::bounds);
  EXPECT(d.remove(x, csp::max_domain_width - 2) == change::domain);
  EXPECT(d.remove(x, csp::max_domain_width - 1) == change::domain);
  EXPECT(d.remove(x, csp::max_domain_width) == change::bounds);
  const auto y {d.add_interval(0, csp::max_domain_width)};
  EXPECT(d.restrict_max(y, 1) == change::bounds);
  EXPECT(d.remove(y, 0) == change::fixed);
  const auto w {d.add_interval(0, csp::max_domain_width)};
  EXPECT(d.remove(w, 10) == change::domain);
  EXPECT(d.assign(w, 10) == change::failed);
}

TEST(csp_domain_wide_explicit_values)
{
  domain_store d;
  const auto   x {d.add_values({0, csp::max_domain_width * 4})}; // wide sparse -> explicit values
  EXPECT_EQ(d.size(x), 2);
  EXPECT_EQ(d.nth(x, 1), csp::max_domain_width * 4);
  EXPECT_EQ(d.next(x, 0), csp::max_domain_width * 4);
  EXPECT_EQ(d.prev(x, csp::max_domain_width * 4), 0);
  EXPECT(d.remove(x, csp::max_domain_width * 4) == change::fixed);
  EXPECT_EQ(d.min(x), 0);
  EXPECT_EQ(d.max(x), 0);
  EXPECT(d.remove(x, 0) == change::failed);
  EXPECT(d.assign(x, 0) == change::none);
  const auto y     {d.add_values({-csp::max_domain_width * 4, 0, csp::max_domain_width * 4})};
  const auto other {d.add_values({0, csp::max_domain_width * 4})};
  const auto bit   {d.add_interval(0, 3)};
  const auto m     {d.mark()};
  EXPECT(d.remove(bit, 1) == change::domain);
  EXPECT(d.remove(y, 0) == change::domain);
  EXPECT(d.remove(other, 0) == change::fixed);
  EXPECT(d.trail_had_value(m, d.mark(), y, 0));
  EXPECT(!d.trail_had_value(m, d.mark(), y, 1));
  EXPECT(!d.trail_had_value(m, d.mark(), y, -csp::max_domain_width * 8));
  EXPECT(!d.trail_had_value(m, d.mark(), y, csp::max_domain_width * 8));
  EXPECT(!d.trail_had_value(m, d.mark(), y, csp::max_domain_width * 4));
  d.undo(m);
  EXPECT(d.restrict_min(y, 0) == change::bounds);
  EXPECT_EQ(d.values(y), (values {0, csp::max_domain_width * 4}));
  EXPECT(d.restrict_max(y, 0) == change::fixed);
  EXPECT_EQ(d.values(y), (values {0}));
  const auto z {d.add_values({-csp::max_domain_width * 4, 0, csp::max_domain_width * 4})};
  EXPECT(d.assign(z, csp::max_domain_width * 4) == change::fixed);
  EXPECT_EQ(d.values(z), (values {csp::max_domain_width * 4}));
  EXPECT(d.assign(z, 0) == change::failed);
  EXPECT(d.disjoint(x, z));
  const auto q {d.add_values({-csp::max_domain_width * 4, 0, csp::max_domain_width * 4})};
  EXPECT(d.remove(q, -csp::max_domain_width * 4) == change::bounds);
  EXPECT_EQ(d.prev(q, 1), 0);
  EXPECT(d.restrict_min(q, csp::max_domain_width * 4) == change::fixed);
}

TEST(csp_domain_wide_light_snapshots)
{
  // Removals and bound moves record no copy of the holes or values; the trail still tells what each removed and
  // undo still restores it.
  domain_store d;
  const auto   x  {d.add_interval(0, csp::max_domain_width)};
  const auto   m0 {d.mark()};
  EXPECT(d.remove(x, 2) == change::domain);
  EXPECT(d.remove(x, 3) == change::domain);
  const auto m1 {d.mark()};
  EXPECT(d.restrict_min(x, 5) == change::bounds);
  EXPECT(d.restrict_max(x, 9) == change::bounds);
  const auto m2 {d.mark()};
  EXPECT(d.trail_had_value(m1, m2, x, 4));   // cut by the bound
  EXPECT(!d.trail_had_value(m1, m2, x, 2));  // a hole already
  EXPECT(!d.trail_had_value(m1, m2, x, 7));  // kept
  EXPECT(d.trail_had_value(m1, m2, x, 10));  // cut above
  EXPECT(d.assign(x, 6) == change::fixed);
  d.undo(m1);
  EXPECT_EQ(d.min(x), 0);
  EXPECT(!d.contains(x, 3));
  EXPECT(d.contains(x, 4));
  d.undo(m0);
  EXPECT(d.contains(x, 2));
  EXPECT(d.contains(x, 3));
  EXPECT_EQ(d.size(x), static_cast<std::uint64_t>(csp::max_domain_width) + 1U);
  const auto y  {d.add_values({0, 7, csp::max_domain_width * 4})};
  const auto m3 {d.mark()};
  EXPECT(d.remove(y, 7) == change::domain);
  EXPECT(d.remove(y, 0) == change::fixed);
  d.undo(m3);
  EXPECT_EQ(d.values(y), (values {0, 7, csp::max_domain_width * 4}));
}

TEST(csp_domain_wide_restrict_to_values)
{
  constexpr std::int64_t far {csp::max_domain_width * 4};
  domain_store           d;
  const auto             x   {d.add_interval(0, csp::max_domain_width)};
  EXPECT(d.wide(x));
  EXPECT(!d.wide(d.add_interval(0, 3)));
  const auto m {d.mark()};
  EXPECT(d.restrict_to_values(x, {-1, 5, 7, csp::max_domain_width + 1}) == change::bounds);
  EXPECT_EQ(d.values(x), (values {5, 7}));
  EXPECT(d.trail_had_value(m, d.mark(), x, 6));
  EXPECT(!d.trail_had_value(m, d.mark(), x, -1));                        // below the bounds before
  EXPECT(!d.trail_had_value(m, d.mark(), x, csp::max_domain_width + 1)); // above them
  EXPECT(!d.trail_had_value(m, d.mark(), x, 7));
  EXPECT(d.restrict_to_values(x, {5, 7}) == change::none);
  EXPECT(d.restrict_to_values(x, {6}) == change::failed);
  EXPECT(d.restrict_to_values(x, {7}) == change::fixed);
  d.undo(m);
  EXPECT_EQ(d.size(x), static_cast<std::uint64_t>(csp::max_domain_width) + 1U);
  EXPECT(d.contains(x, 6));
  // A bound move of an interval: a value beyond the old bounds was never removed by it. Undoing a removal at either
  // bound leaves the holes alone.
  const auto i  {d.add_interval(0, csp::max_domain_width)};
  const auto mi {d.mark()};
  EXPECT(d.restrict_max(i, 10) == change::bounds);
  EXPECT(d.trail_had_value(mi, d.mark(), i, 11));
  EXPECT(!d.trail_had_value(mi, d.mark(), i, csp::max_domain_width + 1));
  EXPECT(d.remove(i, 0) == change::bounds);
  EXPECT(d.remove(i, 10) == change::bounds);
  d.undo(mi);
  EXPECT(d.contains(i, 0));
  EXPECT(d.contains(i, 10));
  EXPECT_EQ(d.size(i), static_cast<std::uint64_t>(csp::max_domain_width) + 1U);
  const auto y {d.add_values({0, 3, far})};
  const auto z {d.add_values({0, 3, far})};
  EXPECT(d.restrict_to_values(z, {0, 3}) == change::bounds); // the maximum alone moves
  EXPECT(d.restrict_to_values(y, {0, far}) == change::domain);
  EXPECT_EQ(d.values(y), (values {0, far}));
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
  EXPECT(!d.trail_had_value(m0, m1, a, -1));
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

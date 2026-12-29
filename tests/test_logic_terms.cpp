// The term layer of logical::logic: the symbol table, the term store (construction, access, equality, renaming,
// relocation, printing), bindings, unification with and without the occurs check, matching, variants and
// substitutions, at run time and in constant expressions.
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <logical/logic/logic.hpp>
#include <sciforge/test/framework.hpp>

using logical::logic::apply;
using logical::logic::bindings;
using logical::logic::match;
using logical::logic::no_id;
using logical::logic::parse_term;
using logical::logic::resolve;
using logical::logic::substitution;
using logical::logic::subsumes;
using logical::logic::symbol_table;
using logical::logic::term_id;
using logical::logic::term_kind;
using logical::logic::term_store;
using logical::logic::unify;
using logical::logic::variant;

namespace {
  // Reads `text` into `s` and returns the term.
  constexpr term_id read(term_store&      s,
                         std::string_view text)
  {
    return parse_term(s, text).term;
  }

  // The most general unifier of f(X, g(Y)) and f(a, g(b)), applied to the first, printed.
  constexpr bool unifies_f_g()
  {
    term_store                        s;
    const term_id                     a   {read(s, "f(X, g(Y))")};
    const term_id                     b   {read(s, "f(a, g(b))")};
    const std::optional<substitution> mgu {unify(s, a, b)};
    return mgu.has_value() && mgu->size() == 2 && s.to_string(apply(s, *mgu, a)) == "f(a,g(b))"
           && s.to_string(apply(s, *mgu, b)) == "f(a,g(b))";
  }

  // The unifier of two terms sharing variables in a chain: idempotent, every value free of bound variables.
  constexpr bool chained_unifier_is_idempotent()
  {
    term_store                        s;
    const term_id                     a   {read(s, "p(X, Y, Z, W)")};
    const term_id                     b   {read(s, "p(Y, Z, W, h(V))")};
    const std::optional<substitution> mgu {unify(s, a, b)};
    if (!mgu) {
      return false;
    }
    for (const auto& [v, value] : mgu->pairs) {
      for (const term_id w : s.variables(value)) {
        if (mgu->lookup(w) != no_id) {
          return false;
        }
      }
    }
    return s.to_string(apply(s, *mgu, a)) == s.to_string(apply(s, *mgu, b));
  }

  static_assert(unifies_f_g());
  static_assert(chained_unifier_is_idempotent());
} // namespace

TEST(logic_symbol_table_interns_densely)
{
  symbol_table t;
  EXPECT(!t.find("a").has_value());
  EXPECT_EQ(t.intern("a"), 0U);
  EXPECT_EQ(t.intern("b"), 1U);
  EXPECT_EQ(t.intern("a"), 0U);
  EXPECT_EQ(t.intern(""), 2U);
  EXPECT_EQ(t.find("b").value(), 1U);
  EXPECT(!t.find("c").has_value());
  EXPECT_EQ(t.name(1), std::string {"b"});
  EXPECT_EQ(t.size(), 3U);
  EXPECT_THROWS((void)t.name(3), std::out_of_range);
  // Enough names to grow the table several times, each still found.
  for (int k {0}; k < 1000; ++k) {
    (void)t.intern("n" + std::to_string(k));
  }
  for (int k {0}; k < 1000; ++k) {
    EXPECT_EQ(t.name(*t.find("n" + std::to_string(k))), "n" + std::to_string(k));
  }
}

TEST(logic_store_builds_and_reads_terms)
{
  term_store    s;
  const term_id a      {s.atom("a")};
  const term_id n      {s.integer(-42)};
  const term_id x      {s.variable("X")};
  const term_id u      {s.variable()};
  const term_id args[] {a, n, x};
  const term_id f      {s.compound("f", args)};
  EXPECT(s.is_atom(a) && s.is_integer(n) && s.is_variable(x) && s.is_compound(f));
  EXPECT(s.kind(f) == term_kind::compound);
  EXPECT_EQ(s.name(a), std::string_view {"a"});
  EXPECT_EQ(s.name(f), std::string_view {"f"});
  EXPECT_EQ(s.name(x), std::string_view {"X"});
  EXPECT(s.name(u).empty());
  EXPECT_EQ(s.symbol(u), no_id);
  EXPECT_EQ(s.arity(f), 3U);
  EXPECT_EQ(s.arity(a), 0U);
  EXPECT_EQ(s.arg(f, 1), n);
  EXPECT_EQ(s.value(n), -42);
  EXPECT_EQ(s.args(f).size(), 3U);
  EXPECT(s.args(a).empty());
  const term_id b {s.atom(s.symbols().intern("b"))};
  EXPECT_EQ(b, s.size() - 1);
  EXPECT_THROWS((void)s.symbol(n), std::invalid_argument);
  EXPECT_THROWS((void)s.name(n), std::invalid_argument);
  EXPECT_THROWS((void)s.arg(a, 0), std::invalid_argument);
  EXPECT_THROWS((void)s.arg(f, 3), std::out_of_range);
  EXPECT_THROWS((void)s.value(a), std::invalid_argument);
  EXPECT_THROWS((void)s.kind(9999), std::out_of_range);
  EXPECT_THROWS((void)s.atom(logical::logic::symbol_id {9999}), std::out_of_range);
  EXPECT_THROWS((void)s.compound("g", std::span<const term_id> {}), std::invalid_argument);
  const term_id bad[] {a, 9999};
  EXPECT_THROWS((void)s.compound("g", bad), std::out_of_range);
  EXPECT_THROWS((void)s.list(std::span<const term_id> {}, 9999), std::out_of_range);
  EXPECT_EQ(s.to_string(u), "_G" + std::to_string(u));
}

TEST(logic_store_prints_canonically)
{
  term_store s;
  EXPECT_EQ(s.to_string(read(s, "f(X, [a, b | T], 'hello world', -3, [], '[]', {}, !, ;)")),
            std::string {"f(X,[a,b|T],'hello world',-3,[],[],{},!,;)"});
  EXPECT_EQ(s.to_string(read(s, "1 + 2 * 3 - -4")), std::string {"-(+(1,*(2,3)),-4)"});
  EXPECT_EQ(s.to_string(read(s, "'it''s' + 'a\\\\b' + 'A' + '' + 'x\\ny\\tz' + 'q\"'")),
            std::string {"+(+(+(+(+('it\\'s','a\\\\b'),'A'),''),'x\\ny\\tz'),'q\"')"});
  EXPECT_EQ(s.to_string(read(s, "[a]")), std::string {"[a]"});
  EXPECT_EQ(s.to_string(read(s, "'.'(a, b)")), std::string {"[a|b]"});
  EXPECT_EQ(s.to_string(read(s, "'.'(a)")), std::string {".(a)"});
  EXPECT_EQ(s.to_string(read(s, "f(a1_B, aB, a-b, 'Ab', '1a', 'a b', 'a-b')")),
            std::string {"f(a1_B,aB,-(a,b),'Ab','1a','a b','a-b')"});
  EXPECT_EQ(s.to_string(s.integer(std::numeric_limits<std::int64_t>::min())),
            std::string {"-9223372036854775808"});
  EXPECT_THROWS((void)s.to_string(term_id {99999}), std::out_of_range);
}

TEST(logic_store_list_and_equality)
{
  term_store    s;
  const term_id e[] {s.atom("a"), s.integer(1)};
  const term_id l   {s.list(e)};
  EXPECT_EQ(s.to_string(l), std::string {"[a,1]"});
  const term_id t   {s.variable("T")};
  EXPECT_EQ(s.to_string(s.list(e, t)), std::string {"[a,1|T]"});
  EXPECT_EQ(s.to_string(s.list(std::span<const term_id> {})), std::string {"[]"});
  EXPECT(s.equal(l, read(s, "[a, 1]")));
  EXPECT(!s.equal(l, read(s, "[a, 2]")));
  EXPECT(!s.equal(l, read(s, "[a]")));
  EXPECT(!s.equal(read(s, "f(a)"), read(s, "g(a)")));
  EXPECT(!s.equal(read(s, "f(a)"), read(s, "f(a, a)")));
  EXPECT(!s.equal(read(s, "1"), read(s, "a")));
  const term_id x {s.variable("X")};
  EXPECT(s.equal(x, x));
  EXPECT(!s.equal(x, s.variable("X")));
  EXPECT_THROWS((void)s.equal(x, 99999), std::out_of_range);
}

TEST(logic_store_variables_rename_relocate_truncate)
{
  term_store                 s;
  const term_id              t    {read(s, "f(X, g(Y, X), _, Z, [X|W])")};
  const std::vector<term_id> vars {s.variables(t)};
  EXPECT_EQ(vars.size(), 5U);
  EXPECT_EQ(s.name(vars[0]), std::string_view {"X"});
  EXPECT_EQ(s.name(vars[1]), std::string_view {"Y"});
  EXPECT(s.name(vars[2]).empty());
  EXPECT(!s.is_ground(t));
  EXPECT(s.is_ground(read(s, "f(a, [1, 2])")));

  const term_store::mark before {s.top()};
  const term_id          copy   {s.rename(t)};
  const term_store::mark after  {s.top()};
  EXPECT(variant(s, t, copy));
  EXPECT(!s.equal(t, copy));
  EXPECT_EQ(s.to_string(copy).substr(0, 4), std::string {"f(X,"});
  for (const term_id v : s.variables(copy)) {
    for (const term_id w : vars) {
      EXPECT(v != w);
    }
  }
  // A relocated copy of the block is again a variant with fresh variables.
  const term_id offset {s.relocate(before, after)};
  const term_id moved  {copy + offset};
  EXPECT(variant(s, moved, t));
  EXPECT(!s.equal(moved, copy));
  EXPECT_THROWS((void)s.relocate(after, before), std::out_of_range);
  EXPECT_THROWS((void)s.relocate(before, term_store::mark {s.size() + 1, 0}), std::out_of_range);
  // Truncation drops the copy.
  s.truncate(after);
  EXPECT_EQ(s.size(), after.cells);
  EXPECT(s.top() == after);
  EXPECT_THROWS(s.truncate(term_store::mark {s.size() + 1, 0}), std::out_of_range);
  EXPECT_THROWS((void)s.rename(99999), std::out_of_range);
  // Renaming an atomic term copies one cell.
  const term_id a {s.atom("a")};
  EXPECT(s.equal(s.rename(a), a) && s.rename(a) != a);
}

TEST(logic_bindings_trail_and_undo)
{
  term_store    s;
  bindings      b;
  const term_id x {s.variable("X")};
  const term_id y {s.variable("Y")};
  const term_id a {s.atom("a")};
  EXPECT_EQ(b.deref(x), x);
  EXPECT_EQ(b.value(x), no_id);
  b.bind(x, y);
  b.bind(y, a);
  EXPECT_EQ(b.deref(x), a);
  EXPECT_EQ(b.value(x), y);
  EXPECT_EQ(b.trail_size(), 2U);
  EXPECT_EQ(b.trail().front(), x);
  EXPECT_THROWS(b.bind(x, a), std::invalid_argument);
  EXPECT_EQ(s.to_string(read(s, "f(X)"), b), std::string {"f(X)"}); // a different X: its own variable
  const term_id args[] {x, y};
  EXPECT_EQ(s.to_string(s.compound("f", args), b), std::string {"f(a,a)"});
  b.undo(1);
  EXPECT_EQ(b.deref(x), y);
  EXPECT_THROWS(b.undo(5), std::out_of_range);
  b.undo(0);
  EXPECT_EQ(b.deref(x), x);
  EXPECT_THROWS((void)s.to_string(9999, b), std::out_of_range);
}

TEST(logic_unify_most_general_unifier)
{
  EXPECT(unifies_f_g());
  EXPECT(chained_unifier_is_idempotent());
  term_store s;
  // Clashes: functor, arity, integers, atom against integer.
  EXPECT(!unify(s, read(s, "f(a)"), read(s, "g(a)")).has_value());
  EXPECT(!unify(s, read(s, "f(a)"), read(s, "f(a, b)")).has_value());
  EXPECT(!unify(s, read(s, "1"), read(s, "2")).has_value());
  EXPECT(unify(s, read(s, "1"), read(s, "1")).has_value());
  EXPECT(!unify(s, read(s, "a"), read(s, "1")).has_value());
  EXPECT(!unify(s, read(s, "f(X, X)"), read(s, "f(a, b)")).has_value());
  // Variables against variables: one bound to the other, the unifier a renaming.
  const term_id p {read(s, "p(X, Y)")};
  const term_id q {read(s, "p(Y, X)")};
  const auto    r {unify(s, p, q)};
  EXPECT(r.has_value() && r->size() == 2);
  // The same term: the empty unifier.
  const auto same {unify(s, p, p)};
  EXPECT(same.has_value() && same->empty());
  EXPECT_EQ(same->lookup(0), no_id);
  // The occurs check.
  const term_id x  {read(s, "X")};
  const term_id fx {s.compound("f", std::span<const term_id> {&x, 1})};
  EXPECT(!unify(s, x, fx).has_value());
  EXPECT(!unify(s, fx, x).has_value());
  EXPECT_THROWS((void)unify(s, x, fx, false), std::invalid_argument); // cyclic: no substitution
  const term_id y  {read(s, "Y")};
  const auto    xy {unify(s, x, y, false)};
  EXPECT(xy.has_value() && xy->size() == 1);
  EXPECT_THROWS((void)unify(s, x, 99999), std::out_of_range);
  EXPECT_THROWS((void)unify(s, 99999, x), std::out_of_range);
}

TEST(logic_unify_under_bindings)
{
  term_store    s;
  bindings      b;
  const term_id x  {read(s, "X")};
  const term_id fx {s.compound("f", std::span<const term_id> {&x, 1})};
  const term_id a  {read(s, "g(Y, b)")};
  const term_id c  {read(s, "g(a, Z)")};
  EXPECT(unify(s, b, a, c));
  EXPECT_EQ(b.trail_size(), 2U);
  EXPECT_EQ(s.to_string(a, b), std::string {"g(a,b)"});
  EXPECT(!unify(s, b, read(s, "g(Y, Y)"), read(s, "g(a, c)")));
  EXPECT_EQ(b.trail_size(), 2U); // a failed unification leaves no binding
  // Without the occurs check a cyclic term is built; printing closes the cycle with "...".
  EXPECT(unify(s, b, x, fx, false));
  EXPECT_EQ(s.to_string(x, b), std::string {"f(...)"});
  const term_id l       {read(s, "L")};
  const term_id items[] {s.atom("a")};
  EXPECT(unify(s, b, l, s.list(items, l), false));
  EXPECT_EQ(s.to_string(l, b), std::string {"[a|...]"});
  EXPECT_THROWS((void)resolve(s, b, x), std::invalid_argument);
  // Two cyclic terms: Robinson's algorithm does not end, and the work cap stops it.
  const term_id y  {read(s, "Y")};
  const term_id fy {s.compound("f", std::span<const term_id> {&y, 1})};
  EXPECT(unify(s, b, y, fy, false));
  EXPECT_THROWS((void)unify(s, b, x, y, false), std::length_error);
}

TEST(logic_resolve_apply_match_variant)
{
  term_store    s;
  bindings      b;
  const term_id t {read(s, "f(X, g(Y), h)")};
  EXPECT_EQ(resolve(s, b, t), t); // nothing bound: shared
  const auto vars {s.variables(t)};
  b.bind(vars[1], s.atom("b"));
  const term_id r {resolve(s, b, t)};
  EXPECT(r != t);
  EXPECT_EQ(s.to_string(r), std::string {"f(X,g(b),h)"});
  EXPECT_THROWS((void)resolve(s, b, 99999), std::out_of_range);

  // apply is simultaneous: X -> Y, Y -> a maps f(X, Y) to f(Y, a).
  substitution  sigma;
  const term_id fxy {read(s, "f(X, Y)")};
  const auto    xy  {s.variables(fxy)};
  sigma.pairs = {{xy[0], xy[1]}, {xy[1], s.atom("a")}};
  EXPECT_EQ(s.to_string(apply(s, sigma, fxy)), std::string {"f(Y,a)"});
  const term_id c  {s.atom("c")};
  EXPECT_EQ(apply(s, sigma, c), c);
  const term_id gz {read(s, "g(Z, 1)")};
  EXPECT_EQ(apply(s, sigma, gz), gz); // unchanged: shared
  EXPECT_THROWS((void)apply(s, sigma, 99999), std::out_of_range);
  substitution bad;
  bad.pairs = {{xy[0], 99999}};
  EXPECT_THROWS((void)apply(s, bad, fxy), std::out_of_range);

  // One-way matching.
  const term_id pattern {read(s, "f(X, g(X), Y)")};
  const auto    m       {match(s, pattern, read(s, "f(a, g(a), Z)"))};
  EXPECT(m.has_value() && m->size() == 2);
  EXPECT(!match(s, pattern, read(s, "f(a, g(b), c)")).has_value());
  EXPECT(!match(s, read(s, "f(a)"), read(s, "f(X)")).has_value()); // the target's variables are fixed
  EXPECT(!match(s, read(s, "f(1)"), read(s, "f(2)")).has_value());
  EXPECT(match(s, read(s, "f(1)"), read(s, "f(1)")).has_value());
  EXPECT(!match(s, read(s, "f(a)"), read(s, "g(a)")).has_value());
  EXPECT(subsumes(s, read(s, "p(X, Y)"), read(s, "p(a, f(b))")));
  EXPECT(!subsumes(s, read(s, "p(X, X)"), read(s, "p(a, b)")));
  EXPECT_THROWS((void)match(s, pattern, 99999), std::out_of_range);
  EXPECT_THROWS((void)match(s, 99999, pattern), std::out_of_range);

  // Variants.
  EXPECT(variant(s, read(s, "f(X, Y, X)"), read(s, "f(A, B, A)")));
  EXPECT(!variant(s, read(s, "f(X, Y, X)"), read(s, "f(A, B, B)")));
  EXPECT(!variant(s, read(s, "f(X, X)"), read(s, "f(A, B)")));
  EXPECT(!variant(s, read(s, "f(X, Y)"), read(s, "f(A, A)")));
  EXPECT(!variant(s, read(s, "f(X)"), read(s, "f(a)")));
  EXPECT(!variant(s, read(s, "f(1)"), read(s, "f(2)")));
  EXPECT(variant(s, read(s, "f(1)"), read(s, "f(1)")));
  EXPECT(!variant(s, read(s, "f(a)"), read(s, "f(b)")));
  EXPECT_THROWS((void)variant(s, pattern, 99999), std::out_of_range);
  EXPECT_THROWS((void)variant(s, 99999, pattern), std::out_of_range);
}

TEST(logic_substitution_lookup)
{
  substitution sigma;
  sigma.pairs = {{2, 20}, {5, 50}, {9, 90}};
  EXPECT_EQ(sigma.lookup(2), 20U);
  EXPECT_EQ(sigma.lookup(5), 50U);
  EXPECT_EQ(sigma.lookup(9), 90U);
  EXPECT_EQ(sigma.lookup(1), no_id);
  EXPECT_EQ(sigma.lookup(6), no_id);
  EXPECT_EQ(sigma.lookup(10), no_id);
}

TEST(logic_deep_terms_stay_iterative)
{
  // A list of 200000 elements: printing, equality, renaming and unification use explicit stacks.
  term_store           s;
  std::vector<term_id> items;
  for (int k {0}; k < 200000; ++k) {
    items.push_back(s.integer(k % 7));
  }
  const term_id l {s.list(items)};
  const term_id m {s.rename(l)};
  EXPECT(s.equal(l, m) && l != m);
  EXPECT(s.equal(l, s.list(items)));
  EXPECT(unify(s, l, m).has_value());
  EXPECT_EQ(s.to_string(l).size(), 400001U);
}

TEST(logic_store_edges)
{
  term_store s;
  EXPECT_EQ(static_cast<const term_store&>(s).symbols().size(), 2U); // '.' and '[]'
  const term_id          a  {s.atom("a")};
  const term_store::mark m1 {s.top()};
  const term_id          f  {s.compound("f", std::span<const term_id> {&a, 1})};
  const term_store::mark m2 {s.top()};
  // A block whose argument names a cell before it keeps that reference.
  const term_id moved       {f + s.relocate(m1, m2)};
  EXPECT_EQ(s.arg(moved, 0), a);
  EXPECT_THROWS((void)s.relocate(term_store::mark {0, 1}, term_store::mark {0, 0}), std::out_of_range);
  EXPECT_THROWS((void)s.relocate(term_store::mark {0, 0}, term_store::mark {0, s.top().args + 1}), std::out_of_range);
  EXPECT_THROWS(s.truncate(term_store::mark {s.size(), s.top().args + 1}), std::out_of_range);
  EXPECT_THROWS((void)s.relocate(term_store::mark {0, 0}, term_store::mark {s.size() + 1, 0}), std::out_of_range);
  // A list whose tail is another compound term.
  EXPECT_EQ(s.to_string(read(s, "[a | f(x)]")), std::string {"[a|f(x)]"});
  EXPECT_EQ(s.to_string(read(s, "[a | '.'(x)]")), std::string {"[a|.(x)]"});
  EXPECT_EQ(s.to_string(read(s, "[a | '.'(x, y, z)]")), std::string {"[a|.(x,y,z)]"});
}

TEST(logic_unify_and_match_edges)
{
  term_store    s;
  bindings      b;
  const term_id older {s.variable("A")};
  const term_id newer {s.variable("B")};
  EXPECT(unify(s, b, newer, older));
  EXPECT_EQ(b.value(newer), older); // the younger variable is bound to the older
  // Matching where a later pattern variable has a smaller id than one already bound.
  const term_id x              {s.variable("X")};
  const term_id y              {s.variable("Y")};
  const term_id pattern_args[] {y, x};
  const term_id pattern        {s.compound("f", pattern_args)};
  const auto    m              {match(s, pattern, read(s, "f(a, b)"))};
  EXPECT(m.has_value() && m->size() == 2 && m->lookup(x) != no_id);
  EXPECT(!match(s, read(s, "f(a)"), read(s, "f(a, b)")).has_value());
  EXPECT(!variant(s, read(s, "f(a)"), read(s, "f(a, b)")));
  EXPECT(variant(s, read(s, "a"), read(s, "a")));
  // Printing a bound variable chain inside a list, and an unnamed variable under bindings.
  const term_id l    {read(s, "[A, B | T]")};
  const auto    vars {s.variables(l)};
  b.bind(vars[2], read(s, "[c]"));
  b.bind(vars[0], s.variable());
  EXPECT_EQ(s.to_string(l, b).substr(0, 3), std::string {"[_G"});
  EXPECT_EQ(s.to_string(l, b).substr(s.to_string(l, b).size() - 5), std::string {",B,c]"});
  // Canonical variable naming via detail::write_term (used by the fuzz driver).
  std::vector<term_id> naming;
  EXPECT_EQ(logical::logic::detail::write_term(s, read(s, "p(A, B, A)"), nullptr, &naming), std::string {"p(_0,_1,_0)"});
  // Occurs check against a cyclic term exhausts the work cap and throws std::length_error.
  const term_id cyc_x  {s.variable("CX")};
  const term_id cyc_fx {s.compound("f", std::span<const term_id> {&cyc_x, 1})};
  EXPECT(unify(s, b, cyc_x, cyc_fx, false));
  const term_id cyc_y  {s.variable("CY")};
  EXPECT_THROWS((void)unify(s, b, cyc_y, cyc_x, true), std::length_error);
}

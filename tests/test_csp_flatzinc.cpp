// logical::csp's FlatZinc 1.6 front-end: compile-time parsing and solving, every declaration and supported constraint
// family, output formatting, deep iterative annotation skipping, and every error path.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;

  // Compile-time FlatZinc parsing, solving, and solution formatting.
  constexpr bool compile_time_queens()
  {
    constexpr std::string_view fzn_sat {R"(
      predicate logical_all_different_int(array [int] of var int: x);
      int: n = 4;
      var 1..4: q1;
      var 1..4: q2;
      var 1..4: q3;
      var 1..4: q4;
      var 2..5: d1;
      var 3..6: d2;
      var 4..7: d3;
      var 5..8: d4;
      var 0..3: u1;
      var -1..2: u2;
      var -2..1: u3;
      var -3..0: u4;
      array [1..4] of var int: q :: output_array([1..4]) = [q1, q2, q3, q4];
      constraint logical_all_different_int(q);
      constraint logical_all_different_int([d1, d2, d3, d4]);
      constraint logical_all_different_int([u1, u2, u3, u4]);
      constraint int_plus(q1, 1, d1);
      constraint int_plus(q2, 2, d2);
      constraint int_plus(q3, 3, d3);
      constraint int_plus(q4, 4, d4);
      constraint int_plus(u1, 1, q1);
      constraint int_plus(u2, 2, q2);
      constraint int_plus(u3, 3, q3);
      constraint int_plus(u4, 4, q4);
      solve :: int_search(q, first_fail, indomain_min, complete) satisfy;
    )"};
    const csp::fzn_problem     p       {csp::parse_flatzinc(fzn_sat)};
    const csp::enumeration     e       {csp::solve_all(p.model)};
    if (!e.exhausted || e.solutions.size() != 2U) {
      return false;
    }
    const std::string formatted {csp::format_flatzinc_solution(p, e.solutions[0])};
    return formatted == "q = array1d(1..4, [2, 4, 1, 3]);\n";
  }

  constexpr bool compile_time_opt()
  {
    constexpr std::string_view fzn_opt {R"(
      var 1..5: x :: output_var;
      var 1..5: y :: output_var;
      var 2..20: obj :: output_var;
      constraint int_lin_le([1, 2], [x, y], 10);
      constraint int_lin_eq([2, 3, -1], [x, y, obj], 0);
      solve maximize obj;
    )"};
    const csp::fzn_problem     p_opt   {csp::parse_flatzinc(fzn_opt)};
    const csp::result          r_opt   {csp::solve(p_opt.model)};
    return r_opt.status == csp::status::optimal && r_opt.objective == 17;
  }

  static_assert(compile_time_queens());
  static_assert(compile_time_opt());

  void expect_parse_error(std::string_view text,
                          std::string_view needle)
  {
    bool caught {false};
    try {
      (void)csp::parse_flatzinc(text);
    } catch (const csp::parse_error& err) {
      caught = true;
      EXPECT(err.line() >= 1U);
      EXPECT(err.column() >= 1U);
      EXPECT(std::string_view {err.what()}.find(needle) != std::string_view::npos);
    }
    EXPECT(caught);
  }
} // namespace

TEST(csp_flatzinc_compile_time_also_runtime)
{
  EXPECT(compile_time_queens());
  EXPECT(compile_time_opt());
}

TEST(csp_flatzinc_declarations_and_formatting)
{
  const std::string_view fzn {R"(
    % Comments, whitespace, CR/LF, predicates, parameters, sets, aliases, and output annotations.
    predicate ignored_pred(array [int] of var int: xs, set of int: s) :: ann("hi \"there\" \\", 1.5, 1e2, 1E-2, 1e+2, -2.5);
    int: C1 = 3;
    int: c2 = C1;
    bool: bt = true;
    bool: bf = false;
    bool: bt2 = bt;
    set of int: s_range = 1..3;
    set of int: s_empty_range = 5..2;
    set of int: s_lit = {5, 1, 2, 2, 7, 3};
    set of int: s_empty = {};
    set of int: s_alias = s_lit;
    array [1..3] of int: pa = [C1, -4, 0];
    array [1..0] of int: pa_empty = [];
    array [1..2] of bool: pb = [bt, bf];
    array [0..1] of set of int: ps = [s_range, {8, 10}];
    array [1..0] of set of int: ps_empty = [];
    int: c_from_arr = pa[2];
    bool: b_from_arr = pb[2];
    set of int: s_from_arr = ps[0];

    var -5..5: x :: is_defined_var :: output_var :: custom_ann(a(b(c)));
    var {1, 3, 5}: y :: output_var;
    var bool: b :: output_var;
    var int: x_alias :: output_var = x;
    var -10..10: x_wider = x;
    var 0..2: x_narrower = x;
    var -5..3: x_narrower_hi = x;
    var 1..5: c_var :: output_var = 4;
    var bool: b_const :: output_var = pb[1];
    var int: arr_elem_int = pa[1];
    var bool: b_alias = b;
    var bool: b_from_par = bf;
    array [1..3] of var int: va :: var_is_introduced :: output_array([1..3]) = [x, c_var, arr_elem_int];
    array [1..2] of var 1..5: va_dom = [y, 3];
    array [1..2] of var {1, 3, 5}: va_set = [y, 1];
    array [1..0] of var int: va_empty :: output_array([{}]) = [];
    array [1..0] of var int: va_empty2 :: output_array([]) = [];
    array [1..2] of var bool: vb :: output_array([0..1]) = [b, false];
    array [1..4] of var int: mat :: output_array([1..2, 0..1]) = [x, y, 0, -1];
    var int: from_va = va[1];
    var bool: from_vb = vb[1];

    constraint int_eq(from_va, 2);
    constraint int_eq(y, 3);
    constraint bool_eq(from_vb, true);
    constraint int_eq(c_from_arr, -4);
    constraint bool_eq(b_from_arr, false);
    constraint set_in(x, s_from_arr);
    constraint set_in(y, s_alias);
    constraint set_in(C1, ps[0]);
    constraint int_lin_eq(pa_empty, va_empty, 0);
    constraint bool_eq(b_alias, b_alias);
    solve :: seq_search([int_search(va, first_fail, indomain_min)]) satisfy;
  )"};
  const csp::fzn_problem p   {csp::parse_flatzinc(fzn)};
  const csp::result      r   {csp::solve(p.model)};
  EXPECT(r.status == csp::status::satisfiable);
  const std::string out      {csp::format_flatzinc_solution(p, r.values)};
  EXPECT(out.find("x = 2;\n") != std::string::npos);
  EXPECT(out.find("y = 3;\n") != std::string::npos);
  EXPECT(out.find("b = true;\n") != std::string::npos);
  EXPECT(out.find("x_alias = 2;\n") != std::string::npos);
  EXPECT(out.find("c_var = 4;\n") != std::string::npos);
  EXPECT(out.find("b_const = true;\n") != std::string::npos);
  EXPECT(out.find("va = array1d(1..3, [2, 4, 3]);\n") != std::string::npos);
  EXPECT(out.find("va_empty = array1d(1..0, []);\n") != std::string::npos);
  EXPECT(out.find("va_empty2 = [];\n") != std::string::npos);
  EXPECT(out.find("vb = array1d(0..1, [true, false]);\n") != std::string::npos);
  EXPECT(out.find("mat = array2d(1..2, 0..1, [2, 3, 0, -1]);\n") != std::string::npos);

  // format_flatzinc_solution throws std::out_of_range on a short values vector.
  EXPECT_THROWS((void)csp::format_flatzinc_solution(p, {}), std::out_of_range);
}

TEST(csp_flatzinc_empty_domains_and_aliases_unsat)
{
  const std::vector<std::string_view> unsats {
    "var 5..1: x; solve satisfy;",
    "var {}: x; solve satisfy;",
    "var 1..3: x = 5; solve satisfy;",
    "var 5..1: x = 2; solve satisfy;",
    "var {1, 3}: x = 2; solve satisfy;",
    "var 1..5: x; array [1..1] of var 5..1: a = [x]; solve satisfy;",
    "var 1..5: x; constraint set_in(x, {}); solve satisfy;",
    "var 1..5: x; constraint set_in(x, 5..1); solve satisfy;",
    "var 1..5: x; constraint array_int_element(x, [], x); solve satisfy;",
    "var 1..5: x; constraint array_int_element(0, [10, 20], x); solve satisfy;",
    "var 1..5: x; constraint array_int_element(3, [10, 20], x); solve satisfy;",
    "var 1..5: x; constraint array_var_int_element(x, [], x); solve satisfy;",
    "var 1..5: x; constraint array_var_int_element(0, [x], x); solve satisfy;",
    "var 1..5: x; constraint array_var_int_element(2, [x], x); solve satisfy;",
  };
  for (const std::string_view text : unsats) {
    const csp::fzn_problem p {csp::parse_flatzinc(text)};
    const csp::result      r {csp::solve(p.model)};
    EXPECT(r.status == csp::status::unsatisfiable);
  }
}

TEST(csp_flatzinc_linear_and_comparisons)
{
  // Covers int_lin_{eq,le,ne} (+ _reif, _imp), int_{eq,ne,le,lt} (+ _reif, _imp),
  // bool_{eq,le,lt} (+ _reif, _imp), constant reification (true & false) and negation of all 3 relations.
  const std::string_view fzn {R"(
    array [1..2] of int: ones = [1, 1];
    array [1..2] of bool: par_bs = [true, false];
    var 1..4: x :: output_var;
    var 1..4: y :: output_var;
    var bool: r1 :: output_var;
    var bool: r2 :: output_var;
    var bool: r3 :: output_var;
    var bool: r4 :: output_var;
    var bool: r5 :: output_var;
    var bool: r6 :: output_var;
    var bool: r7 :: output_var;
    var bool: r8 :: output_var;
    var bool: r9 :: output_var;

    constraint int_lin_eq(ones, [x, y], 5);
    constraint int_lin_le([1, -1], [x, y], 1);
    constraint int_lin_ne([1, -1], [x, y], 0);
    constraint int_lin_eq_reif([1, 2], [x, 1], 4, r1);
    constraint int_lin_le_reif([1, 1], [x, y], 5, r2);
    constraint int_lin_ne_reif([1, 0], [x, y], 2, r3);
    constraint int_lin_eq_imp([1], [x], 2, r1);
    constraint int_lin_le_imp([1], [y], 3, r2);
    constraint int_lin_ne_imp([1], [y], 4, r2);

    % Constant reification / implication (true and false, all 3 relations).
    constraint int_eq_reif(x, 2, true);
    constraint int_eq_reif(x, 3, false);
    constraint int_ne_reif(x, 2, false);
    constraint int_le_reif(x, 1, false);
    constraint int_le_imp(x, 2, true);
    constraint int_le_imp(x, 0, false);

    constraint int_eq(x, 2);
    constraint int_ne(x, y);
    constraint int_le(x, y);
    constraint int_lt(x, y);
    constraint int_eq_reif(y, 3, r4);
    constraint int_ne_reif(x, y, r5);
    constraint int_le_reif(y, 3, r6);
    constraint int_lt_reif(x, y, r7);
    constraint int_eq_imp(y, 3, r4);
    constraint int_ne_imp(x, y, r5);
    constraint int_lt_imp(x, y, r7);

    constraint bool_eq(r4, true);
    constraint bool_le(false, r4);
    constraint bool_lt(r3, r4);
    constraint bool_eq_reif(r4, r5, r8);
    constraint bool_le_reif(r4, r3, r9);
    constraint bool_lt_reif(r3, r4, true);
    constraint bool_eq_imp(r8, true, r4);
    constraint bool_le_imp(r9, false, r4);
    constraint bool_lt_imp(r9, r4, r4);
    constraint bool_clause(par_bs, [r3]);

    solve satisfy;
  )"};
  const csp::fzn_problem p   {csp::parse_flatzinc(fzn)};
  const csp::result      r   {csp::solve(p.model)};
  EXPECT(r.status == csp::status::satisfiable);
  const std::string out      {csp::format_flatzinc_solution(p, r.values)};
  EXPECT(out.find("x = 2;\n") != std::string::npos);
  EXPECT(out.find("y = 3;\n") != std::string::npos);
  EXPECT(out.find("r1 = true;\n") != std::string::npos);
  EXPECT(out.find("r2 = true;\n") != std::string::npos);
  EXPECT(out.find("r3 = false;\n") != std::string::npos);
  EXPECT(out.find("r4 = true;\n") != std::string::npos);
  EXPECT(out.find("r8 = true;\n") != std::string::npos);
  EXPECT(out.find("r9 = false;\n") != std::string::npos);
}

TEST(csp_flatzinc_arith_and_booleans)
{
  const std::string_view fzn {R"(
    var -5..5: a :: output_var;
    var -5..5: b :: output_var;
    var -25..25: prod :: output_var;
    var 0..5: ab :: output_var;
    var -5..5: mn :: output_var;
    var -5..5: mx :: output_var;
    var 0..1: bi :: output_var;
    var bool: p :: output_var;
    var bool: q :: output_var;
    var bool: bn :: output_var;
    var bool: ba :: output_var;
    var bool: bo :: output_var;
    var bool: bx :: output_var;
    var bool: bxr :: output_var;
    var bool: bx2 :: output_var;
    var bool: aba :: output_var;
    var bool: abo :: output_var;
    var 0..5: blsum :: output_var;

    constraint int_eq(a, -3);
    constraint int_eq(b, 4);
    constraint int_plus(a, b, 1);
    constraint int_times(a, b, prod);
    constraint int_abs(a, ab);
    constraint int_min(a, b, mn);
    constraint int_max(a, b, mx);

    constraint bool_eq(p, true);
    constraint bool_eq(q, false);
    constraint bool2int(p, bi);
    constraint bool_not(p, bn);
    constraint bool_and(p, q, ba);
    constraint bool_or(p, q, bo);
    constraint bool_xor(p, q, bx);
    constraint bool_xor_reif(p, p, bxr);
    constraint bool_xor(p, bx2);
    constraint array_bool_and([p, bo], aba);
    constraint array_bool_or([q, bn], abo);
    constraint bool_clause([false, p], [true, q]);
    constraint bool_clause([p], [false]);
    constraint bool_lin_eq([2, 3], [p, q], blsum);
    constraint bool_lin_le([2, 3], [p, q], 2);

    solve satisfy;
  )"};
  const csp::fzn_problem p   {csp::parse_flatzinc(fzn)};
  const csp::result      r   {csp::solve(p.model)};
  EXPECT(r.status == csp::status::satisfiable);
  const std::string out      {csp::format_flatzinc_solution(p, r.values)};
  EXPECT(out.find("prod = -12;\n") != std::string::npos);
  EXPECT(out.find("ab = 3;\n") != std::string::npos);
  EXPECT(out.find("mn = -3;\n") != std::string::npos);
  EXPECT(out.find("mx = 4;\n") != std::string::npos);
  EXPECT(out.find("bi = 1;\n") != std::string::npos);
  EXPECT(out.find("bn = false;\n") != std::string::npos);
  EXPECT(out.find("ba = false;\n") != std::string::npos);
  EXPECT(out.find("bo = true;\n") != std::string::npos);
  EXPECT(out.find("bx = true;\n") != std::string::npos);
  EXPECT(out.find("bxr = false;\n") != std::string::npos);
  EXPECT(out.find("bx2 = false;\n") != std::string::npos);
  EXPECT(out.find("aba = true;\n") != std::string::npos);
  EXPECT(out.find("abo = false;\n") != std::string::npos);
  EXPECT(out.find("blsum = 2;\n") != std::string::npos);
}

TEST(csp_flatzinc_elements_sets_and_globals)
{
  const std::string_view fzn {R"(
    predicate logical_all_different_int(array [int] of var int: x);
    predicate logical_table_int(array [int] of var int: x, array [int] of int: t);
    predicate logical_table_bool(array [int] of var bool: x, array [int] of bool: t);
    predicate logical_array_int_minimum(var int: m, array [int] of var int: x);
    predicate logical_array_int_maximum(var int: m, array [int] of var int: x);

    array [1..3] of int: costs = [10, 20, 30];
    array [1..3] of bool: flags = [false, true, false];
    var {1, 3}: idx_hole :: output_var;
    var 1..3: idx2 :: output_var;
    var 10..30: pe :: output_var;
    var bool: pbe :: output_var;
    var 1..10: ve :: output_var;
    var 1..10: vec :: output_var;
    var bool: vbe :: output_var;
    var 1..10: x1 :: output_var;
    var 1..10: x2 :: output_var;
    var 1..10: x3 :: output_var;
    var bool: b1 :: output_var;
    var bool: b2 :: output_var;
    var bool: in_empty :: output_var;
    var bool: in_single :: output_var;
    var bool: in_range :: output_var;
    var bool: in_multi :: output_var;
    var 1..10: amin :: output_var;
    var 1..10: amax :: output_var;
    var 1..10: amin2 :: output_var;
    var 1..10: amax2 :: output_var;

    constraint array_int_element(idx_hole, costs, pe);
    constraint array_int_element(2, costs, 20);
    constraint array_bool_element(idx2, flags, pbe);
    constraint array_var_int_element(idx_hole, [x1, x2, x3], ve);
    constraint array_var_int_element(2, [x1, x2, x3], vec);
    constraint array_var_bool_element(idx2, [b1, b2, false], vbe);
    constraint int_eq(pe, 30);
    constraint bool_eq(pbe, true);
    constraint logical_all_different_int([x1, x2, x3, 9]);
    constraint logical_table_int([x1, x2], [1, 2, 3, 4, 5, 6]);
    constraint logical_table_bool([b1, b2], [true, false, false, true]);
    constraint int_eq(x1, 3);
    constraint int_eq(x3, 7);
    constraint bool_eq(b1, false);
    constraint set_in(x3, {1, 2, 7, 8});
    constraint set_in_reif(x3, {}, in_empty);
    constraint set_in_reif(x3, {7}, in_single);
    constraint set_in_reif(x3, 5..9, in_range);
    constraint set_in_reif(x3, {1, 3, 6, 7, 10}, in_multi);
    constraint logical_array_int_minimum(amin, [x1, x2, x3]);
    constraint logical_array_int_maximum(amax, [x1, x2, x3]);
    constraint array_int_minimum(amin2, [x1, x2, x3]);
    constraint array_int_maximum(amax2, [x1, x2, x3]);

    solve minimize amax;
  )"};
  const csp::fzn_problem p   {csp::parse_flatzinc(fzn)};
  const csp::result      r   {csp::solve(p.model)};
  EXPECT(r.status == csp::status::optimal);
  EXPECT_EQ(r.objective, 7);
  const std::string out {csp::format_flatzinc_solution(p, r.values)};
  EXPECT(out.find("idx_hole = 3;\n") != std::string::npos);
  EXPECT(out.find("idx2 = 2;\n") != std::string::npos);
  EXPECT(out.find("ve = 7;\n") != std::string::npos);
  EXPECT(out.find("vec = 4;\n") != std::string::npos);
  EXPECT(out.find("vbe = true;\n") != std::string::npos);
  EXPECT(out.find("in_empty = false;\n") != std::string::npos);
  EXPECT(out.find("in_single = true;\n") != std::string::npos);
  EXPECT(out.find("in_range = true;\n") != std::string::npos);
  EXPECT(out.find("in_multi = true;\n") != std::string::npos);
  EXPECT(out.find("amin = 3;\n") != std::string::npos);
  EXPECT(out.find("amax = 7;\n") != std::string::npos);
  EXPECT(out.find("amin2 = 3;\n") != std::string::npos);
  EXPECT(out.find("amax2 = 7;\n") != std::string::npos);
}

TEST(csp_flatzinc_symbol_table_growth_and_deep_annotations)
{
  // Triggers multiple hash-table resizes and linear-probing collisions, plus a deeply nested annotation that
  // would overflow a 1 MiB stack if annotation skipping were recursive.
  std::string fzn;
  for (int i {0}; i < 40; ++i) {
    fzn += "var 0..1: v" + std::to_string(i) + ";\n";
  }
  fzn += "array [1..40] of var int: allv = [";
  for (int i {0}; i < 40; ++i) {
    if (i > 0) {
      fzn += ',';
    }
    fzn += "v" + std::to_string(i);
  }
  fzn += "];\n";
  fzn += "solve :: deep";
  constexpr std::size_t depth {30000};
  for (std::size_t i {0}; i < depth; ++i) {
    fzn += '(';
  }
  fzn += '0';
  for (std::size_t i {0}; i < depth; ++i) {
    fzn += ')';
  }
  fzn += " minimize 5;\n";

  const csp::fzn_problem p {csp::parse_flatzinc(fzn)};
  const csp::result      r {csp::solve(p.model)};
  EXPECT(r.status == csp::status::optimal);
  EXPECT_EQ(r.objective, 5);
}

TEST(csp_flatzinc_min_int64_and_large_float)
{
  // Exercises INT64_MIN lexing, tabs/CR, EOF comment, float overflow-guard during digit scan, and trailing-dot float.
  const csp::fzn_problem p {csp::parse_flatzinc(
                              "\tint: lo = -9223372036854775808;\r\n"
                              "int: hi = 9223372036854775807;\n"
                              "solve :: huge(99999999999999999999999.5, 1.) satisfy; % comment at EOF")};
  EXPECT_EQ(p.model.var_count(), 0U);
}

TEST(csp_flatzinc_error_paths)
{
  // Lexer errors.
  expect_parse_error("int: x = -;", "expected digits after '-'");
  expect_parse_error("-", "expected digits after '-'");
  expect_parse_error("int: x = .;", "expected '..'");
  expect_parse_error(".", "expected '..'");
  expect_parse_error("@", "unexpected character");
  expect_parse_error("int: x = 9223372036854775808;", "integer literal out of range");
  expect_parse_error("int: x = -9223372036854775809;", "integer literal out of range");
  expect_parse_error("solve :: a(1e) satisfy;", "expected exponent digits");
  expect_parse_error("solve :: a(1e+) satisfy;", "expected exponent digits");
  expect_parse_error("solve :: a(1e", "expected exponent digits");
  expect_parse_error("solve :: a(\"unterminated) satisfy;", "unterminated string literal");
  expect_parse_error("solve :: a(\"escape\\", "unterminated string literal");
  expect_parse_error("solve :: a(1.", "unterminated annotation");
  expect_parse_error("solve", "expected identifier");
  expect_parse_error("int:", "expected identifier");
  expect_parse_error("set 123", "expected 'of'");
  expect_parse_error("array [1..1] of 123", "expected identifier");

  // Top-level structure errors.
  expect_parse_error("", "missing solve item");
  expect_parse_error("123;", "expected declaration, constraint, or solve item");
  expect_parse_error("bogus;", "unexpected item keyword 'bogus'");
  expect_parse_error("solve satisfy; solve satisfy;", "unexpected token after solve item");
  expect_parse_error("predicate foo(var int: x)", "unterminated predicate declaration");
  expect_parse_error("solve :: a(1, 2 satisfy;", "unterminated annotation");
  expect_parse_error("solve foo;", "expected 'satisfy', 'minimize', or 'maximize'");

  // Declaration & type errors.
  expect_parse_error("int: x = 1; int: x = 2; solve satisfy;", "duplicate identifier 'x'");
  expect_parse_error("int: x = missing; solve satisfy;", "unknown identifier 'missing'");
  expect_parse_error("var float: x; solve satisfy;", "unsupported variable type 'float'");
  expect_parse_error("var ; solve satisfy;", "expected variable type");
  expect_parse_error("var int: x; solve satisfy;", "unbounded integer variable 'x'");
  expect_parse_error("array [1..1] of float: a = [1.0]; solve satisfy;", "unsupported array element type 'float'");
  expect_parse_error("array [1..2] of int: a = [1]; solve satisfy;", "array length does not match");
  expect_parse_error("array [1..2] of set of int: a = [1..2]; solve satisfy;", "array length does not match");
  // The length is counted in 64 bits: a 32-bit std::size_t would wrap these to 2 and to 0.
  expect_parse_error("array [1..4294967298] of int: a = [5, 6]; solve satisfy;", "array length does not match");
  expect_parse_error("array [1..4294967298] of set of int: a = [1..2, 1..2]; solve satisfy;",
                     "array length does not match");
  expect_parse_error("var 0..9: y; array [1..4294967298] of var int: a = [y, y]; solve satisfy;",
                     "array length does not match");
  // Over the whole int64 range, hi - lo + 1 would wrap to 0 on every build.
  expect_parse_error("array [-9223372036854775808..9223372036854775807] of int: a = []; solve satisfy;",
                     "array length does not match");
  expect_parse_error("var 1..2: x; array [1..2] of var int: a = [x]; solve satisfy;", "array length does not match");
  expect_parse_error("int: x = 1; array [1..1] of int: a = [1]; int: y = a[0]; solve satisfy;", "array index out of bounds");
  expect_parse_error("array [1..1] of int: a = [1]; int: y = a[2]; solve satisfy;", "array index out of bounds");
  expect_parse_error("int x = 1; solve satisfy;", "expected ':'");
  expect_parse_error("set x = 1..2; solve satisfy;", "expected 'of'");
  expect_parse_error("int: 123 = 1; solve satisfy;", "expected identifier");
  expect_parse_error("var 1..a: x; solve satisfy;", "expected integer literal");

  // Expression type mismatches.
  expect_parse_error("bool: b = true; int: x = b; solve satisfy;", "expected integer parameter");
  expect_parse_error("int: x = 1.5; solve satisfy;", "expected integer parameter expression");
  expect_parse_error("bool: b = true; int: x = b[1]; solve satisfy;", "expected integer parameter array");
  expect_parse_error("bool: b = 1; solve satisfy;", "expected Boolean parameter expression");
  expect_parse_error("int: n = 1; bool: b = n; solve satisfy;", "expected Boolean parameter");
  expect_parse_error("array [1..1] of int: a = [1]; bool: b = a[1]; solve satisfy;", "expected Boolean parameter array");
  expect_parse_error("bool: b = true; var int: x = b; solve satisfy;", "expected integer expression");
  expect_parse_error("var int: x = 1.5; solve satisfy;", "expected integer expression");
  expect_parse_error("array [1..1] of bool: a = [true]; var int: x = a[1]; solve satisfy;", "expected integer array");
  expect_parse_error("var bool: b = 1; solve satisfy;", "expected Boolean expression");
  expect_parse_error("int: n = 1; var bool: b = n; solve satisfy;", "expected Boolean expression");
  expect_parse_error("array [1..1] of int: a = [1]; var bool: b = a[1]; solve satisfy;", "expected Boolean array");
  expect_parse_error("set of int: s = \"bad\"; solve satisfy;", "expected integer set expression");
  expect_parse_error("int: n = 1; set of int: s = n; solve satisfy;", "expected set parameter");
  expect_parse_error("array [1..1] of int: a = [1]; set of int: s = a[1]; solve satisfy;", "expected set parameter array");
  expect_parse_error("array [1..1] of bool: a = [true]; var 1..2: x; constraint int_lin_eq(a, [x], 1); solve satisfy;", "expected integer parameter array");
  expect_parse_error("array [1..1] of int: a = [1]; var 1..2: x; constraint array_bool_element(x, a, true); solve satisfy;", "expected Boolean parameter array");
  expect_parse_error("int: n = 1; var 1..2: x; constraint int_lin_eq([1], n, 1); solve satisfy;", "expected integer array");
  expect_parse_error("int: n = 1; constraint bool_clause(n, []); solve satisfy;", "expected Boolean array");

  // Constraint errors (including unknown constraint naming it).
  expect_parse_error("var 1..2: x; constraint bogus_global_xyz(x, 1.5); solve satisfy;", "unsupported constraint 'bogus_global_xyz'");
  expect_parse_error("var 1..2: x; constraint int_abs_reif(x, x, true); solve satisfy;", "unsupported constraint 'int_abs_reif'");
  expect_parse_error("var 1..2: x; constraint int_lin_eq([1, 2], [x], 3); solve satisfy;", "differ in length");
  expect_parse_error("constraint logical_table_int([], []); solve satisfy;", "at least one variable");
  expect_parse_error("var 1..2: x; var 1..2: y; constraint logical_table_int([x, y], [1, 2, 3]); solve satisfy;", "not a multiple of variable count");
  expect_parse_error("var 1..2: x; constraint logical_array_int_minimum(x, []); solve satisfy;", "at least one variable");
}

TEST(csp_flatzinc_search_annotations_and_domain_lin_eq)
{
  // Empty seq_search, nested/multi-item seq_search covering every variable/value choice, bool_search,
  // constant-only search array (dropped), unknown annotation inside seq_search, and int_lin_eq :: domain.
  const csp::fzn_problem empty_seq {csp::parse_flatzinc("var 1..2: x; solve :: seq_search([]) satisfy;")};
  EXPECT(empty_seq.search_groups.empty());
  EXPECT_EQ(empty_seq.decision_vars.size(), 1U);

  const std::string_view fzn {R"(
    var {1, 3, 5}: x :: output_var;
    var {1, 3, 5}: y :: output_var;
    var bool: b :: output_var;
    var 0..10: d :: is_defined_var;
    constraint int_lin_eq([1, 1], [x, y], 6) :: domain;
    constraint int_lin_eq([1, -1], [x, d], 0);
    solve :: seq_search([
      int_search([x], input_order, indomain_max, complete),
      int_search([y], anti_first_fail, indomain_split, complete),
      int_search([x], smallest, indomain_median, complete),
      int_search([y], largest, indomain_random, complete),
      bool_search([b, true], dom_wdeg, indomain_min, complete),
      int_search([1, 2], first_fail, indomain_min, complete),
      int_search([y, x], input_order, indomain_reverse_split, complete),
      restart_luby(100)
    ]) satisfy;
  )"};
  const csp::fzn_problem p   {csp::parse_flatzinc(fzn)};
  EXPECT_EQ(p.decision_vars.size(), 3U); // x, y, b (not d)
  EXPECT_EQ(p.search_groups.size(), 6U); // constant-only group dropped
  EXPECT(p.search_groups[0].variables == csp::variable_selection::input_order);
  EXPECT(p.search_groups[0].values == csp::value_selection::max);
  EXPECT(p.search_groups[1].variables == csp::variable_selection::anti_first_fail);
  EXPECT(p.search_groups[1].values == csp::value_selection::split);
  EXPECT(p.search_groups[2].variables == csp::variable_selection::smallest);
  EXPECT(p.search_groups[2].values == csp::value_selection::median);
  EXPECT(p.search_groups[3].variables == csp::variable_selection::largest);
  EXPECT(p.search_groups[3].values == csp::value_selection::random);
  EXPECT(p.search_groups[4].variables == csp::variable_selection::dom_wdeg);
  EXPECT(p.search_groups[4].values == csp::value_selection::min);
  EXPECT(p.search_groups[5].values == csp::value_selection::reverse_split);
  csp::solve_options opts;
  opts.branch_groups = p.search_groups;
  const csp::result r {csp::solve(p.model, opts)};
  EXPECT(r.status == csp::status::satisfiable);
}

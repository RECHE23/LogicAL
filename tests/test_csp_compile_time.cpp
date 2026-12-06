// logical::csp during compilation: 7-queens, SEND + MORE = MONEY, a knapsack proven optimal and a 4×4 sudoku, each
// solved in a static_assert; one 6-queens solution frozen into the program with logical::freeze and checked at run
// time.
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/core/freeze.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  constexpr csp::model queens(int n)
  {
    csp::model                m;
    std::vector<var>          q;
    std::vector<std::int64_t> up;
    std::vector<std::int64_t> down;
    for (int i {0}; i < n; ++i) {
      q.push_back(m.int_var(0, n - 1));
      up.push_back(i);
      down.push_back(-i);
    }
    m.all_different(q, csp::consistency::value);
    m.all_different(q, up, csp::consistency::value);
    m.all_different(q, down, csp::consistency::value);
    return m;
  }

  constexpr std::vector<std::int64_t> queens_solution(int n)
  {
    return csp::solve(queens(n)).values;
  }

  template <typename Range>
  constexpr bool non_attacking(const Range& v)
  {
    for (std::size_t i {0}; i < v.size(); ++i) {
      for (std::size_t j {i + 1}; j < v.size(); ++j) {
        const auto gap {static_cast<std::int64_t>(j - i)};
        if (v[i] == v[j] || v[i] - v[j] == gap || v[j] - v[i] == gap) {
          return false;
        }
      }
    }
    return true;
  }

  // 7 queens: since lazy clause generation, 8 queens exceeds Clang's default constexpr step budget in a Release build.
  static_assert(non_attacking(queens_solution(7)));

  constexpr std::size_t queens_count(int n)
  {
    return csp::solve_all(queens(n)).solutions.size();
  }

  static_assert(queens_count(6) == 4);

  // SEND + MORE = MONEY, every letter a distinct digit, S and M nonzero: the unique 9567 + 1085 = 10652.
  constexpr std::vector<std::int64_t> send_more_money()
  {
    csp::model       m;
    std::vector<var> l; // S E N D M O R Y
    for (int i {0}; i < 8; ++i) {
      l.push_back(m.int_var(0, 9));
    }
    const var s  {l[0]};
    const var e  {l[1]};
    const var n  {l[2]};
    const var d  {l[3]};
    const var mm {l[4]};
    const var o  {l[5]};
    const var r  {l[6]};
    const var y  {l[7]};
    m.all_different(l);
    m.add(s >= 1);
    m.add(mm >= 1);
    m.add((1000 * s) + (100 * e) + (10 * n) + d + (1000 * mm) + (100 * o) + (10 * r) + e
          == (10000 * mm) + (1000 * o) + (100 * n) + (10 * e) + y);
    return csp::solve(m).values;
  }

  static_assert(send_more_money() == std::vector<std::int64_t> {9, 5, 6, 7, 1, 0, 8, 2});

  // A 0/1 knapsack of six items proven optimal: capacity 15.
  constexpr std::int64_t knapsack_optimum()
  {
    csp::model                        m;
    const std::array<std::int64_t, 6> weight {4, 3, 5, 7, 2, 6};
    const std::array<std::int64_t, 6> value  {7, 4, 8, 11, 3, 9};
    csp::linear_expr                  w;
    csp::linear_expr                  v;
    for (std::size_t i {0}; i < weight.size(); ++i) {
      const var t {m.bool_var()};
      w = w + weight[i] * csp::linear_expr {t};
      v = v + value[i] * csp::linear_expr {t};
    }
    m.add(w <= 15);
    m.maximize(v);
    const csp::result r {csp::solve(m)};
    return r.status == csp::status::optimal ? r.objective : -1;
  }

  static_assert(knapsack_optimum() == 24); // items 0, 2, 5 (weight 15) or 0, 1, 3 … value 24

  // A 4×4 sudoku with four givens; rows, columns and 2×2 boxes all different (Régin).
  constexpr bool sudoku_4x4()
  {
    csp::model       m;
    std::vector<var> cell;
    for (int i {0}; i < 16; ++i) {
      cell.push_back(m.int_var(1, 4));
    }
    for (std::size_t k {0}; k < 4; ++k) {
      std::vector<var> row;
      std::vector<var> col;
      std::vector<var> box;
      for (std::size_t j {0}; j < 4; ++j) {
        row.push_back(cell[(4 * k) + j]);
        col.push_back(cell[(4 * j) + k]);
        box.push_back(cell[(4 * ((2 * (k / 2)) + (j / 2))) + (2 * (k % 2)) + (j % 2)]);
      }
      m.all_different(row);
      m.all_different(col);
      m.all_different(box);
    }
    m.add(cell[0] == 1);
    m.add(cell[5] == 4);
    m.add(cell[10] == 1);
    m.add(cell[15] == 2);
    m.add(cell[3] == 3);
    m.add(cell[12] == 4);
    const csp::enumeration all {csp::solve_all(m)};
    return all.exhausted && all.solutions.size() == 1;
  }

  static_assert(sudoku_4x4());

  constexpr auto frozen_queens {logical::freeze<[] { return queens_solution(6); }>()};

  static_assert(frozen_queens.size() == 6);

  // Compile-time check of element_var, element with index_offset, domain-consistent linear_eq, and branch_group.
  constexpr bool new_features_compile_time()
  {
    csp::model m;
    const var  i  {m.int_var(1, 3)};
    const var  a  {m.int_var({1, 3, 5})};
    const var  b  {m.int_var({1, 3, 5})};
    const var  c  {m.int_var(0, 6)};
    const var  y  {m.int_var(0, 6)};
    const var  z  {m.int_var(10, 30)};
    m.add(a + b == 6, csp::consistency::domain);
    m.element_var(i, {a, b, c}, y, 1);
    m.element(i, {10, 20, 30}, z, 1);
    m.add(y == 5);
    m.add(z == 20);
    m.add(c == 0);
    csp::solve_options opts;
    opts.branch_groups.push_back(csp::branch_group {
      .vars      = {i, a, b},
      .variables = csp::variable_selection::smallest,
      .values    = csp::value_selection::median,
    });
    const csp::result r {csp::solve(m, opts)};
    return r.status == csp::status::satisfiable && r.value(i) == 2 && r.value(b) == 5 && r.value(a) == 1;
  }

  static_assert(new_features_compile_time());
} // namespace

TEST(csp_compile_time_frozen_queens)
{
  EXPECT(non_attacking(frozen_queens));
  const std::vector<std::int64_t> run_time {queens_solution(6)};
  EXPECT(std::equal(run_time.begin(), run_time.end(), frozen_queens.begin()));
  EXPECT(non_attacking(queens_solution(8)));
  EXPECT_EQ(queens_count(6), 4);
  EXPECT(send_more_money() == (std::vector<std::int64_t> {9, 5, 6, 7, 1, 0, 8, 2}));
  EXPECT_EQ(knapsack_optimum(), 24);
  EXPECT(sudoku_4x4());
  EXPECT(new_features_compile_time());
}

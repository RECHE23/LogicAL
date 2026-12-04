// logical::csp benchmarks, collected by <sciforge/bench.hpp> and written as one sciforge.bench run (JSON) on standard
// output: N-queens (first solution for growing n, every solution of 8- and 10-queens), SEND + MORE = MONEY, three hard
// 9×9 sudokus (Régin's all_different), Golomb rulers proven optimal (branch and bound; all_different on the differences by Régin, and for 8 and 9
// marks by Hall intervals too) and random binary CSPs near the phase transition (table
// constraints). Instances are deterministic (logical::splitmix64 seeds), so runs compare.
//
//   bench_csp [samples]      default 10 samples per case
#include <logical/csp/csp.hpp>
#include <sciforge/bench.hpp>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

  namespace csp   = logical::csp;
  namespace bench = sciforge::bench;

  using fields = std::vector<std::pair<std::string, std::string>>;

  csp::model queens(int              n,
                    csp::consistency level)
  {
    csp::model                m;
    std::vector<csp::var>     q;
    std::vector<std::int64_t> up;
    std::vector<std::int64_t> down;
    for (int i {0}; i < n; ++i) {
      q.push_back(m.int_var(0, n - 1));
      up.push_back(i);
      down.push_back(-i);
    }
    m.all_different(q, level);
    m.all_different(q, up, level);
    m.all_different(q, down, level);
    return m;
  }

  csp::model send_more_money()
  {
    csp::model            m;
    std::vector<csp::var> l;
    for (int i {0}; i < 8; ++i) {
      l.push_back(m.int_var(0, 9));
    }
    m.all_different(l);
    m.add(l[0] >= 1);
    m.add(l[4] >= 1);
    m.add((1000 * l[0]) + (100 * l[1]) + (10 * l[2]) + l[3] + (1000 * l[4]) + (100 * l[5]) + (10 * l[6]) + l[1]
          == (10000 * l[4]) + (1000 * l[5]) + (100 * l[2]) + (10 * l[1]) + l[7]);
    return m;
  }

  csp::model sudoku(std::string_view grid)
  {
    csp::model            m;
    std::vector<csp::var> cell;
    for (std::size_t i {0}; i < 81; ++i) {
      cell.push_back(grid[i] == '.' ? m.int_var(1, 9) : m.int_var(grid[i] - '0', grid[i] - '0'));
    }
    for (std::size_t k {0}; k < 9; ++k) {
      std::vector<csp::var> row;
      std::vector<csp::var> col;
      std::vector<csp::var> box;
      for (std::size_t j {0}; j < 9; ++j) {
        row.push_back(cell[(9 * k) + j]);
        col.push_back(cell[(9 * j) + k]);
        box.push_back(cell[(9 * ((3 * (k / 3)) + (j / 3))) + (3 * (k % 3)) + (j % 3)]);
      }
      m.all_different(row);
      m.all_different(col);
      m.all_different(box);
    }
    return m;
  }

  // Marks 0 = m_0 < m_1 < … < m_{n-1}, every difference distinct, the length minimised.
  csp::model golomb(int              n,
                    std::int64_t     length,
                    csp::consistency level = csp::consistency::domain)
  {
    csp::model            m;
    std::vector<csp::var> mark;
    for (int i {0}; i < n; ++i) {
      mark.push_back(i == 0 ? m.int_var(0, 0) : m.int_var(1, length));
    }
    std::vector<csp::var> diffs;
    for (std::size_t i {0}; i < mark.size(); ++i) {
      for (std::size_t j {i + 1}; j < mark.size(); ++j) {
        diffs.push_back(m.int_var(1, length));
        m.add(diffs.back() == mark[j] - mark[i]);
      }
      if (i + 1 < mark.size()) {
        m.add(mark[i] < mark[i + 1]);
      }
    }
    m.all_different(diffs, level);
    m.add(diffs.front() < diffs.back()); // symmetry: first gap below last
    m.minimize(mark.back());
    return m;
  }

  // n variables over [0, d), `constraints` binary tables each forbidding a `tightness` share of the pairs.
  csp::model random_csp(int           n,
                        int           d,
                        int           constraints,
                        double        tightness,
                        std::uint64_t seed)
  {
    logical::splitmix64   random {seed};
    csp::model            m;
    std::vector<csp::var> x;
    for (int i {0}; i < n; ++i) {
      x.push_back(m.int_var(0, d - 1));
    }
    for (int c {0}; c < constraints; ++c) {
      const auto a {random.below(static_cast<std::uint64_t>(n))};
      auto       b {random.below(static_cast<std::uint64_t>(n) - 1)};
      b += b >= a ? 1 : 0;
      std::vector<std::vector<std::int64_t>> allowed;
      for (std::int64_t u {0}; u < d; ++u) {
        for (std::int64_t v {0}; v < d; ++v) {
          if (static_cast<double>(random.below(1000000)) / 1e6 >= tightness) {
            allowed.push_back({u, v});
          }
        }
      }
      m.table({x[a], x[b]}, allowed);
    }
    return m;
  }

  struct named_grid
  {
    std::string_view name;
    std::string_view grid;
  };

  constexpr named_grid hard_sudokus[] {
    {"inkala", "8..........36......7..9.2...5...7.......457.....1...3...1....68..85...1..9....4.."},   // Arto Inkala's 2012
    {"escargot", "..53.....8......2..7..1.5..4....53...1..7...6..32...8..6.5....9..4....3......97.."},
    {"17_clues", "4.....8.5.3..........7......2.....6.....8.4......1.......6.3.7.5..2.....1.4......"}, // Régin alone solves it
  };

  template <class Run>
  void add_case(std::vector<std::string>& cases,
                const std::string&        name,
                int                       samples,
                Run                       run,
                fields                    extra)
  {
    const auto raw {bench::collect(run, samples, 1)};
    cases.push_back(bench::emit_case(name, "s", raw, std::move(extra)));
  }
} // namespace

int main(int    argc,
         char** argv)
{
  const int                samples {argc > 1 ? std::atoi(argv[1]) : 10};
  std::vector<std::string> cases;

  for (const int n : {20, 50, 100}) {
    const csp::model   m {queens(n, csp::consistency::value)};
    const csp::result  r {csp::solve(m)};
    add_case(cases, "queens_first_" + std::to_string(n), samples, [&] { return csp::solve(m).stats.nodes; },
             fields {{"n", bench::json_integer(n)}, {"nodes", bench::json_integer(r.stats.nodes)}});
  }
  for (const int n : {8, 10}) {
    for (const auto level : {csp::consistency::value, csp::consistency::domain}) {
      const csp::model       m   {queens(n, level)};
      const csp::enumeration e   {csp::solve_all(m)};
      const std::string      tag {level == csp::consistency::value ? "value" : "regin"};
      add_case(cases, "queens_all_" + std::to_string(n) + "_" + tag, samples,
               [&] { return csp::solve_all(m).solutions.size(); },
               fields {{"solutions", bench::json_integer(e.solutions.size())},
                 {"nodes", bench::json_integer(e.stats.nodes)}});
    }
  }
  {
    const csp::model m {send_more_money()};
    add_case(cases, "send_more_money", samples, [&] { return csp::solve(m).stats.nodes; }, fields {});
  }
  for (const named_grid& g : hard_sudokus) {
    const csp::model  m {sudoku(g.grid)};
    const csp::result r {csp::solve(m)};
    add_case(cases, "sudoku_" + std::string {g.name}, samples, [&] { return csp::solve(m).stats.nodes; },
             fields {{"nodes", bench::json_integer(r.stats.nodes)}, {"fails", bench::json_integer(r.stats.fails)}});
  }
  for (const int n : {5, 6, 7, 8, 9}) {
    for (const auto level : {csp::consistency::domain, csp::consistency::bounds}) {
      if (level == csp::consistency::bounds && n < 8) {
        continue;
      }
      const csp::model  m {golomb(n, static_cast<std::int64_t>(n) * n, level)};
      const csp::result r {csp::solve(m)};
      add_case(cases, "golomb_" + std::to_string(n) + (level == csp::consistency::bounds ? "_bounds" : ""), samples,
               [&] { return csp::solve(m).objective; },
               fields {{"length", bench::json_integer(r.objective)}, {"nodes", bench::json_integer(r.stats.nodes)}});
    }
  }
  {
    std::vector<csp::model> models;
    for (std::uint64_t seed {0}; seed < 10; ++seed) {
      models.push_back(random_csp(30, 10, 150, 0.35, seed));
    }
    csp::solve_options options;
    options.variables = csp::variable_selection::dom_wdeg;
    int satisfiable {0};
    for (const auto& m : models) {
      satisfiable += csp::solve(m, options).status == csp::status::satisfiable ? 1 : 0;
    }
    add_case(cases, "random_csp_30x10x150_dom_wdeg", samples,
             [&] {
               std::uint64_t nodes {0};
               for (const auto& m : models) {
                 nodes += csp::solve(m, options).stats.nodes;
               }
               return nodes;
             },
             fields {{"instances", bench::json_integer(models.size())}, {"satisfiable", bench::json_integer(satisfiable)}});
  }

  const std::string meta {bench::json_object({{"library", bench::json_string("logical")}, {"layer", bench::json_string("csp")}})};
  const std::string run  {bench::emit_run(meta, cases)};
  std::fwrite(run.data(), 1, run.size(), stdout);
  std::fputc('\n', stdout);
  return 0;
}

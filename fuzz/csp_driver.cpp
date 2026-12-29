// The comparative-fuzzing driver of logical::csp: reads constraint models on standard input, solves them with
// logical::csp, and writes the answers on standard output, for fuzz/csp.py and benchmarks/bench_csp_compare.py.
//
// Input: a sequence of problems, each a list of lines ended by `e`. Variables are numbered from 0 in the order of
// their `v`/`V` lines; <rel> is `le`, `eq` or `ne` (Σ a·x <rel> c).
//
//   v <lo> <hi>                         an integer variable over [lo, hi]
//   V <k> <v1> … <vk>                   an integer variable over {v1, …, vk}
//   lin <rel> <c> <k> <a1> <x1> … <ak> <xk>
//   reif <eq|imp> <b> <rel> <c> <k> <a1> <x1> …       b ↔ (Σ a·x rel c), or b → (…)
//   alldiff <dom|bnd|val> <k> <x1> <o1> … <xk> <ok>      the x_i + o_i pairwise distinct
//   element <x> <y> <k> <v1> … <vk>                  y = v[x], x from 0
//   table <arity> <count> <x1> … <x_arity> <tuple values, laid end to end>
//   clause <k> <l1> … <lk>              a literal is +(x+1) for x = 1, -(x+1) for x = 0
//   min <y> <k> <x1> … | max <y> <k> <x1> …
//   abs <y> <x> | times <z> <x> <y>
//   count <n> <value> <k> <x1> …       n = |{i : x_i = value}|
//   minimize <k> <a1> <x1> … [<c>] | maximize <k> <a1> <x1> … [<c>]   (c: the constant, 0 by default)
//   search <input_order|first_fail|dom_wdeg> <min|max|split|random|median> <seed> <restarts 0|1|2> [<max_nodes>]
//     (restarts 2: a restart at every failure with large neighbourhood search and dives of 2 failures, so that
//     small models dive at all; tests/test_csp_lns.cpp checks dives on larger ones)
//   mode <solve|all <limit>|root>       default solve
//   slice <n>                           run the search in slices of n decisions (csp::searcher), as a caller that
//                                       polls between slices does; the answers must not change
//   time                                report the solve's time
//   e
//
// Output, per problem:
//
//   solve: s SAT | s UNSAT | s UNKNOWN | s OPTIMAL, then `v <value>…` after SAT/OPTIMAL, `o <objective>` when the
//          model has an objective and a solution was found
//   all:   n <count> <exhausted 0|1>, then one `v <value>…` per solution
//   root:  s UNSAT, or `d <value>…` per variable (its domain after root propagation)
//   then:  `t <seconds>` with `time`, and `e`.
// A problem that fails to parse or is refused by the model is answered `x <message>` then `e`.
#include <logical/csp/csp.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  namespace csp = logical::csp;

  csp::relation parse_relation(const std::string& word)
  {
    if (word == "le") {
      return csp::relation::less_equal;
    }
    if (word == "eq") {
      return csp::relation::equal;
    }
    if (word == "ne") {
      return csp::relation::not_equal;
    }
    throw std::invalid_argument("unknown relation " + word);
  }

  std::int64_t read_int(std::istringstream& in)
  {
    std::int64_t v {0};
    if (!(in >> v)) {
      throw std::invalid_argument("expected an integer");
    }
    return v;
  }

  csp::var read_var(std::istringstream& in)
  {
    return csp::var {static_cast<std::uint32_t>(read_int(in))};
  }

  std::vector<csp::var> read_vars(std::istringstream& in,
                                  std::int64_t        k)
  {
    std::vector<csp::var> out;
    for (std::int64_t i {0}; i < k; ++i) {
      out.push_back(read_var(in));
    }
    return out;
  }

  csp::linear_expr read_sum(std::istringstream& in)
  {
    const std::int64_t k {read_int(in)};
    csp::linear_expr   e;
    for (std::int64_t i {0}; i < k; ++i) {
      const std::int64_t a {read_int(in)};
      e = std::move(e) + a * csp::linear_expr {read_var(in)};
    }
    return e;
  }

  csp::linear_constraint read_linear(std::istringstream& in)
  {
    std::string rel;
    in >> rel;
    const csp::relation    r {parse_relation(rel)};
    const std::int64_t     c {read_int(in)};
    const csp::linear_expr e {read_sum(in)};
    switch (r) {
      case csp::relation::less_equal:
        return e <= c;
      case csp::relation::equal:
        return e == c;
      default:
        return e != c;
    }
  }

  struct problem
  {
    csp::model         m;
    csp::solve_options options;
    std::string        mode  {"solve"};
    std::uint64_t      limit {csp::unlimited};
    bool               timed {false};
    std::uint64_t      slice {0}; // 0: one call
  };

  void parse_line(problem&           p,
                  const std::string& line)
  {
    std::istringstream in {line};
    std::string        tag;
    in >> tag;
    if (tag.empty()) {
      return;
    }
    if (tag == "v") {
      const std::int64_t lo {read_int(in)};
      (void)p.m.int_var(lo, read_int(in));
    }
    else if (tag == "V") {
      const std::int64_t        k {read_int(in)};
      std::vector<std::int64_t> values;
      for (std::int64_t i {0}; i < k; ++i) {
        values.push_back(read_int(in));
      }
      (void)p.m.int_var(values);
    }
    else if (tag == "lin") {
      p.m.add(read_linear(in));
    }
    else if (tag == "reif") {
      std::string mode;
      in >> mode;
      const csp::var b {read_var(in)};
      if (mode == "eq") {
        p.m.reify(b, read_linear(in));
      }
      else {
        p.m.imply(b, read_linear(in));
      }
    }
    else if (tag == "alldiff") {
      std::string level;
      in >> level;
      const std::int64_t        k {read_int(in)};
      std::vector<csp::var>     xs;
      std::vector<std::int64_t> offsets;
      for (std::int64_t i {0}; i < k; ++i) {
        xs.push_back(read_var(in));
        offsets.push_back(read_int(in));
      }
      p.m.all_different(xs, offsets,
                        level == "dom"   ? csp::consistency::domain
                        : level == "bnd" ? csp::consistency::bounds
                                         : csp::consistency::value);
    }
    else if (tag == "element") {
      const csp::var            x {read_var(in)};
      const csp::var            y {read_var(in)};
      const std::int64_t        k {read_int(in)};
      std::vector<std::int64_t> values;
      for (std::int64_t i {0}; i < k; ++i) {
        values.push_back(read_int(in));
      }
      p.m.element(x, values, y);
    }
    else if (tag == "table") {
      const std::int64_t                     arity {read_int(in)};
      const std::int64_t                     count {read_int(in)};
      const std::vector<csp::var>            xs    {read_vars(in, arity)};
      std::vector<std::vector<std::int64_t>> tuples;
      for (std::int64_t t {0}; t < count; ++t) {
        std::vector<std::int64_t> tuple;
        for (std::int64_t i {0}; i < arity; ++i) {
          tuple.push_back(read_int(in));
        }
        tuples.push_back(tuple);
      }
      p.m.table(xs, tuples);
    }
    else if (tag == "clause") {
      const std::int64_t    k {read_int(in)};
      std::vector<csp::var> pos;
      std::vector<csp::var> neg;
      for (std::int64_t i {0}; i < k; ++i) {
        const std::int64_t l {read_int(in)};
        (l > 0 ? pos : neg).push_back(csp::var {static_cast<std::uint32_t>((l > 0 ? l : -l) - 1)});
      }
      p.m.clause(pos, neg);
    }
    else if (tag == "min" || tag == "max") {
      const csp::var              y  {read_var(in)};
      const std::vector<csp::var> xs {read_vars(in, read_int(in))};
      if (tag == "min") {
        p.m.minimum(y, xs);
      }
      else {
        p.m.maximum(y, xs);
      }
    }
    else if (tag == "abs") {
      const csp::var y {read_var(in)};
      p.m.abs(y, read_var(in));
    }
    else if (tag == "times") {
      const csp::var z {read_var(in)};
      const csp::var x {read_var(in)};
      p.m.times(z, x, read_var(in));
    }
    else if (tag == "count") {
      const csp::var     n     {read_var(in)};
      const std::int64_t value {read_int(in)};
      p.m.count(read_vars(in, read_int(in)), value, n);
    }
    else if (tag == "minimize" || tag == "maximize") {
      csp::linear_expr e        {read_sum(in)};
      std::int64_t     constant {0};
      if (in >> constant) {
        e = std::move(e) + constant;
      }
      if (tag == "minimize") {
        p.m.minimize(e);
      }
      else {
        p.m.maximize(e);
      }
    }
    else if (tag == "search") {
      std::string vars;
      std::string values;
      in >> vars >> values;
      p.options.variables = vars == "input_order" ? csp::variable_selection::input_order
                            : vars == "dom_wdeg"  ? csp::variable_selection::dom_wdeg
                                                  : csp::variable_selection::first_fail;
      p.options.values    = values == "max"      ? csp::value_selection::max
                            : values == "split"  ? csp::value_selection::split
                            : values == "random" ? csp::value_selection::random
                            : values == "median" ? csp::value_selection::median
                            : values == "reverse_split" ? csp::value_selection::reverse_split
                                                 : csp::value_selection::min;
      p.options.seed      = static_cast<std::uint64_t>(read_int(in));
      const std::int64_t restarts {read_int(in)};
      p.options.restarts  = restarts != 0;
      if (restarts == 2) {
        p.options.lns           = true;
        p.options.lns_fails     = 2;
        p.options.restart_scale = 1;
      }
      std::int64_t nodes {0};
      if (in >> nodes) {
        p.options.max_nodes = static_cast<std::uint64_t>(nodes);
      }
    }
    else if (tag == "mode") {
      in >> p.mode;
      if (p.mode == "all") {
        p.limit = static_cast<std::uint64_t>(read_int(in));
      }
    }
    else if (tag == "slice") {
      p.slice = static_cast<std::uint64_t>(read_int(in));
    }
    else if (tag == "time") {
      p.timed = true;
    }
    else {
      throw std::invalid_argument("unknown line " + tag);
    }
  }

  void print_values(std::string&                     out,
                    char                             tag,
                    const std::vector<std::int64_t>& values)
  {
    out += tag;
    for (const std::int64_t v : values) {
      out += ' ';
      out += std::to_string(v);
    }
    out += '\n';
  }

  csp::result sliced_solve(const problem& p)
  {
    csp::searcher s {p.m, p.options};
    while (!s.finished()) {
      (void)s.run(p.slice);
    }
    return s.best();
  }

  csp::enumeration sliced_all(const problem& p)
  {
    csp::searcher    s {p.m, p.options, csp::search_goal::enumerate};
    csp::enumeration e;
    while (!s.finished()) {
      if (s.next_solution(p.slice) == csp::status::satisfiable) {
        e.solutions.push_back(s.solution());
      }
    }
    e.exhausted = s.exhausted();
    return e;
  }

  std::string run(problem& p)
  {
    std::string out;
    const auto  start {std::chrono::steady_clock::now()};
    if (p.mode == "root") {
      const auto domains {csp::propagate(p.m)};
      if (!domains) {
        out += "s UNSAT\n";
      }
      else {
        for (const auto& d : *domains) {
          print_values(out, 'd', d);
        }
      }
    }
    else if (p.mode == "all") {
      p.options.max_solutions = p.limit;
      const csp::enumeration e {p.slice == 0 ? csp::solve_all(p.m, p.options) : sliced_all(p)};
      out += "n " + std::to_string(e.solutions.size()) + (e.exhausted ? " 1\n" : " 0\n");
      for (const auto& s : e.solutions) {
        print_values(out, 'v', s);
      }
    }
    else {
      const csp::result r {p.slice == 0 ? csp::solve(p.m, p.options) : sliced_solve(p)};
      switch (r.status) {
        case csp::status::satisfiable:
          out += "s SAT\n";
          break;
        case csp::status::unsatisfiable:
          out += "s UNSAT\n";
          break;
        case csp::status::unknown:
          out += "s UNKNOWN\n";
          break;
        default:
          out += "s OPTIMAL\n";
          break;
      }
      if (r.status == csp::status::satisfiable || r.status == csp::status::optimal) { // values may be empty
        print_values(out, 'v', r.values);
        if (p.m.has_objective()) {
          out += "o " + std::to_string(r.objective) + "\n";
        }
      }
    }
    if (p.timed) {
      const std::chrono::duration<double> elapsed {std::chrono::steady_clock::now() - start};
      out += "t " + std::to_string(elapsed.count()) + "\n";
    }
    return out;
  }
} // namespace

int main()
{
  std::ios::sync_with_stdio(false);
  std::string line;
  std::string error;
  problem     p;
  while (std::getline(std::cin, line)) {
    if (line == "e") {
      std::string out;
      if (error.empty()) {
        try {
          out = run(p);
        } catch (const std::exception& ex) {
          out = std::string {"x "} + ex.what() + "\n";
        }
      }
      else {
        out = "x " + error + "\n";
      }
      out += "e\n";
      std::fwrite(out.data(), 1, out.size(), stdout);
      std::fflush(stdout);
      p = problem {};
      error.clear();
      continue;
    }
    if (!error.empty()) {
      continue;
    }
    try {
      parse_line(p, line);
    } catch (const std::exception& ex) {
      error = ex.what();
    }
  }
  return 0;
}

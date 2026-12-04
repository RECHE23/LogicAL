// The logic layer's fuzz driver: reads one problem per line on standard input and writes one answer line per problem
// on standard output, for fuzz/logic.py to compare with SWI-Prolog, a naive Datalog fixpoint, a reference unifier,
// truth tables and PySAT.
//
// The two texts of a problem are separated by ` @@ `. Programs, goals and terms are in Prolog syntax on one line. A
// line that does not parse prints `parse-error`; an exception the library throws on valid syntax prints `error`.
//
//   sld INF SOL OCC <program> @@ <goal>
//        Runs the goal with at most INF inferences and SOL answers, the occurs check on when OCC is 1. Prints the
//        status (exhausted, solution_limit, inference_limit, error), then each answer (`X = a, Y = [b|_0]`, or
//        `true`), every field separated by a tab.
//   sldx STEP INF SOL OCC <program> @@ <goal>
//        As `sld`, the answers asked for with structured terms and in calls of at most STEP inferences each, the
//        search resumed after each pause: the line must be the same as `sld`'s. Prints `structured-mismatch` when an
//        answer's terms do not print as its text.
//   unify <t1> @@ <t2>
//        `fail`, or the term `u(t1, t2)` under the most general unifier (occurs check on), free variables written
//        `_0`, `_1`, … in order of first occurrence.
//   match <pattern> @@ <target>    `yes` or `no`: whether the target is an instance of the pattern (one-way).
//   variant <a> @@ <b>             `yes` or `no`: whether the two are equal up to renaming.
//   datalog <program> @@ <query>
//        `ok`, then each answer tuple (values separated by blanks), every field separated by a tab; or `error`.
//   datalog_rounds R <program> @@ <query>
//        As `datalog`, the model computed R rounds at a time: the line must be the same as `datalog`'s.
//   datalog_timed <program> @@ <name> <arity>
//        The number of tuples of relation name/arity and the seconds taken to read the program, compute its model and
//        list the relation's tuples, sorted and written (for the comparative benchmark).
//   prop <formula>
//        `V`, `NNF`, `SIMPLIFIED`, `CNF`, `TSEITIN`, separated by tabs: V the variables in index order
//        (blank-separated), the negation normal form and the simplified formula as text, then each CNF as
//        `n k c1;c2;…;ck` (n variables, k clauses, each clause its literals separated by blanks, possibly none); the
//        CNF by distribution is `too-large` past 4096 clauses.
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/logic/logic.hpp>

namespace {
  using namespace logical::logic;

  constexpr std::string_view separator {" @@ "};

  //! \brief Splits `rest` at the first ` @@ `; false when there is none.
  bool split(std::string_view  rest,
             std::string_view& left,
             std::string_view& right)
  {
    if (rest.starts_with(separator.substr(1))) { // an empty first text, its blank already skipped
      left  = {};
      right = rest.substr(separator.size() - 1);
      return true;
    }
    const std::size_t at {rest.find(separator)};
    if (at == std::string_view::npos) {
      return false;
    }
    left  = rest.substr(0, at);
    right = rest.substr(at + separator.size());
    return true;
  }

  std::string status_name(sld_status s)
  {
    switch (s) {
      case sld_status::exhausted:
        return "exhausted";
      case sld_status::solution_limit:
        return "solution_limit";
      case sld_status::inference_limit:
        return "inference_limit";
      case sld_status::paused:
        return "paused";
      case sld_status::error:
        return "error";
      default:
        return "running";
    }
  }

  std::string encode(const cnf& c)
  {
    std::string out {std::to_string(c.variable_count) + " " + std::to_string(c.clauses.size()) + " "};
    for (std::size_t k {0}; k < c.clauses.size(); ++k) {
      if (k != 0) {
        out += ';';
      }
      for (std::size_t i {0}; i < c.clauses[k].size(); ++i) {
        out += (i == 0 ? "" : " ") + std::to_string(c.clauses[k][i]);
      }
    }
    return out;
  }

  std::string sld(std::string_view rest,
                  std::size_t      step)
  {
    std::size_t       inferences {0};
    std::size_t       solutions  {0};
    int               occurs     {0};
    int               consumed   {0};
    const std::string head       {rest.substr(0, std::min<std::size_t>(rest.size(), 64))};
    if (std::sscanf(head.c_str(), "%zu %zu %d %n", &inferences, &solutions, &occurs, &consumed) != 3) {
      return "parse-error";
    }
    std::string_view text;
    std::string_view goal;
    if (!split(rest.substr(static_cast<std::size_t>(consumed)), text, goal)) {
      return "parse-error";
    }
    const program     p       {text};
    const sld_options options {.max_inferences = inferences,
                               .max_solutions  = solutions,
                               .occurs_check   = occurs != 0,
                               .structured     = step != 0};
    if (step == 0) {
      const sld_result r   {p.solve(goal, options)};
      std::string      out {status_name(r.status)};
      for (const sld_answer& a : r.answers) {
        out += '\t';
        out += a.to_string();
      }
      return out;
    }
    sld_engine  engine {p, goal, options};
    std::string answers;
    while (true) {
      const std::optional<sld_answer> a {engine.next(step)};
      if (a) {
        for (std::size_t k {0}; k < a->bindings.size(); ++k) {
          if (a->structured->store.to_string(a->structured->values[k]) != a->bindings[k].value) {
            return "structured-mismatch";
          }
        }
        answers += '\t';
        answers += a->to_string();
        continue;
      }
      if (engine.status() != sld_status::paused) {
        return status_name(engine.status()) + answers;
      }
    }
  }

  std::string two_terms(std::string_view command,
                        std::string_view rest)
  {
    std::string_view a;
    std::string_view b;
    if (!split(rest, a, b)) {
      return "parse-error";
    }
    term_store    s;
    const term_id pair {parse_term(s, "u(" + std::string {a} + ", " + std::string {b} + ")").term};
    const term_id x    {s.arg(pair, 0)};
    const term_id y    {s.arg(pair, 1)};
    if (command == "match") {
      return match(s, x, y) ? "yes" : "no";
    }
    if (command == "variant") {
      return variant(s, x, y) ? "yes" : "no";
    }
    const auto mgu {unify(s, x, y)};
    if (!mgu) {
      return "fail";
    }
    std::vector<term_id> naming;
    return detail::write_term(s, apply(s, *mgu, pair), nullptr, &naming);
  }

  std::string run_datalog(std::string_view rest,
                          std::size_t      rounds)
  {
    std::string_view text;
    std::string_view goal;
    if (!split(rest, text, goal)) {
      return "parse-error";
    }
    datalog d {text};
    if (rounds != 0) {
      while (!d.evaluate(rounds)) {}
    }
    std::string out {"ok"};
    for (const datalog::tuple& t : d.query(goal)) {
      out += '\t';
      for (std::size_t k {0}; k < t.size(); ++k) {
        out += (k == 0 ? "" : " ") + t[k];
      }
    }
    return out;
  }

  std::string datalog_timed(std::string_view rest)
  {
    std::string_view text;
    std::string_view relation;
    if (!split(rest, text, relation)) {
      return "parse-error";
    }
    const std::size_t                   space {relation.rfind(' ')};
    const auto                          start {std::chrono::steady_clock::now()};
    datalog                             d     {text};
    const std::size_t                   count {d.facts(relation.substr(0, space), std::stoul(std::string {relation.substr(space + 1)})).size()};
    const std::chrono::duration<double> spent {std::chrono::steady_clock::now() - start};
    return std::to_string(count) + " " + std::to_string(spent.count());
  }

  //! \brief The unsigned integer that starts `rest`, and the rest after it and a blank; false when there is none.
  bool leading_count(std::string_view& rest,
                     std::size_t&      value)
  {
    const std::size_t space {rest.find(' ')};
    if (space == 0 || space == std::string_view::npos) {
      return false;
    }
    value = 0;
    for (const char c : rest.substr(0, space)) {
      if (c < '0' || c > '9') {
        return false;
      }
      value = (value * 10) + static_cast<std::size_t>(c - '0');
    }
    rest = rest.substr(space + 1);
    return true;
  }

  std::string prop(std::string_view rest)
  {
    const formula f {formula::parse(rest)};
    std::string   vars;
    for (std::size_t i {0}; i < f.variable_count(); ++i) {
      vars += (i == 0 ? "" : " ") + f.variable_name(i);
    }
    std::string distributed {"too-large"};
    try {
      distributed = encode(f.to_cnf(4096));
    } catch (const std::length_error&) {}
    return vars + '\t' + f.nnf().to_string() + '\t' + f.simplify().to_string() + '\t' + distributed + '\t'
           + encode(f.tseitin());
  }

  std::string answer(std::string_view line)
  {
    const std::size_t      space   {line.find(' ')};
    const std::string_view command {line.substr(0, space)};
    const std::string_view rest    {space == std::string_view::npos ? std::string_view {} : line.substr(space + 1)};
    if (command == "sld") {
      return sld(rest, 0);
    }
    std::string_view tail  {rest};
    std::size_t      count {0};
    if (command == "sldx") {
      return leading_count(tail, count) && count != 0 ? sld(tail, count) : "parse-error";
    }
    if (command == "datalog_rounds") {
      return leading_count(tail, count) && count != 0 ? run_datalog(tail, count) : "parse-error";
    }
    if (command == "datalog_timed") {
      return datalog_timed(rest);
    }
    if (command == "unify" || command == "match" || command == "variant") {
      return two_terms(command, rest);
    }
    if (command == "datalog") {
      return run_datalog(rest, 0);
    }
    if (command == "prop") {
      return prop(rest);
    }
    return "parse-error";
  }
} // namespace

int main()
{
  std::ios::sync_with_stdio(false);
  std::string line;
  while (std::getline(std::cin, line)) {
    std::string out;
    try {
      out = answer(line);
    } catch (const parse_error&) {
      out = "parse-error";
    } catch (const std::exception&) {
      out = "error";
    }
    std::cout << out << '\n' << std::flush;
  }
  return 0;
}

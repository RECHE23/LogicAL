// The comparative-fuzzing driver of logical::sat: reads problems on standard input, solves them with
// logical::sat::solver, and writes the answers on standard output, for fuzz/sat.py and benchmarks/bench_sat_compare.py.
//
// Input: a sequence of problems, each made of
//
//   o <option>...        zero or more option lines: `proof` (record a DRAT proof), `luby` (Luby restarts),
//                        `modes`/`no-modes`, `vmtf`/`no-vmtf`, `randec`/`no-randec`, `tiers`/`no-tiers`,
//                        `budget <n>` (conflict budget of each solve), `time` (report each solve's time), and
//                        `via-cnf` (encodings written into a separate formula, see `=`)
//   p cnf <V> <C>        a DIMACS formula: the header and its C clauses (comment lines allowed)
//   s <lits> 0           zero or more commands, in order: solve under the assumptions <lits> (`s 0`: none) ...
//   + <lits> 0           ... or add a clause to the solver (incremental use) ...
//   = <kind> <k> <lits> 0  ... or add a cardinality encoding over <lits>: kind is one of amo-pairwise,
//                        amo-sequential, eo-pairwise, eo-sequential, at-most-k, at-least-k, exactly-k (k unused by the
//                        first four). With `o via-cnf`, the encodings go into one `cnf` that starts empty and is added
//                        to the solver at the first `s` or `+`; otherwise straight into the solver. Either sink may
//                        not yet know the variables of <lits> (e.g. under `p cnf 0 0`).
//   e                    the end of the problem
//
// A problem without an `s` command is solved once, without assumptions, at its `e`. Literals are DIMACS integers.
//
// Output, per solve:
//
//   s SATISFIABLE | s UNSATISFIABLE | s UNKNOWN
//   v <lit>... 0         after SATISFIABLE: the model, one literal per variable
//   k <lit>... 0         after UNSATISFIABLE: the failed-assumption core (`k 0` when the clauses alone are UNSAT)
//   t <seconds>          with `o time`: the time of the solve call
//
// and, per problem, with `o proof`: the DRAT proof, one `r <step>` line per step (`r d …` for a deletion), then `e`.
// A problem that fails to parse is answered `x <message>` then `e`.
#include <logical/sat/sat.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

  namespace sat = logical::sat;

  //! \brief The literals of a command line (`s …` or `+ …`), its leading tag and final 0 removed.
  std::vector<sat::literal> command_literals(std::string_view line)
  {
    std::vector<sat::literal> out;
    const std::string         body {line.substr(1)};
    std::size_t               pos  {0};
    while (pos < body.size()) {
      std::size_t     used  {0};
      const long long value {std::stoll(body.substr(pos), &used)};
      pos += used;
      if (value == 0) {
        break;
      }
      out.push_back(sat::literal::from_dimacs(value));
      while (pos < body.size() && body[pos] == ' ') {
        ++pos;
      }
    }
    return out;
  }

  void print_literals(std::string&                     out,
                      char                             tag,
                      const std::vector<sat::literal>& lits)
  {
    out += tag;
    for (const sat::literal l : lits) {
      out += ' ';
      out += std::to_string(l.to_dimacs());
    }
    out += " 0\n";
  }

  struct problem
  {
    sat::solver_options      options {};
    std::uint64_t            budget  {sat::unlimited};
    bool                     timed   {false};
    bool                     via_cnf {false};
    std::string              dimacs;
    std::vector<std::string> commands;
  };

  //! \brief Writes the encoding of an `=` command into `sink`.
  template <typename Sink>
  void encode(Sink&              sink,
              const std::string& command)
  {
    std::istringstream        in    {command.substr(1)};
    std::string               kind;
    std::size_t               k     {0};
    long long                 value {0};
    std::vector<sat::literal> lits;
    in >> kind >> k;
    while (in >> value && value != 0) {
      lits.push_back(sat::literal::from_dimacs(value));
    }
    if (kind == "amo-pairwise") {
      sat::at_most_one(sink, lits, sat::amo_encoding::pairwise);
    }
    else if (kind == "amo-sequential") {
      sat::at_most_one(sink, lits, sat::amo_encoding::sequential);
    }
    else if (kind == "eo-pairwise") {
      sat::exactly_one(sink, lits, sat::amo_encoding::pairwise);
    }
    else if (kind == "eo-sequential") {
      sat::exactly_one(sink, lits, sat::amo_encoding::sequential);
    }
    else if (kind == "at-most-k") {
      sat::at_most_k(sink, lits, k);
    }
    else if (kind == "at-least-k") {
      sat::at_least_k(sink, lits, k);
    }
    else if (kind == "exactly-k") {
      sat::exactly_k(sink, lits, k);
    }
    else {
      throw std::invalid_argument("unknown encoding " + kind);
    }
  }

  std::string run(const problem& p)
  {
    std::string              out;
    const sat::cnf           formula  {sat::parse_dimacs(p.dimacs)};
    sat::solver              solver   {formula, p.options};
    std::vector<std::string> commands {p.commands};
    if (commands.empty()) {
      commands.emplace_back("s 0");
    }
    sat::cnf pending;
    bool     flushed {!p.via_cnf};
    for (const std::string& command : commands) {
      if (command[0] == '=') {
        if (flushed) {
          encode(solver, command);
        }
        else {
          encode(pending, command);
        }
        continue;
      }
      if (!flushed) {
        solver.add_cnf(pending);
        flushed = true;
      }
      const std::vector<sat::literal> lits {command_literals(command)};
      if (command[0] == '+') {
        solver.add_clause(lits);
        continue;
      }
      const auto                          start  {std::chrono::steady_clock::now()};
      const sat::status                   answer {solver.solve(lits, p.budget)};
      const std::chrono::duration<double> spent  {std::chrono::steady_clock::now() - start};
      if (answer == sat::status::satisfiable) {
        out += "s SATISFIABLE\n";
        std::vector<sat::literal> model;
        for (std::uint32_t v {0}; v < solver.num_vars(); ++v) {
          model.push_back(sat::literal::make(v, !solver.model()[v]));
        }
        print_literals(out, 'v', model);
      }
      else if (answer == sat::status::unsatisfiable) {
        out += "s UNSATISFIABLE\n";
        print_literals(out, 'k', solver.core());
      }
      else {
        out += "s UNKNOWN\n";
      }
      if (p.timed) {
        out += "t " + std::to_string(spent.count()) + "\n";
      }
    }
    if (p.options.record_proof) {
      for (const sat::proof_step& step : solver.proof()) {
        out += step.deletion ? "r d" : "r";
        for (const sat::literal l : step.literals) {
          out += ' ';
          out += std::to_string(l.to_dimacs());
        }
        out += " 0\n";
      }
    }
    return out;
  }
} // namespace

int main()
{
  std::ios::sync_with_stdio(false);
  problem     current;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) {
      continue;
    }
    if (line[0] == 'o') {
      const std::string_view option {std::string_view {line}.substr(2)};
      if (option == "proof") {
        current.options.record_proof = true;
      }
      else if (option == "luby") {
        current.options.restarts = sat::restart_policy::luby;
      }
      else if (option == "preprocess") {
        current.options.preprocess = true;
      }
      else if (option == "inprocess") {
        current.options.inprocess = true;
      }
      else if (option == "modes") {
        current.options.modes         = true;
        current.options.mode_interval = 16; // short segments, so that the small fuzz formulas switch modes
      }
      else if (option == "no-modes") {
        current.options.modes = false;
      }
      else if (option == "vmtf") {
        current.options.vmtf = true;
      }
      else if (option == "no-vmtf") {
        current.options.vmtf = false;
      }
      else if (option == "randec") {
        current.options.randec = true;
      }
      else if (option == "no-randec") {
        current.options.randec = false;
      }
      else if (option == "tiers") {
        current.options.tiers = true;
      }
      else if (option == "no-tiers") {
        current.options.tiers = false;
      }
      else if (option == "congruence") {
        current.options.congruence = true;
      }
      else if (option == "no-congruence") {
        current.options.congruence = false;
      }
      else if (option == "walk") {
        current.options.walk = true;
      }
      else if (option == "no-walk") {
        current.options.walk = false;
      }
      else if (option == "via-cnf") {
        current.via_cnf = true;
      }
      else if (option == "time") {
        current.timed = true;
      }
      else if (option.starts_with("budget ")) {
        current.budget = std::stoull(std::string {option.substr(7)});
      }
      continue;
    }
    if (line[0] == 's' || line[0] == '+' || line[0] == '=') {
      current.commands.push_back(line);
      continue;
    }
    if (line[0] == 'e') {
      std::string answer;
      try {
        answer = run(current);
      } catch (const std::exception& error) {
        answer = std::string {"x "} + error.what() + "\n";
      }
      answer += "e\n";
      std::fwrite(answer.data(), 1, answer.size(), stdout);
      std::fflush(stdout);
      current = problem {};
      continue;
    }
    current.dimacs += line;
    current.dimacs += '\n';
  }
  return 0;
}

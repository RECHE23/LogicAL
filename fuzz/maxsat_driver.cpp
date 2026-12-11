// Comparative MaxSAT driver. A problem is `o stratify exhaust am1 am1_budget trim minimise budget`, then WCNF and
// `e`.
#include <logical/sat/sat.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
  namespace sat = logical::sat;

  struct problem
  {
    sat::maxsat_options options {};
    std::string         text;
  };

  std::string run(const problem& p)
  {
    const sat::wcnf          formula {sat::parse_wcnf(p.text)};
    sat::maxsat_solver       solver  {formula, p.options};
    const sat::maxsat_status answer  {solver.solve()};
    std::string              out;
    switch (answer) {
      case sat::maxsat_status::optimal: out     = "s OPTIMAL\n"; break;
      case sat::maxsat_status::satisfiable: out = "s SAT\n"; break;
      case sat::maxsat_status::unsatisfiable: return "s UNSAT\n";
      case sat::maxsat_status::unknown: return "s UNKNOWN\n";
    }
    out += "o " + std::to_string(solver.cost()) + "\n";
    out += "v";
    for (std::size_t v {0}; v < solver.model().size(); ++v) {
      out += ' ';
      out += std::to_string(solver.model()[v] ? static_cast<long long>(v + 1)
                                             : -static_cast<long long>(v + 1));
    }
    out += " 0\n";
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
    if (line.starts_with("o ")) {
      std::istringstream in             {line.substr(2)};
      int                stratification {1};
      int                exhaustion     {1};
      int                am1            {1};
      std::uint64_t      am1_budget     {10000000};
      std::size_t        trim           {5};
      int                minimisation   {1};
      std::uint64_t      budget         {1000};
      in >> stratification >> exhaustion >> am1 >> am1_budget >> trim >> minimisation >> budget;
      current.options.stratification  = stratification != 0;
      current.options.exhaustion      = exhaustion != 0;
      current.options.am1             = am1 != 0;
      current.options.am1_budget      = am1_budget;
      current.options.trim            = trim;
      current.options.minimisation    = minimisation != 0;
      current.options.minimise_budget = budget;
      continue;
    }
    if (line == "e") {
      std::string answer;
      try {
        answer = run(current);
      } catch (const std::exception& error) {
        answer = std::string {"x "} + error.what() + "\n";
      }
      answer += "e\n";
      (void)std::fwrite(answer.data(), 1, answer.size(), stdout);
      (void)std::fflush(stdout);
      current = problem {};
      continue;
    }
    current.text += line;
    current.text += '\n';
  }
  return 0;
}

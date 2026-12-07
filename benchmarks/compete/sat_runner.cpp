// Native SAT runner for LogicAL's CDCL solver: reads a DIMACS CNF file, solves it, optionally writes the satisfying
// assignment to a file for independent certificate verification, and prints one JSON line:
//   {"tool":"logical","instance":...,"answer":...,"seconds":...,"peak_rss_kb":...}
//
// Usage:
//   sat_runner <file.cnf> [--model-out <path>] [--luby] [--simplify] [--instance <name>]
//                        [--modes] [--no-modes] [--tiers] [--no-tiers] [--mode-interval <n>] [--no-vivify]
#include "common.hpp"

#include <logical/sat/sat.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  namespace sat     = logical::sat;
  namespace compete = logical::compete;

  void write_model_file(const std::string&      path,
                        const sat::solver&      solver)
  {
    std::ofstream out {path, std::ios::out | std::ios::trunc};
    if (!out) {
      throw std::runtime_error("cannot open model output file: " + path);
    }
    out << "v";
    const auto& model {solver.model()};
    for (std::uint32_t v {0}; v < solver.num_vars(); ++v) {
      const sat::literal lit {sat::literal::make(v, !model[v])};
      out << ' ' << lit.to_dimacs();
    }
    out << " 0\n";
  }
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 2) {
    (void)std::fprintf(stderr,
                       "usage: sat_runner <file.cnf> [--model-out <path>] [--luby] [--simplify] [--instance <name>]\n"
                       "                  [--modes|--no-modes] [--tiers|--no-tiers] [--mode-interval <n>] [--no-vivify]\n");
    return 2;
  }
  const std::string   cnf_path {argv[1]};
  std::string         instance {compete::base_name(cnf_path)};
  std::string         model_out;
  sat::solver_options options  {};

  for (int i {2}; i < argc; ++i) {
    const std::string_view arg {argv[i]};
    if (arg == "--model-out" && i + 1 < argc) {
      model_out = argv[++i];
    }
    else if (arg == "--instance" && i + 1 < argc) {
      instance = argv[++i];
    }
    else if (arg == "--luby") {
      options.restarts = sat::restart_policy::luby;
    }
    else if (arg == "--modes") {
      options.modes = true;
    }
    else if (arg == "--no-modes") {
      options.modes = false;
    }
    else if (arg == "--tiers") {
      options.tiers = true;
    }
    else if (arg == "--no-tiers") {
      options.tiers = false;
    }
    else if (arg == "--mode-interval" && i + 1 < argc) {
      options.mode_interval = std::stoull(argv[++i]);
    }
    else if (arg == "--simplify") {
      options.preprocess = true;
      options.inprocess  = true;
      options.probe      = true;
      options.subsume    = true;
      options.eliminate  = true;
      options.vivify     = true;
    }
    else if (arg == "--no-preprocess") {
      options.preprocess = false;
    }
    else if (arg == "--no-inprocess") {
      options.inprocess = false;
    }
    else if (arg == "--no-probe") {
      options.probe = false;
    }
    else if (arg == "--no-subsume") {
      options.subsume = false;
    }
    else if (arg == "--no-eliminate") {
      options.eliminate = false;
    }
    else if (arg == "--no-vivify") {
      options.vivify = false;
    }
    else {
      (void)std::fprintf(stderr, "sat_runner: unknown or incomplete option '%s'\n", argv[i]);
      return 2;
    }
  }

  try {
    const auto                          t_start   {std::chrono::steady_clock::now()};
    const std::string                   text      {compete::read_file_text(cnf_path)};
    const sat::cnf                      formula   {sat::parse_dimacs(text)};
    sat::solver                         solver    {formula, options};
    const auto                          t_solve_0 {std::chrono::steady_clock::now()};
    const sat::status                   status    {solver.solve()};
    const auto                          t_end     {std::chrono::steady_clock::now()};
    const std::chrono::duration<double> total_s   {t_end - t_start};
    const std::chrono::duration<double> solve_s   {t_end - t_solve_0};

    std::string_view answer                       {"UNKNOWN"};
    if (status == sat::status::satisfiable) {
      answer = "SAT";
      if (!model_out.empty()) {
        write_model_file(model_out, solver);
      }
    }
    else if (status == sat::status::unsatisfiable) {
      answer = "UNSAT";
    }

    const sat::statistics& stats {solver.stats()};
    compete::emit_json_line(
      "logical",
      instance,
      answer,
      total_s.count(),
      compete::peak_rss_kb(),
    {
      {"solve_seconds", compete::json_double(solve_s.count())},
      {"vars", std::to_string(formula.num_vars())},
      {"clauses", std::to_string(formula.num_clauses())},
      {"conflicts", std::to_string(stats.conflicts)},
      {"decisions", std::to_string(stats.decisions)},
      {"propagations", std::to_string(stats.propagations)},
      {"probed_units", std::to_string(stats.probed_units)},
      {"subsumed_clauses", std::to_string(stats.subsumed_clauses)},
      {"strengthened_clauses", std::to_string(stats.strengthened_clauses)},
      {"eliminated_vars", std::to_string(stats.eliminated_vars)},
      {"vivified_clauses", std::to_string(stats.vivified_clauses)},
      {"mode_switches", std::to_string(stats.mode_switches)},
      {"rephases", std::to_string(stats.rephases)},
    });
    return 0;
  } catch (const std::exception& err) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

// Native SAT runner for LogicAL's CDCL solver: reads a DIMACS CNF file, solves it, optionally writes the satisfying
// assignment to a file for independent certificate verification, and prints one JSON line:
//   {"tool":"logical","instance":...,"answer":...,"seconds":...,"peak_rss_kb":...}
//
// Usage:
//   sat_runner <file.cnf> [--model-out <path>] [--luby] [--simplify] [--instance <name>] [-t <ms>]
//                        [--modes] [--no-modes] [--tiers] [--no-tiers] [--mode-interval <n>]
//                        [--vmtf] [--no-vmtf] [--no-randec] [--no-substitute] [--no-congruence] [--no-gates] [--no-vivify] [--no-walk]
//                        [--threads <n>]   (n > 1: a parallel portfolio of n solvers sharing learnt clauses)
#include "common.hpp"

#include <logical/sat/portfolio.hpp>
#include <logical/sat/sat.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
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
                       "                  [--modes|--no-modes] [--tiers|--no-tiers] [--mode-interval <n>]\n"
                       "                  [--vmtf] [--no-vmtf] [--no-randec] [--no-substitute] [--no-congruence] [--no-gates] [--no-vivify] [--no-walk]\n"
                       "                  [--threads <n>]\n");
    return 2;
  }
  const std::string   cnf_path {argv[1]};
  std::string         instance {compete::base_name(cnf_path)};
  std::string         model_out;
  sat::solver_options options  {};
  std::uint64_t       limit_ms {0};
  std::size_t         threads  {1};

  for (int i {2}; i < argc; ++i) {
    const std::string_view arg {argv[i]};
    if (arg == "--model-out" && i + 1 < argc) {
      model_out = argv[++i];
    }
    else if (arg == "--instance" && i + 1 < argc) {
      instance = argv[++i];
    }
    else if ((arg == "-t" || arg == "--time-limit") && i + 1 < argc) {
      limit_ms = std::stoull(argv[++i]);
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
    else if (arg == "--vmtf") {
      options.vmtf = true;
    }
    else if (arg == "--no-vmtf") {
      options.vmtf = false;
    }
    else if (arg == "--no-randec") {
      options.randec = false;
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
    else if (arg == "--no-substitute") {
      options.substitute = false;
    }
    else if (arg == "--no-congruence") {
      options.congruence = false;
    }
    else if (arg == "--no-subsume") {
      options.subsume = false;
    }
    else if (arg == "--no-eliminate") {
      options.eliminate = false;
    }
    else if (arg == "--no-gates") {
      options.gates = false;
    }
    else if (arg == "--no-vivify") {
      options.vivify = false;
    }
    else if (arg == "--no-walk") {
      options.walk = false;
    }
    else if (arg == "--threads" && i + 1 < argc) {
      threads = std::stoull(argv[++i]);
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
    // One solver, or with --threads n > 1 a portfolio whose answering member is reported.
    std::optional<sat::solver>          single;
    std::unique_ptr<sat::portfolio>     parallel;
    if (threads > 1U) {
      sat::portfolio_options portfolio_options {};
      portfolio_options.threads = threads;
      portfolio_options.base    = options;
      parallel                  = std::make_unique<sat::portfolio>(formula, portfolio_options);
    }
    else {
      single.emplace(formula, options);
    }
    const auto                          t_solve_0 {std::chrono::steady_clock::now()};
    // With a time limit, a watchdog thread raises the stop flag at the deadline: the solver returns `unknown` and the
    // statistics of the interrupted run are still reported.
    std::atomic<bool>       stop {false};
    std::mutex              lock;
    std::condition_variable wake;
    bool                    done {false};
    std::thread             watchdog;
    if (limit_ms > 0U) {
      watchdog = std::thread {[&] {
                                std::unique_lock<std::mutex> guard {lock};
                                if (!wake.wait_until(guard, t_start + std::chrono::milliseconds(limit_ms), [&] { return done; })) {
                                  stop.store(true);
                                }
                              }};
    }
    const sat::status status    {parallel ? parallel->solve({}, sat::unlimited, &stop)
                                       : single->solve({}, sat::unlimited, &stop)};
    const sat::solver& solver   {parallel ? parallel->member(parallel->winner()) : *single};
    std::uint64_t      exported {0};
    std::uint64_t      imported {0};
    for (std::size_t k {0}; parallel && k < parallel->size(); ++k) {
      exported += parallel->member(k).stats().exported_clauses;
      imported += parallel->member(k).stats().imported_clauses;
    }
    if (watchdog.joinable()) {
      {
        const std::scoped_lock guard {lock};
        done = true;
      }
      wake.notify_one();
      watchdog.join();
    }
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
      {"random_decisions", std::to_string(stats.random_decisions)},
      {"random_sequences", std::to_string(stats.random_sequences)},
      {"propagations", std::to_string(stats.propagations)},
      {"search_ticks", std::to_string(stats.search_ticks)},
      {"probed_units", std::to_string(stats.probed_units)},
      {"subsumed_clauses", std::to_string(stats.subsumed_clauses)},
      {"strengthened_clauses", std::to_string(stats.strengthened_clauses)},
      {"eliminated_vars", std::to_string(stats.eliminated_vars)},
      {"substituted_vars", std::to_string(stats.substituted_vars)},
      {"congruent_vars", std::to_string(stats.congruent_vars)},
      {"congruence_gates", std::to_string(stats.congruence_gates)},
      {"congruence_and_gates", std::to_string(stats.congruence_and_gates)},
      {"congruence_xor_gates", std::to_string(stats.congruence_xor_gates)},
      {"congruence_ite_gates", std::to_string(stats.congruence_ite_gates)},
      {"congruence_ticks", std::to_string(stats.congruence_ticks)},
      {"gate_eliminated_vars", std::to_string(stats.gate_eliminated_vars)},
      {"vivified_clauses", std::to_string(stats.vivified_clauses)},
      {"mode_switches", std::to_string(stats.mode_switches)},
      {"rephases", std::to_string(stats.rephases)},
      {"walks", std::to_string(stats.walks)},
      {"walk_flips", std::to_string(stats.walk_flips)},
      {"walk_warmup_props", std::to_string(stats.walk_warmup_props)},
      {"threads", std::to_string(parallel ? parallel->size() : std::size_t {1})},
      {"winner", std::to_string(parallel ? parallel->winner() : std::size_t {0})},
      {"exported_clauses", std::to_string(exported)},
      {"imported_clauses", std::to_string(imported)},
    });
    return 0;
  } catch (const std::exception& err) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

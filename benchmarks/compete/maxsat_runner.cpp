// Weighted partial MaxSAT runner: reads a MaxSAT-Evaluation WCNF and writes one competition JSON line.
#include "common.hpp"

#include <logical/sat/sat.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace {
  namespace sat     = logical::sat;
  namespace compete = logical::compete;
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 2) {
    (void)std::fprintf(stderr, "usage: maxsat_runner <file.wcnf> [-t <ms>] [--instance <name>]\n");
    return 2;
  }
  const std::string path     {argv[1]};
  std::string       instance {compete::base_name(path)};
  std::uint64_t     limit_ms {0};
  for (int i {2}; i < argc; ++i) {
    const std::string_view arg {argv[i]};
    if ((arg == "-t" || arg == "--time-limit") && i + 1 < argc) {
      limit_ms = std::stoull(argv[++i]);
    }
    else if (arg == "--instance" && i + 1 < argc) {
      instance = argv[++i];
    }
    else {
      (void)std::fprintf(stderr, "maxsat_runner: unknown or incomplete option '%s'\n", argv[i]);
      return 2;
    }
  }
  try {
    const auto              t_start {std::chrono::steady_clock::now()};
    const std::string       text    {compete::read_file_text(path)};
    const sat::wcnf         formula {sat::parse_wcnf(text)};
    sat::maxsat_solver      solver  {formula};
    std::atomic<bool>       stop    {false};
    std::mutex              lock;
    std::condition_variable wake;
    bool                    done {false};
    std::thread             watchdog;
    if (limit_ms != 0) {
      watchdog = std::thread {[&] {
                                std::unique_lock<std::mutex> guard {lock};
                                if (!wake.wait_until(guard, t_start + std::chrono::milliseconds(limit_ms),
                                                     [&] { return done; })) {
                                  stop.store(true);
                                }
                              }};
    }
    const auto               t_solve {std::chrono::steady_clock::now()};
    const sat::maxsat_status status  {solver.solve(sat::unlimited, &stop)};
    if (watchdog.joinable()) {
      {
        const std::scoped_lock guard {lock};
        done = true;
      }
      wake.notify_one();
      watchdog.join();
    }
    const auto                          end           {std::chrono::steady_clock::now()};
    const std::chrono::duration<double> seconds       {end - t_start};
    const std::chrono::duration<double> solve_seconds {end - t_solve};
    std::string_view                    answer        {"UNKNOWN"};
    switch (status) {
      case sat::maxsat_status::optimal: answer       = "OPTIMAL"; break;
      case sat::maxsat_status::satisfiable: answer   = "SAT"; break;
      case sat::maxsat_status::unsatisfiable: answer = "UNSAT"; break;
      case sat::maxsat_status::unknown: break;
    }
    const sat::maxsat_statistics& stats {solver.stats()};
    compete::emit_json_line(
      "logical",
      instance,
      answer,
      seconds.count(),
      compete::peak_rss_kb(),
    {
      {"solve_seconds", compete::json_double(solve_seconds.count())},
      {"cost", status == sat::maxsat_status::unsatisfiable || status == sat::maxsat_status::unknown
                ? "null"
                : std::to_string(solver.cost())},
      {"lower_bound", std::to_string(solver.lower_bound())},
      {"variables", std::to_string(formula.num_vars())},
      {"hard", std::to_string(formula.hard().size())},
      {"soft", std::to_string(formula.soft().size())},
      {"sat_calls", std::to_string(stats.sat_calls)},
      {"sat_conflicts", std::to_string(stats.sat_conflicts)},
      {"cores", std::to_string(stats.cores)},
      {"core_literals", std::to_string(stats.core_literals)},
      {"largest_core", std::to_string(stats.largest_core)},
      {"minimised_cores", std::to_string(stats.minimised_cores)},
      {"exhaustion_steps", std::to_string(stats.exhaustion_steps)},
      {"hardened", std::to_string(stats.hardened)},
      {"strata", std::to_string(stats.strata)},
      {"am1_constraints", std::to_string(stats.am1_constraints)},
      {"am1_literals", std::to_string(stats.am1_literals)},
    });
    return 0;
  } catch (const std::exception& error) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + error.what(), 0.0,
                            compete::peak_rss_kb());
    return 1;
  }
}

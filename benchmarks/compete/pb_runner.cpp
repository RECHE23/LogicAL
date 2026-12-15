// Pseudo-Boolean competition runner: decides an OPB instance (its objective is ignored for now) and checks the
// model it finds.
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
    (void)std::fprintf(stderr, "usage: pb_runner <file.opb> [-t <ms>] [--instance <name>] [--encode | --native]\n");
    return 2;
  }
  const std::string        path     {argv[1]};
  std::string              instance {compete::base_name(path)};
  std::uint64_t            limit_ms {0};
  sat::pb_encoding_options options  {};
  for (int i {2}; i < argc; ++i) {
    const std::string_view arg {argv[i]};
    if ((arg == "-t" || arg == "--time-limit") && i + 1 < argc) {
      limit_ms = std::stoull(argv[++i]);
    }
    else if (arg == "--instance" && i + 1 < argc) {
      instance = argv[++i];
    }
    else if (arg == "--native") {
      options.native = true;
    }
    else if (arg == "--encode") {
      options.native = false;
    }
    else {
      (void)std::fprintf(stderr, "pb_runner: unknown or incomplete option '%s'\n", argv[i]);
      return 2;
    }
  }
  try {
    const auto              t_start {std::chrono::steady_clock::now()};
    const std::string       text    {compete::read_file_text(path)};
    const sat::pb_formula   formula {sat::parse_opb(text)};
    sat::pb_solver          solver  {formula, options};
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
    const sat::status answer {solver.solve(&stop)};
    if (watchdog.joinable()) {
      {
        const std::scoped_lock guard {lock};
        done = true;
      }
      wake.notify_one();
      watchdog.join();
    }
    const auto                          end     {std::chrono::steady_clock::now()};
    const std::chrono::duration<double> seconds {end - t_start};
    std::string_view                    result  {"UNKNOWN"};
    if (answer == sat::status::satisfiable) {
      // Every model is checked against the original constraints and products: a wrong one is reported, never
      // counted as solved.
      result = solver.check(solver.model()) ? "SATISFIABLE" : "WRONG_MODEL";
    }
    else if (answer == sat::status::unsatisfiable) {
      result = "UNSATISFIABLE";
    }
    const sat::pb_solver_statistics& stats {solver.stats()};
    compete::emit_json_line(
      "logical",
      instance,
      result,
      seconds.count(),
      compete::peak_rss_kb(),
    {
      {"objective_ignored", "true"},
      {"variables", std::to_string(stats.variables)},
      {"clauses", std::to_string(stats.clauses)},
      {"encodings", std::to_string(stats.encodings)},
      {"cardinality_encodings", std::to_string(stats.cardinality_encodings)},
      {"bdd_encodings", std::to_string(stats.bdd_encodings)},
      {"adder_encodings", std::to_string(stats.adder_encodings)},
      {"native_constraints", std::to_string(stats.native_constraints)},
      {"sat_conflicts", std::to_string(stats.sat_conflicts)},
      {"sat_decisions", std::to_string(stats.sat_decisions)},
      {"sat_propagations", std::to_string(stats.sat_propagations)},
      {"pb_propagations", std::to_string(stats.pb_propagations)},
      {"pb_conflicts", std::to_string(stats.pb_conflicts)},
    });
    return 0;
  } catch (const std::exception& error) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + error.what(), 0.0,
                            compete::peak_rss_kb());
    return 1;
  }
}

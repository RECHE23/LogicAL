// Pseudo-Boolean competition runner: decides an OPB instance, or minimises its objective when it has one (unless
// --decide), and checks the model it finds. Improving objective values go to stderr as `o <value> <seconds>`.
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
    (void)std::fprintf(stderr, "usage: pb_runner <file.opb> [-t <ms>] [--instance <name>] [--encode | --native] [--decide]\n"
                       "       [--strategy linear | core | hybrid]\n");
    return 2;
  }
  const std::string        path             {argv[1]};
  std::string              instance         {compete::base_name(path)};
  std::uint64_t            limit_ms         {0};
  sat::pb_encoding_options options          {};
  bool                     decide           {false};
  sat::pb_minimise_options minimise_options {};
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
    else if (arg == "--strategy" && i + 1 < argc) {
      const std::string_view name {argv[++i]};
      if (name == "linear") {
        minimise_options.strategy = sat::pb_strategy::linear;
      }
      else if (name == "core") {
        minimise_options.strategy = sat::pb_strategy::core_guided;
      }
      else if (name == "hybrid") {
        minimise_options.strategy = sat::pb_strategy::hybrid;
      }
      else {
        (void)std::fprintf(stderr, "pb_runner: unknown strategy '%s'\n", argv[i]);
        return 2;
      }
    }
    else if (arg == "--decide") {
      decide = true;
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
    const bool        optimise {!decide && !formula.objective.empty()};
    // The exact value of the current model in the file's terms (a `max:` objective is stored negated), also when
    // coefficients beyond 64 bits made the search use a scaled objective.
    const auto        reported = [&] {
                                   const sat::pb_int128 value {solver.exact_objective_value(solver.model())};
                                   return (formula.minimise ? value : -value).to_string();
                                 };
    const auto        on_model = [&](std::int64_t) {
                                   const std::chrono::duration<double> at {std::chrono::steady_clock::now() - t_start};
                                   (void)std::fprintf(stderr, "o %s %.3f\n", reported().c_str(), at.count());
                                 };
    const sat::status answer   {optimise ? solver.minimise(&stop, on_model, minimise_options) : solver.solve(&stop)};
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
      if (!solver.check(solver.model())) {
        result = "WRONG_MODEL";
      }
      else {
        result = solver.optimal() ? "OPTIMUM" : "SATISFIABLE";
      }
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
      {"objective", optimise && answer == sat::status::satisfiable
                      ? reported() : std::string {"none"}},
      {"improvements", std::to_string(stats.improvements)},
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

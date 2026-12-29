// Native FlatZinc CSP runner for LogicAL: reads a FlatZinc (.fzn) file, solves it with logical::csp, writes standard
// FlatZinc output on stdout (for `minizinc --solver logical`), and prints one JSON line on stderr for benchmarks:
//   {"tool":"logical","instance":...,"answer":...,"objective":...,"seconds":...,"peak_rss_kb":...}
//
// Usage:
//   csp_runner [options] <file.fzn>
// Options:
//   -a, --all-solutions          Enumerate all solutions (satisfaction) or print improving solutions (optimisation)
//   -t <ms>, --time-limit <ms>   Time limit in milliseconds (0 = unlimited)
//   -f, --free-search            Free search (the Challenge's FREE class): the variables of the model's search
//                                annotations go first, under the solver's own heuristics. Without -f, the search
//                                follows the annotations as written (the FD class: their variable and value orders,
//                                then the solver's own search on the variables they leave; with learning and
//                                restarts, which only cut subtrees without a solution, but no neighbourhood dives).
//   --ignore-search              Ignore the search annotations altogether
//   -p <n>, --parallel <n>       Solve with a portfolio of n searches on n threads, sharing the best objective
//                                (logical::csp::portfolio; default 1): with search annotations, one member follows
//                                them as written and the others search freely. Enumerating every solution stays
//                                sequential.
//   --instance <name>            Override instance name in stderr JSON
//   --heuristic <name>           Variable selection: first_fail | dom_wdeg | input_order (default: dom_wdeg)
//   --no-restarts                Disable Luby restarts
//   --no-lns                     No large neighbourhood search (by default an optimisation dives once it has a
//                                solution, up to a quarter of its failures: see logical::csp::solve_options::lns)
//   --lns-fails <n>              Failures of one neighbourhood dive (default: 300)
//   --seed <n>                   Seed of the random choices: neighbourhoods, random values (default: 0)
//   --restart-scale <n>          Failures per unit of the Luby sequence (default: 1000 with the model's search
//                                annotations, 100 without)
#include "common.hpp"

#include <logical/csp/csp.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
  namespace csp     = logical::csp;
  namespace compete = logical::compete;

  void write_stdout(std::string_view text)
  {
    if (!text.empty()) {
      (void)std::fwrite(text.data(), 1, text.size(), stdout);
    }
    (void)std::fflush(stdout);
  }

  void emit_json_stderr(std::string_view                                        instance,
                        std::string_view                                        answer,
                        bool                                                    has_objective,
                        std::int64_t                                            objective,
                        double                                                  seconds,
                        std::int64_t                                            rss_kb,
                        const std::vector<std::pair<std::string, std::string>>& extras = {})
  {
    std::string out;
    out.reserve(256);
    out += R"({"tool":"logical","instance":)";
    out += compete::json_string(instance);
    out += ",\"answer\":";
    out += compete::json_string(answer);
    out += ",\"objective\":";
    out += has_objective ? std::to_string(objective) : "null";
    out += ",\"seconds\":";
    out += compete::json_double(seconds);
    out += ",\"peak_rss_kb\":";
    out += std::to_string(rss_kb);
    for (const auto& [k, v] : extras) {
      out += ",";
      out += compete::json_string(k);
      out += ":";
      out += v;
    }
    out += "}\n";
    (void)std::fwrite(out.data(), 1, out.size(), stderr);
    (void)std::fflush(stderr);
  }
} // namespace

int main(int    argc,
         char** argv)
{
  std::string        fzn_path;
  std::string        instance;
  bool               all_solutions {false};
  bool               free_search   {false};
  bool               ignore_search {false};
  std::uint64_t      time_limit_ms {0};
  std::size_t        threads       {1};
  csp::solve_options options       {};
  options.variables     = csp::variable_selection::dom_wdeg;
  options.restarts      = true;
  options.restart_scale = 100;
  options.lns           = true; // better solutions where the proof times out; see CHANGELOG and BENCHMARKS.md
  bool scale_given {false};

  try {
    for (int i {1}; i < argc; ++i) {
      const std::string_view arg {argv[i]};
      if (arg == "-a" || arg == "--all-solutions") {
        all_solutions = true;
      }
      else if (arg == "-f" || arg == "--free-search") {
        free_search = true;
      }
      else if (arg == "--ignore-search") {
        ignore_search = true;
      }
      else if ((arg == "-p" || arg == "--parallel") && i + 1 < argc) {
        threads = static_cast<std::size_t>(std::max<std::uint64_t>(compete::parse_u64(argv[++i]), 1U));
      }
      else if ((arg == "-t" || arg == "--time-limit" || arg == "-time") && i + 1 < argc) {
        time_limit_ms = compete::parse_u64(argv[++i]);
      }
      else if (arg == "--instance" && i + 1 < argc) {
        instance = argv[++i];
      }
      else if (arg == "--heuristic" && i + 1 < argc) {
        const std::string_view h {argv[++i]};
        if (h == "first_fail") {
          options.variables = csp::variable_selection::first_fail;
        }
        else if (h == "dom_wdeg") {
          options.variables = csp::variable_selection::dom_wdeg;
        }
        else if (h == "input_order") {
          options.variables = csp::variable_selection::input_order;
        }
        else {
          (void)std::fprintf(stderr, "csp_runner: unknown heuristic '%s'\n", argv[i]);
          return 2;
        }
      }
      else if (arg == "--no-restarts") {
        options.restarts = false;
      }
      else if (arg == "--lns") { // the default, accepted for older scripts
        options.lns = true;
      }
      else if (arg == "--no-lns") {
        options.lns = false;
      }
      else if (arg == "--lns-fails" && i + 1 < argc) {
        options.lns_fails = compete::parse_u64(argv[++i]);
      }
      else if (arg == "--seed" && i + 1 < argc) {
        options.seed = compete::parse_u64(argv[++i]);
      }
      else if (arg == "--restart-scale" && i + 1 < argc) {
        options.restart_scale = compete::parse_u64(argv[++i]);
        scale_given           = true;
      }
      else if (!arg.empty() && arg[0] != '-' && fzn_path.empty()) {
        fzn_path = std::string {arg};
      }
      else {
        (void)std::fprintf(stderr, "csp_runner: unknown or incomplete option '%s'\n", argv[i]);
        return 2;
      }
    }
  } catch (const std::exception& err) {
    (void)std::fprintf(stderr, "csp_runner: invalid argument: %s\n", err.what());
    return 2;
  }

  if (fzn_path.empty()) {
    (void)std::fprintf(stderr, "usage: csp_runner [-a] [-t <ms>] [-f] [--instance <name>] <file.fzn>\n");
    return 2;
  }
  if (instance.empty()) {
    instance = compete::base_name(fzn_path);
  }

  try {
    const auto             t_start      {std::chrono::steady_clock::now()};
    const bool             has_timeout  {time_limit_ms > 0U};
    const auto             deadline     {t_start + std::chrono::milliseconds(time_limit_ms)};
    const std::string      text         {compete::read_file_text(fzn_path)};
    const csp::fzn_problem problem      {csp::parse_flatzinc(text)};
    // Free search: the annotations' variables first, under the solver's heuristics. Followed search: the
    // annotations as written, without dives (they would fix variables out of the annotations' order). Either way,
    // restarts are rarer with annotations (Luby unit of 1000 failures), so that their search has room to work; they
    // still rescue a search that goes astray, and with learning they only cut subtrees without a solution, so a
    // followed search finds the solutions it would find without them, in the same order.
    const bool annotated {!ignore_search && !problem.search_groups.empty()};
    if (annotated && !scale_given) {
      options.restart_scale = 1000;
    }
    csp::solve_options followed {options};
    if (annotated) {
      csp::branch_group primary;
      primary.variables = options.variables;
      primary.values    = options.values;
      for (const csp::branch_group& sg : problem.search_groups) {
        primary.vars.insert(primary.vars.end(), sg.vars.begin(), sg.vars.end());
      }
      options.branch_groups.push_back(std::move(primary));
      followed.branch_groups = problem.search_groups;
      followed.lns           = false;
    }
    if (!problem.decision_vars.empty()) {
      const csp::branch_group rest {
        .vars      = problem.decision_vars,
        .variables = options.variables,
        .values    = options.values,
      };
      options.branch_groups.push_back(rest);
      followed.branch_groups.push_back(rest);
    }
    const csp::solve_options& chosen       {annotated && !free_search ? followed : options}; // one search
    const auto                t_solve_0    {std::chrono::steady_clock::now()};
    // With a time limit, a watchdog raises `timed_out` at the deadline. The search polls it at every node, so it
    // stops within a node of the deadline rather than at the end of a slice (a slice of 1024 nodes took up to 5 s on
    // aircraft-disassembly). Destroyed first (declared last), the watchdog stops waiting once the search is over.
    std::atomic<bool>           timed_out {false};
    std::mutex                  watch_lock;
    std::condition_variable_any watch_wake;
    std::jthread                watchdog;
    if (has_timeout) {
      watchdog = std::jthread {[&](const std::stop_token& token) {
                                 std::unique_lock<std::mutex> guard {watch_lock};
                                 (void)watch_wake.wait_until(guard, token, deadline, [] { return false; });
                                 if (!token.stop_requested()) {
                                   timed_out.store(true);
                                 }
                               }};
    }

    constexpr std::uint64_t slice_nodes {1024};
    std::string_view        answer      {"UNKNOWN"};
    bool                    have_obj    {false};
    std::int64_t            obj_val     {0};
    csp::statistics         stats       {};

    // The end of a solve: the best solution unless already printed, the final status line, the JSON's fields.
    const auto finish {[&](const csp::result& r, bool printed) {
                         stats = r.stats;
                         if (r.status == csp::status::optimal || r.status == csp::status::satisfiable) {
                           if (!printed) {
                             write_stdout(csp::format_flatzinc_solution(problem, r.values));
                             write_stdout("----------\n");
                           }
                           if (r.status == csp::status::optimal) {
                             write_stdout("==========\n");
                             answer = "OPTIMAL";
                           }
                           else {
                             answer = "SAT";
                           }
                           if (problem.model.has_objective()) {
                             have_obj = true;
                             obj_val  = r.objective;
                           }
                         }
                         else if (r.status == csp::status::unsatisfiable) {
                           write_stdout("=====UNSATISFIABLE=====\n");
                           answer = "UNSAT";
                         }
                         else {
                           write_stdout("=====UNKNOWN=====\n");
                           answer = "UNKNOWN";
                         }
                       }};

    if (all_solutions && !problem.model.has_objective()) {
      csp::searcher s     {problem.model, chosen, csp::search_goal::enumerate};
      std::uint64_t count {0};
      while (!s.finished()) {
        const csp::status st {s.next_solution(has_timeout ? slice_nodes : csp::unlimited, &timed_out)};
        if (st == csp::status::satisfiable) {
          ++count;
          write_stdout(csp::format_flatzinc_solution(problem, s.solution()));
          write_stdout("----------\n");
        }
        if (has_timeout && std::chrono::steady_clock::now() >= deadline) {
          break;
        }
      }
      stats = s.stats();
      if (s.exhausted()) {
        if (count > 0U) {
          write_stdout("==========\n");
          answer = "SAT";
        }
        else {
          write_stdout("=====UNSATISFIABLE=====\n");
          answer = "UNSAT";
        }
      }
      else if (count > 0U) {
        answer = "SAT";
      }
      else {
        write_stdout("=====UNKNOWN=====\n");
        answer = "UNKNOWN";
      }
    }
    else if (threads > 1U) {
      // A portfolio: member 0 follows the annotations (when there are), the others search freely and vary their
      // options (logical::csp::portfolio). Each better solution is printed as soon as a member finds it; the timeout
      // raises the portfolio's stop flag.
      csp::portfolio_options popts;
      for (std::size_t k {0}; k < threads; ++k) {
        popts.members.push_back(k == 0U && annotated ? followed : csp::portfolio::member_options(options, k));
      }
      csp::portfolio    p       {problem.model, popts};
      bool              printed {false}; // the best so far is printed
      const csp::result r       {p.solve(&timed_out, [&](const csp::result& best) {
                                           printed = all_solutions;
                                           if (all_solutions) {
                                             write_stdout(csp::format_flatzinc_solution(problem, best.values));
                                             write_stdout("----------\n");
                                           }
                                         })};
      finish(r, printed);
    }
    else {
      csp::searcher s                 {problem.model, chosen, csp::search_goal::solve};
      std::uint64_t printed_solutions {0};
      if (!has_timeout && !all_solutions) {
        (void)s.run();
      }
      else {
        while (!s.finished()) {
          (void)s.run(slice_nodes, &timed_out, all_solutions);
          if (all_solutions && s.best().stats.solutions > printed_solutions) {
            write_stdout(csp::format_flatzinc_solution(problem, s.best().values));
            write_stdout("----------\n");
            printed_solutions = s.best().stats.solutions;
          }
          if (has_timeout && std::chrono::steady_clock::now() >= deadline) {
            break;
          }
        }
      }
      finish(s.best(), s.best().stats.solutions == printed_solutions);
    }

    const auto                          t_end   {std::chrono::steady_clock::now()};
    const std::chrono::duration<double> total_s {t_end - t_start};
    const std::chrono::duration<double> solve_s {t_end - t_solve_0};
    emit_json_stderr(
      instance,
      answer,
      have_obj,
      obj_val,
      total_s.count(),
      compete::peak_rss_kb(),
    {
      {"solve_seconds", compete::json_double(solve_s.count())},
      {"vars", std::to_string(problem.model.var_count())},
      {"constraints", std::to_string(problem.model.constraints().size())},
      {"nodes", std::to_string(stats.nodes)},
      {"fails", std::to_string(stats.fails)},
      {"propagations", std::to_string(stats.propagations)},
      {"dives", std::to_string(stats.dives)},
      {"dive_fails", std::to_string(stats.dive_fails)},
    });
    return 0;
  } catch (const std::exception& err) {
    emit_json_stderr(instance, std::string {"ERROR: "} + err.what(), false, 0, 0.0, compete::peak_rss_kb());
    return 1;
  }
}

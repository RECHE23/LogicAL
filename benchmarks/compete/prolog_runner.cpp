// Native Prolog runner for LogicAL's SLD resolution engine: consults a `.pl` program, solves a goal, and prints one
// JSON line:
//   {"tool":"logical","instance":...,"answer":...,"seconds":...,"peak_rss_kb":...}
//
// Usage:
//   prolog_runner <file.pl> <goal> [--first] [--occurs-check 0|1] [--max-inferences N] [--instance <name>]
#include "common.hpp"

#include <logical/logic/logic.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  namespace logic   = logical::logic;
  namespace compete = logical::compete;

  std::string_view status_name(logic::sld_status s) noexcept
  {
    switch (s) {
      case logic::sld_status::exhausted:
        return "exhausted";
      case logic::sld_status::solution_limit:
        return "solution_limit";
      case logic::sld_status::inference_limit:
        return "inference_limit";
      case logic::sld_status::paused:
        return "paused";
      case logic::sld_status::error:
        return "error";
      default:
        return "running";
    }
  }
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 3) {
    (void)std::fprintf(stderr,
                       "usage: prolog_runner <file.pl> <goal> [--first] [--occurs-check 0|1] "
                       "[--max-inferences N] [--instance <name>]\n");
    return 2;
  }
  const std::string  pl_path  {argv[1]};
  const std::string  goal     {argv[2]};
  std::string        instance {compete::base_name(pl_path)};
  logic::sld_options options  {};
  options.max_inferences = 500'000'000ULL;
  options.max_solutions  = std::numeric_limits<std::size_t>::max();
  // ISO / SWI-Prolog defaults to occurs_check = false; match that for apples-to-apples timings.
  options.occurs_check = false;

  try {
    for (int i {3}; i < argc; ++i) {
      const std::string_view arg {argv[i]};
      if (arg == "--first") {
        options.max_solutions = 1;
      }
      else if (arg == "--occurs-check" && i + 1 < argc) {
        options.occurs_check = compete::parse_u64(argv[++i]) != 0;
      }
      else if (arg == "--max-inferences" && i + 1 < argc) {
        options.max_inferences = static_cast<std::size_t>(compete::parse_u64(argv[++i]));
      }
      else if (arg == "--instance" && i + 1 < argc) {
        instance = argv[++i];
      }
      else {
        (void)std::fprintf(stderr, "prolog_runner: unknown or incomplete option '%s'\n", argv[i]);
        return 2;
      }
    }

    const std::string                   text        {compete::read_file_text(pl_path)};
    const auto                          t_consult_0 {std::chrono::steady_clock::now()};
    const logic::program                prog        {text};
    const auto                          t_solve_0   {std::chrono::steady_clock::now()};
    const logic::sld_result             res         {prog.solve(goal, options)};
    const auto                          t_end       {std::chrono::steady_clock::now()};
    const std::chrono::duration<double> consult_s   {t_solve_0 - t_consult_0};
    const std::chrono::duration<double> solve_s     {t_end - t_solve_0};

    std::string answer;
    if (res.status == logic::sld_status::error) {
      answer = "ERROR: " + res.message;
    }
    else if (res.status == logic::sld_status::inference_limit) {
      answer = "INFERENCE_LIMIT";
    }
    else {
      answer = "solutions=" + std::to_string(res.answers.size());
    }

    std::vector<std::pair<std::string, std::string>> extras {
      {"goal", compete::json_string(goal)},
      {"status", compete::json_string(status_name(res.status))},
      {"consult_seconds", compete::json_double(consult_s.count())},
      {"inferences", std::to_string(res.inferences)},
    };
    if (!res.answers.empty()) {
      const std::string first {res.answers.front().to_string()};
      if (first.size() <= 256) {
        extras.emplace_back("first_solution", compete::json_string(first));
      }
    }

    compete::emit_json_line("logical", instance, answer, solve_s.count(), compete::peak_rss_kb(), extras);
    return res.status == logic::sld_status::error ? 1 : 0;
  } catch (const std::exception& err) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

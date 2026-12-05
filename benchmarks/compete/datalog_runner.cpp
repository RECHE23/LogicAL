// Native Datalog runner for LogicAL's stratified semi-naive engine: loads a `.dl` file, computes its fixpoint model,
// counts the target relation or embedded query tuples, and prints one JSON line:
//   {"tool":"logical","instance":...,"answer":...,"seconds":...,"peak_rss_kb":...}
//
// Usage:
//   datalog_runner <file.dl> [relation arity] [--hash] [--instance <name>]
#include "common.hpp"

#include <logical/logic/logic.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  namespace logic   = logical::logic;
  namespace compete = logical::compete;

  //! \brief Deterministic 64-bit FNV-1a hash over sorted tuples for cross-checking small/medium outputs.
  std::uint64_t hash_tuples(const std::vector<logic::datalog::tuple>& tuples) noexcept
  {
    std::uint64_t h {0xCBF29CE484222325ULL};
    auto          feed = [&](std::string_view s) {
                           for (const char c : s) {
                             h ^= static_cast<unsigned char>(c);
                             h *= 0x100000001B3ULL;
                           }
                         };
    for (const logic::datalog::tuple& row : tuples) {
      for (std::size_t i {0}; i < row.size(); ++i) {
        if (i != 0) {
          feed("\t");
        }
        feed(row[i]);
      }
      feed("\n");
    }
    return h;
  }

  std::string hex_u64(std::uint64_t v)
  {
    char buf[20] {};
    (void)std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return buf;
  }
} // namespace

int main(int    argc,
         char** argv)
{
  if (argc < 2) {
    (void)std::fprintf(stderr, "usage: datalog_runner <file.dl> [relation arity] [--hash] [--instance <name>]\n");
    return 2;
  }
  const std::string dl_path  {argv[1]};
  std::string       instance {compete::base_name(dl_path)};
  std::string       relation;
  std::size_t       arity    {0};
  bool              has_rel  {false};
  bool              do_hash  {false};

  try {
    int i {2};
    if (i + 1 < argc && argv[i][0] != '-') {
      relation = argv[i];
      arity    = static_cast<std::size_t>(compete::parse_u64(argv[i + 1]));
      has_rel  = true;
      i       += 2;
    }
    for (; i < argc; ++i) {
      const std::string_view arg {argv[i]};
      if (arg == "--hash") {
        do_hash = true;
      }
      else if (arg == "--instance" && i + 1 < argc) {
        instance = argv[++i];
      }
      else {
        (void)std::fprintf(stderr, "datalog_runner: unknown or incomplete option '%s'\n", argv[i]);
        return 2;
      }
    }

    const auto          t_start   {std::chrono::steady_clock::now()};
    const std::string   text      {compete::read_file_text(dl_path)};
    logic::datalog      dl        {text};
    const auto          t_eval_0  {std::chrono::steady_clock::now()};
    dl.evaluate();
    const auto          t_query_0 {std::chrono::steady_clock::now()};

    std::size_t         count     {0};
    std::string         digest;
    if (has_rel) {
      const auto rows {dl.facts(relation, arity)};
      count = rows.size();
      if (do_hash) {
        digest = hex_u64(hash_tuples(rows));
      }
    }
    else if (dl.query_count() > 0) {
      const auto rows {dl.query(0)};
      count = rows.size();
      if (do_hash) {
        digest = hex_u64(hash_tuples(rows));
      }
    }
    else {
      count = dl.fact_count();
    }

    const auto                          t_end   {std::chrono::steady_clock::now()};
    const std::chrono::duration<double> parse_s {t_eval_0 - t_start};
    const std::chrono::duration<double> eval_s  {t_query_0 - t_eval_0};
    const std::chrono::duration<double> query_s {t_end - t_query_0};
    const std::chrono::duration<double> total_s {t_end - t_start};

    std::string answer                          {"tuples=" + std::to_string(count)};
    if (!digest.empty()) {
      answer += ",hash=" + digest;
    }

    compete::emit_json_line(
      "logical",
      instance,
      answer,
      total_s.count(),
      compete::peak_rss_kb(),
    {
      {"parse_seconds", compete::json_double(parse_s.count())},
      {"eval_seconds", compete::json_double(eval_s.count())},
      {"query_seconds", compete::json_double(query_s.count())},
      {"total_facts", std::to_string(dl.fact_count())},
    });
    return 0;
  } catch (const std::exception& err) {
    compete::emit_json_line("logical", instance, std::string {"ERROR: "} + err.what(), 0.0, compete::peak_rss_kb());
    return 1;
  }
}

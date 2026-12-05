// Shared utilities for the LogicAL head-to-head benchmark runners: file loading, peak RSS via getrusage, and
// single-line JSON output. Dependency-free (C++20 standard library + POSIX <sys/resource.h> on Unix).
#ifndef LOGICAL_BENCHMARKS_COMPETE_COMMON_HPP
#define LOGICAL_BENCHMARKS_COMPETE_COMMON_HPP

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace logical::compete {

  //! \brief Reads the entire contents of `path` as raw bytes.
  inline std::string read_file_text(const std::string& path)
  {
    std::ifstream in {path, std::ios::in | std::ios::binary};
    if (!in) {
      throw std::runtime_error("cannot open file: " + path);
    }
    in.seekg(0, std::ios::end);
    const std::streamoff size {in.tellg()};
    if (size < 0) {
      throw std::runtime_error("cannot determine file size: " + path);
    }
    in.seekg(0, std::ios::beg);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (size > 0 && !in.read(text.data(), size)) {
      throw std::runtime_error("failed reading file: " + path);
    }
    return text;
  }

  //! \brief Escapes `s` for inclusion inside a JSON double-quoted string.
  inline std::string json_escape(std::string_view s)
  {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
      const auto c {static_cast<unsigned char>(ch)};
      switch (ch) {
        case '"':
          out += "\\\"";
          break;
        case '\\':
          out += "\\\\";
          break;
        case '\b':
          out += "\\b";
          break;
        case '\f':
          out += "\\f";
          break;
        case '\n':
          out += "\\n";
          break;
        case '\r':
          out += "\\r";
          break;
        case '\t':
          out += "\\t";
          break;
        default:
          if (c < 0x20U) {
            char buf[8] {};
            (void)std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
            out += buf;
          }
          else {
            out += ch;
          }
          break;
      }
    }
    return out;
  }

  //! \brief Wraps `s` as a JSON string literal.
  inline std::string json_string(std::string_view s)
  {
    return "\"" + json_escape(s) + "\"";
  }

  //! \brief Formats a double for JSON with fixed 9-digit fractional precision.
  inline std::string json_double(double value)
  {
    char buf[64] {};
    (void)std::snprintf(buf, sizeof(buf), "%.9f", value);
    return buf;
  }

  //! \brief Peak resident set size of the current process in KiB, or -1 if unavailable.
  //!        On Linux, prefers `/proc/self/status` `VmHWM` because `getrusage(RUSAGE_SELF).ru_maxrss` inherits the
  //!        parent process's RSS across fork+exec when launched from a Python harness. The prefix check is C++17
  //!        so graph_lemon_runner (LEMON 1.3.1 does not compile as C++20) can include this header.
  inline std::int64_t peak_rss_kb() noexcept
  {
#if defined(__linux__)
    try {
      std::ifstream status {"/proc/self/status"};
      std::string   line;
      while (std::getline(status, line)) {
        if (line.size() >= 6 && line.compare(0, 6, "VmHWM:") == 0) {
          std::size_t pos {6};
          while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
            ++pos;
          }
          std::size_t end {pos};
          while (end < line.size() && line[end] >= '0' && line[end] <= '9') {
            ++end;
          }
          if (end > pos) {
            std::int64_t kb  {0};
            const auto   res {std::from_chars(line.data() + pos, line.data() + end, kb)};
            if (res.ec == std::errc {}) {
              return kb;
            }
          }
          break;
        }
      }
    } catch (...) {
      // Fall back to getrusage below.
    }
#endif
#if defined(__unix__) || defined(__APPLE__)
    rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
      return static_cast<std::int64_t>(usage.ru_maxrss / 1024);
#else
      return static_cast<std::int64_t>(usage.ru_maxrss);
#endif
    }
#endif
    return -1;
  }

  //! \brief The filename component of `path`.
  inline std::string base_name(std::string_view path)
  {
    const std::size_t slash {path.find_last_of("/\\")};
    if (slash == std::string_view::npos) {
      return std::string {path};
    }
    return std::string {path.substr(slash + 1)};
  }

  //! \brief Parses an unsigned 64-bit integer from `text`.
  inline std::uint64_t parse_u64(std::string_view text)
  {
    std::uint64_t value {0};
    const auto    res   {std::from_chars(text.data(), text.data() + text.size(), value)};
    if (res.ec != std::errc {} || res.ptr != text.data() + text.size()) {
      throw std::invalid_argument("invalid unsigned integer: " + std::string {text});
    }
    return value;
  }

  //! \brief Prints one JSON object line with the required schema `{tool, instance, answer, seconds, peak_rss_kb}`
  //!        followed by any additional pre-formatted JSON key/value pairs.
  inline void emit_json_line(std::string_view                                        tool,
                             std::string_view                                        instance,
                             std::string_view                                        answer,
                             double                                                  seconds,
                             std::int64_t                                            rss_kb,
                             const std::vector<std::pair<std::string, std::string>>& extras = {})
  {
    std::string out;
    out.reserve(256);
    out += "{\"tool\":";
    out += json_string(tool);
    out += ",\"instance\":";
    out += json_string(instance);
    out += ",\"answer\":";
    out += json_string(answer);
    out += ",\"seconds\":";
    out += json_double(seconds);
    out += ",\"peak_rss_kb\":";
    out += std::to_string(rss_kb);
    for (const auto& [k, v] : extras) {
      out += ",";
      out += json_string(k);
      out += ":";
      out += v;
    }
    out += "}\n";
    (void)std::fwrite(out.data(), 1, out.size(), stdout);
    (void)std::fflush(stdout);
  }
} // namespace logical::compete

#endif // LOGICAL_BENCHMARKS_COMPETE_COMMON_HPP

// Reads one OPB instance from stdin and writes one answer:
//   s SATISFIABLE
//   v <lit>... 0
// or
//   s UNSATISFIABLE
//
// Options:
//   --bdd-node-limit N   BDD node limit (0 forces adder fallback for weighted constraints)
//   --totalizer-limit N  totalizer size limit (0 forces adder fallback for non-trivial cardinalities)
//   --encode             encode normal constraints into clauses instead of handing them to solver::add_pb
//   --native             hand normal constraints to solver::add_pb (the default)
//   --minimise           minimise the objective: `s OPTIMUM FOUND` (or `s SATISFIABLE`), `o <cost>` before `v`
#include <logical/sat/sat.hpp>

#include <cstdint>
#include <exception>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

namespace {

  [[nodiscard]] std::uint64_t parse_u64(std::string_view text)
  {
    std::uint64_t value {0};
    for (const char c : text) {
      if (c < '0' || c > '9') {
        throw std::invalid_argument("invalid unsigned integer option");
      }
      if (value > (std::numeric_limits<std::uint64_t>::max() - static_cast<std::uint64_t>(c - '0')) / 10U) {
        throw std::invalid_argument("unsigned integer option out of range");
      }
      value = (value * 10U) + static_cast<std::uint64_t>(c - '0');
    }
    return value;
  }
} // namespace

int main(int    argc,
         char** argv)
{
  logical::sat::pb_encoding_options options  {};
  bool                              minimise {false};
  for (int i {1}; i < argc; ++i) {
    const std::string_view arg {argv[i]};
    if (arg == "--bdd-node-limit") {
      if (i + 1 >= argc) {
        std::cerr << "x missing value after --bdd-node-limit\n";
        return 2;
      }
      options.bdd_node_limit = static_cast<std::size_t>(parse_u64(argv[++i]));
    }
    else if (arg == "--totalizer-limit") {
      if (i + 1 >= argc) {
        std::cerr << "x missing value after --totalizer-limit\n";
        return 2;
      }
      options.totalizer_limit = static_cast<std::size_t>(parse_u64(argv[++i]));
    }
    else if (arg == "--native") {
      options.native = true;
    }
    else if (arg == "--encode") {
      options.native = false;
    }
    else if (arg == "--minimise") {
      minimise = true;
    }
    else {
      std::cerr << "x unknown option: " << arg << '\n';
      return 2;
    }
  }

  std::ios::sync_with_stdio(false);
  std::string text;
  text.assign(std::istreambuf_iterator<char> {std::cin},
              std::istreambuf_iterator<char> {});
  try {
    const logical::sat::pb_formula formula {logical::sat::parse_opb(text)};
    logical::sat::pb_solver        solver  {formula, options};
    const logical::sat::status     answer  {minimise ? solver.minimise() : solver.solve()};
    if (answer == logical::sat::status::satisfiable) {
      if (minimise) { // `o` is the exact stored objective value of the model, a max: objective negated
        std::cout << (solver.optimal() ? "s OPTIMUM FOUND\n" : "s SATISFIABLE\n") << "o "
                  << solver.exact_objective_value(solver.model()).to_string() << '\n';
      }
      else {
        std::cout << "s SATISFIABLE\n";
      }
      std::cout << "v";
      for (std::uint32_t v {0}; v < formula.num_vars; ++v) {
        const bool value {v < solver.model().size() && solver.model()[v]};
        std::cout << ' ' << (value ? static_cast<std::int64_t>(v) + 1
                                   : -static_cast<std::int64_t>(v) - 1);
      }
      std::cout << " 0\n";
      return 0;
    }
    if (answer == logical::sat::status::unsatisfiable) {
      std::cout << "s UNSATISFIABLE\n";
      return 0;
    }
    std::cout << "s UNSATISFIABLE\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "x " << error.what() << '\n';
    return 2;
  }
}

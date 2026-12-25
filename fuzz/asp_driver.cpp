// The ASP fuzz driver: reads one program on standard input and prints its sorted answer sets, with --optimise the
// costs of an optimal answer set (found by the core-guided search with --cores after it, by both searches raced on two
// threads with --race), or with --first the first answer set found (for the benchmarks).
#include <algorithm>
#include <cstdint>
#include <exception>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>

int main(int    argc,
         char** argv)
{
  std::ios::sync_with_stdio(false);
  const bool        optimise {argc > 1 && std::string_view {argv[1]} == "--optimise"};
  const bool        first    {argc > 1 && std::string_view {argv[1]} == "--first"};
  const bool        cores    {argc > 2 && std::string_view {argv[2]} == "--cores"};
  const bool        raced    {argc > 2 && std::string_view {argv[2]} == "--race"};
  const std::string text     {std::istreambuf_iterator<char> {std::cin}, std::istreambuf_iterator<char> {}};
  try {
    logical::asp::answer_set_solver solver {logical::asp::ground(logical::asp::program {text})};
    if (raced) {
      const logical::asp::raced_optimum best {logical::asp::minimise_race(solver)};
      if (best.status != logical::sat::status::satisfiable) {
        std::cout << "UNSATISFIABLE 0\n";
        return 0;
      }
      std::cout << "Optimization:";
      for (const std::int64_t cost : best.solver.costs()) {
        std::cout << ' ' << cost;
      }
      std::cout << "\nOPTIMUM FOUND\n";
      return 0;
    }
    if (optimise) {
      using logical::asp::optimisation;
      const optimisation strategy {cores ? optimisation::core_guided : optimisation::linear};
      if (solver.minimise(nullptr, logical::sat::unlimited, strategy) != logical::sat::status::satisfiable) {
        std::cout << "UNSATISFIABLE 0\n";
        return 0;
      }
      std::cout << "Optimization:";
      for (const std::int64_t cost : solver.costs()) {
        std::cout << ' ' << cost;
      }
      std::cout << "\nOPTIMUM FOUND\n";
      return 0;
    }
    std::vector<std::string> answers;
    while ((!first || answers.empty()) && solver.next() == logical::sat::status::satisfiable) {
      std::string answer {"Answer:"};
      for (const std::string& atom : solver.answer()) {
        answer += ' ';
        answer += atom;
      }
      answers.push_back(std::move(answer));
    }
    std::ranges::sort(answers);
    for (const std::string& answer : answers) {
      std::cout << answer << '\n';
    }
    std::cout << (answers.empty() ? "UNSATISFIABLE 0" : "SATISFIABLE " + std::to_string(answers.size())) << '\n';
  } catch (const std::exception& error) {
    std::cout << "ERROR " << error.what() << '\n';
  }
  return 0;
}

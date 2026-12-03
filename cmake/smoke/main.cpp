// Downstream consumer smoke test: built by a separate CMake project that locates LogicAL only through
// `find_package(logical CONFIG)` against an installed copy, so that the installed config package, its include path
// and the logical::logical target work end to end. The same code runs once by the compiler and once by the program.
#include <cstddef>
#include <cstdio>

#include <logical/logical.hpp>

namespace {
  // The primes below `n`, by the sieve of Eratosthenes over a dynamic_bitset.
  constexpr logical::dynamic_bitset primes_below(std::size_t n)
  {
    logical::dynamic_bitset sieve {n, true};
    sieve.reset(0).reset(1);
    for (std::size_t p {2}; p * p < n; ++p) {
      if (sieve.test(p)) {
        for (std::size_t m {p * p}; m < n; m += p) {
          sieve.reset(m);
        }
      }
    }
    return sieve;
  }

  // The largest bit set in `b`, or 0 when none is.
  constexpr std::size_t largest(const logical::dynamic_bitset& b)
  {
    std::size_t last {0};
    for (std::size_t p {b.find_first()}; p != logical::dynamic_bitset::npos; p = b.find_next(p)) {
      last = p;
    }
    return last;
  }
} // namespace

int main()
{
  static_assert(primes_below(100).count() == 25 && largest(primes_below(100)) == 97);
  const logical::dynamic_bitset primes {primes_below(100)};
  std::printf("primes below 100: %zu, the largest %zu\n", primes.count(), largest(primes));
  return primes.count() == 25 && primes.test(97) ? 0 : 1;
}

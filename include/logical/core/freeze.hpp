/*!
 * \file freeze.hpp
 * \brief Carries a result the compiler computed into the program: `freeze<f>()` evaluates `f()` during compilation and
 *        returns its elements as a `std::array` sized to fit.
 *
 *        Its one key idea: C++20 lets a constant expression allocate (a `std::vector`, a solver's state) as long as
 *        everything it allocates is freed before it ends. So the library's algorithms run unchanged at compile time,
 *        and `freeze` evaluates them twice, once for the size and once for the elements, leaving a fixed array that
 *        owns no heap memory.
 *
 *        AlgebraicAL holds a copy of this header: change both together (`make check-shared-core` compares their code).
 */
#ifndef LOGICAL_CORE_FREEZE_HPP
#define LOGICAL_CORE_FREEZE_HPP

#include <array>
#include <cstddef>

namespace logical {

  /*!
   * \brief The elements of the range `F()` returns, computed during compilation, as a `std::array`.
   *
   *        `F` is a captureless lambda (or any structural constant callable) whose call is a constant expression that
   *        returns a range with `size()` and forward iteration (typically a `std::vector`) of a literal type.
   *
   *        \code
   *        constexpr auto order = logical::freeze<[] { return logical::graph::topological_order(dag()); }>();
   *        \endcode
   */
  template <auto F>
  [[nodiscard]] consteval auto freeze()
  {
    using range = decltype(F());
    using value = typename range::value_type;
    constexpr std::size_t   size     {F().size()};
    std::array<value, size> out      {};
    const range             computed {F()};
    std::size_t             k        {0};
    for (const value& v : computed) {
      out[k] = v;
      ++k;
    }
    return out;
  }
} // namespace logical

#endif // LOGICAL_CORE_FREEZE_HPP

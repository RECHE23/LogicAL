/*!
 * \file union_find.hpp
 * \brief A disjoint-set forest over the elements `0, …, n-1`: Kruskal's spanning forest, connected components, and
 *        any layer that merges equivalence classes (unification, constraint aliasing).
 *
 *        Its one key idea: union by size keeps every tree logarithmically shallow and path halving flattens it as it
 *        is walked, so a sequence of operations costs nearly constant time each, with no recursion.
 */
#ifndef LOGICAL_GRAPH_UNION_FIND_HPP
#define LOGICAL_GRAPH_UNION_FIND_HPP

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../core/error.hpp"

namespace logical::graph {

  /*!
   * \brief A partition of `{0, …, n-1}` into disjoint sets that can only merge. Every operation is `constexpr`.
   *
   *        Each set is named by its representative, which `find` returns; it changes only when its set merges.
   */
  class union_find
  {
  public:

    //! \brief The partition of the empty set.
    constexpr union_find() = default;

    /*!
     * \brief The partition of `{0, …, n-1}` into singletons.
     * \param n The number of elements.
     * \throws std::length_error if \p n does not fit a `std::uint32_t` index.
     */
    constexpr explicit union_find(std::size_t n) : parent_(check_size(n)), size_(n, 1), sets_ {n}
    {
      for (std::size_t i {0}; i < n; ++i) {
        parent_[i] = static_cast<std::uint32_t>(i);
      }
    }

    //! \brief The number of elements.
    [[nodiscard]] constexpr std::size_t element_count() const noexcept
    {
      return parent_.size();
    }

    //! \brief The number of disjoint sets.
    [[nodiscard]] constexpr std::size_t set_count() const noexcept
    {
      return sets_;
    }

    /*!
     * \brief The representative of the set holding \p x.
     * \throws std::out_of_range if \p x is not an element.
     */
    [[nodiscard]] constexpr std::uint32_t find(std::uint32_t x)
    {
      check(x);
      while (parent_[x] != x) {
        parent_[x] = parent_[parent_[x]];
        x          = parent_[x];
      }
      return x;
    }

    /*!
     * \brief Merges the sets holding \p a and \p b.
     * \return Whether they were distinct (false when already one set).
     * \throws std::out_of_range if \p a or \p b is not an element.
     */
    constexpr bool unite(std::uint32_t a,
                         std::uint32_t b)
    {
      std::uint32_t ra {find(a)};
      std::uint32_t rb {find(b)};
      if (ra == rb) {
        return false;
      }
      if (size_[ra] < size_[rb]) {
        std::swap(ra, rb);
      }
      parent_[rb] = ra;
      size_[ra]  += size_[rb];
      --sets_;
      return true;
    }

    /*!
     * \brief Whether \p a and \p b are in the same set.
     * \throws std::out_of_range if \p a or \p b is not an element.
     */
    [[nodiscard]] constexpr bool same(std::uint32_t a,
                                      std::uint32_t b)
    {
      return find(a) == find(b);
    }

    /*!
     * \brief The number of elements in the set holding \p x.
     * \throws std::out_of_range if \p x is not an element.
     */
    [[nodiscard]] constexpr std::size_t set_size(std::uint32_t x)
    {
      return size_[find(x)];
    }

  private:

    static constexpr std::size_t check_size(std::size_t n)
    {
      if (n >= 0xFFFFFFFFU) {
        throw size_error("logical::graph::union_find: too many elements");
      }
      return n;
    }

    constexpr void check(std::uint32_t x) const
    {
      if (x >= parent_.size()) {
        throw index_error("logical::graph::union_find: not an element");
      }
    }

    std::vector<std::uint32_t> parent_;
    std::vector<std::size_t>   size_;
    std::size_t                sets_ {0};
  };
} // namespace logical::graph

#endif // LOGICAL_GRAPH_UNION_FIND_HPP

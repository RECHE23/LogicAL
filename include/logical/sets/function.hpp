/*!
 * \file function.hpp
 * \brief Total functions between finite universes, `f : {0, …, n-1} → {0, …, m-1}`: conversion from and to
 *        relations, composition, injectivity and surjectivity, inverses, fixed points, and the cycles of a
 *        permutation.
 *
 *        Its one key idea: a total function is the special relation that has exactly one image per element, so it is
 *        stored as the vector of those images (O(n) rather than O(n m) bits), and `from_relation` / `to_relation`
 *        move between the two views.
 */
#ifndef LOGICAL_SETS_FUNCTION_HPP
#define LOGICAL_SETS_FUNCTION_HPP

#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

#include "finite_set.hpp"
#include "relation.hpp"

namespace logical::sets {

  /*!
   * \brief A total function from `{0, …, domain_size()-1}` to `{0, …, codomain_size()-1}`, stored as the sequence
   *        of its images.
   */
  class function
  {
  public:

    //! \brief The empty function from the empty universe to the empty universe.
    constexpr function() = default;

    /*!
     * \brief The function `x ↦ images[x]` into `{0, …, codomain-1}`.
     * \param codomain The size of the codomain.
     * \param images   The image of each element of the domain, whose size is `images.size()`.
     * \throws std::length_error If `codomain` or `images.size()` exceeds `max_universe`.
     * \throws std::out_of_range If an image is not below `codomain`.
     */
    constexpr function(std::size_t          codomain,
                       std::vector<element> images)
      : images_ {std::move(images)}, codomain_ {codomain}
    {
      check_size(codomain_);
      check_size(images_.size());
      for (const element y : images_) {
        if (y >= codomain_) {
          throw std::out_of_range("logical::sets::function: image outside the codomain");
        }
      }
    }

    /*!
     * \brief The identity of `{0, …, n-1}`.
     * \throws std::length_error If `n` exceeds `max_universe`.
     */
    [[nodiscard]] static constexpr function identity(std::size_t n)
    {
      check_size(n);
      std::vector<element> images(n);
      for (std::size_t x {0}; x < n; ++x) {
        images[x] = static_cast<element>(x);
      }
      return function {n, std::move(images)};
    }

    /*!
     * \brief The function a relation is: R ⊆ A × B must relate each a to exactly one b.
     * \throws std::invalid_argument If `r` is not a total function.
     */
    [[nodiscard]] static constexpr function from_relation(const relation& r)
    {
      if (!r.is_function()) {
        throw std::invalid_argument("logical::sets::function::from_relation: not a total function");
      }
      std::vector<element> images(r.source_size());
      for (std::size_t x {0}; x < images.size(); ++x) {
        images[x] = *r.row(static_cast<element>(x)).begin();
      }
      return function {r.target_size(), std::move(images)};
    }

    //! \brief The graph of the function, `{(x, f(x))}`, as a relation.
    [[nodiscard]] constexpr relation to_relation() const
    {
      relation r {images_.size(), codomain_};
      for (std::size_t x {0}; x < images_.size(); ++x) {
        r.add(static_cast<element>(x), images_[x]);
      }
      return r;
    }

    //! \brief The size of the domain.
    [[nodiscard]] constexpr std::size_t domain_size() const noexcept
    {
      return images_.size();
    }

    //! \brief The size of the codomain.
    [[nodiscard]] constexpr std::size_t codomain_size() const noexcept
    {
      return codomain_;
    }

    //! \brief The images, `images()[x] = f(x)`.
    [[nodiscard]] constexpr const std::vector<element>& images() const noexcept
    {
      return images_;
    }

    /*!
     * \brief f(x).
     * \throws std::out_of_range If `x` is outside the domain.
     */
    [[nodiscard]] constexpr element operator()(element x) const
    {
      if (x >= images_.size()) {
        throw std::out_of_range("logical::sets::function: element outside the domain");
      }
      return images_[x];
    }

    /*!
     * \brief The image of `s`: `{f(x) : x ∈ s}`, a set over the codomain.
     * \throws std::invalid_argument If `s` is not a set over the domain.
     */
    [[nodiscard]] constexpr finite_set image(const finite_set& s) const
    {
      if (s.universe_size() != images_.size()) {
        throw std::invalid_argument("logical::sets::function::image: set not over the domain");
      }
      finite_set out {codomain_};
      for (const element x : s) {
        out.insert(images_[x]);
      }
      return out;
    }

    /*!
     * \brief The preimage of `s`: `{x : f(x) ∈ s}`, a set over the domain.
     * \throws std::invalid_argument If `s` is not a set over the codomain.
     */
    [[nodiscard]] constexpr finite_set preimage(const finite_set& s) const
    {
      if (s.universe_size() != codomain_) {
        throw std::invalid_argument("logical::sets::function::preimage: set not over the codomain");
      }
      finite_set out {images_.size()};
      for (std::size_t x {0}; x < images_.size(); ++x) {
        if (s.contains(images_[x])) {
          out.insert(static_cast<element>(x));
        }
      }
      return out;
    }

    //! \brief Whether distinct elements have distinct images.
    [[nodiscard]] constexpr bool is_injective() const
    {
      finite_set seen {codomain_};
      for (const element y : images_) {
        if (!seen.insert(y)) {
          return false;
        }
      }
      return true;
    }

    //! \brief Whether every element of the codomain is an image.
    [[nodiscard]] constexpr bool is_surjective() const
    {
      return image(finite_set::full(images_.size())).size() == codomain_;
    }

    //! \brief Whether the function is injective and surjective.
    [[nodiscard]] constexpr bool is_bijective() const
    {
      return is_injective() && is_surjective();
    }

    //! \brief Whether the function is a bijection of a universe onto itself.
    [[nodiscard]] constexpr bool is_permutation() const
    {
      return images_.size() == codomain_ && is_injective();
    }

    //! \brief Whether the domains, the codomains and the images are equal.
    [[nodiscard]] friend constexpr bool operator==(const function& f,
                                                   const function& g) noexcept
    {
      return f.codomain_ == g.codomain_ && f.images_ == g.images_;
    }

  private:

    static constexpr void check_size(std::size_t n)
    {
      if (n > max_universe) {
        throw std::length_error("logical::sets::function: universe too large");
      }
    }

    std::vector<element> images_;
    std::size_t          codomain_ {0};
  };

  /*!
   * \brief The composition "f then g": `x ↦ g(f(x))`, written g ∘ f.
   * \throws std::invalid_argument If f's codomain is not g's domain.
   */
  [[nodiscard]] constexpr function compose(const function& f,
                                           const function& g)
  {
    if (f.codomain_size() != g.domain_size()) {
      throw std::invalid_argument("logical::sets::compose: the first function's codomain is not the second's domain");
    }
    std::vector<element> images(f.domain_size());
    for (std::size_t x {0}; x < images.size(); ++x) {
      images[x] = g.images()[f.images()[x]];
    }
    return function {g.codomain_size(), std::move(images)};
  }

  /*!
   * \brief The inverse of a bijection.
   * \throws std::invalid_argument If `f` is not bijective.
   */
  [[nodiscard]] constexpr function inverse(const function& f)
  {
    if (!f.is_bijective()) {
      throw std::invalid_argument("logical::sets::inverse: not a bijection");
    }
    std::vector<element> images(f.codomain_size());
    for (std::size_t x {0}; x < f.domain_size(); ++x) {
      images[f.images()[x]] = static_cast<element>(x);
    }
    return function {f.domain_size(), std::move(images)};
  }

  /*!
   * \brief The fixed points of a function of a universe into itself, ascending.
   * \throws std::invalid_argument If the domain and the codomain differ.
   */
  [[nodiscard]] constexpr std::vector<element> fixed_points(const function& f)
  {
    if (f.domain_size() != f.codomain_size()) {
      throw std::invalid_argument("logical::sets::fixed_points: domain and codomain differ");
    }
    std::vector<element> out;
    for (std::size_t x {0}; x < f.domain_size(); ++x) {
      if (f.images()[x] == x) {
        out.push_back(static_cast<element>(x));
      }
    }
    return out;
  }

  /*!
   * \brief The cycles of a permutation, fixed points included as cycles of length 1: each cycle starts at its
   *        smallest element and follows the permutation, and the cycles are ordered by their smallest elements.
   * \throws std::invalid_argument If `f` is not a permutation.
   */
  [[nodiscard]] constexpr std::vector<std::vector<element>> cycles(const function& f)
  {
    if (!f.is_permutation()) {
      throw std::invalid_argument("logical::sets::cycles: not a permutation");
    }
    std::vector<std::vector<element>> out;
    finite_set                        seen {f.domain_size()};
    for (std::size_t start {0}; start < f.domain_size(); ++start) {
      auto x {static_cast<element>(start)};
      if (seen.contains(x)) {
        continue;
      }
      out.emplace_back();
      while (seen.insert(x)) {
        out.back().push_back(x);
        x = f.images()[x];
      }
    }
    return out;
  }
} // namespace logical::sets

#endif // LOGICAL_SETS_FUNCTION_HPP

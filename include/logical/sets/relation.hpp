/*!
 * \file relation.hpp
 * \brief Binary relations between finite universes: R ⊆ A × B with A = `{0, …, a-1}` and B = `{0, …, b-1}`, their
 *        algebra (composition, inverse, union, intersection), images, the classic properties, the reflexive,
 *        symmetric and transitive closures, and equivalence relations with their quotient sets.
 *
 *        Its one key idea: a relation is a Boolean matrix whose rows are `finite_set`s over B, so most operations are
 *        row-wise set operations: the transitive closure is Warshall's algorithm with a whole row or'ed at a time, in
 *        O(n^3 / 64) word operations.
 */
#ifndef LOGICAL_SETS_RELATION_HPP
#define LOGICAL_SETS_RELATION_HPP

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

#include "finite_set.hpp"

namespace logical::sets {

  //! \brief An ordered pair `(a, b)` of a relation.
  using pair = std::pair<element, element>;

  /*!
   * \brief A binary relation R ⊆ A × B, A = `{0, …, source_size()-1}`, B = `{0, …, target_size()-1}`.
   *
   *        A relation is homogeneous (an endorelation) when A = B; the properties that only make sense there
   *        (reflexivity, symmetry, transitivity, …) throw `std::invalid_argument` on a heterogeneous relation. The
   *        properties of functions follow the usual names: *functional* (right-unique: each a relates to at most one
   *        b), *left-total* (each a relates to at least one b), *injective* (left-unique: each b is related from at
   *        most one a), *surjective* (right-total: each b is related from at least one a), *bijective* (all four).
   */
  class relation
  {
  public:

    //! \brief The empty relation on the empty universe.
    constexpr relation() = default;

    /*!
     * \brief The empty relation on `{0, …, n-1}`.
     * \throws std::length_error If `n` exceeds `max_universe`.
     */
    constexpr explicit relation(std::size_t n) : relation(n,
                                                          n)
    {}

    /*!
     * \brief The empty relation between `{0, …, source-1}` and `{0, …, target-1}`.
     * \throws std::length_error If `source` or `target` exceeds `max_universe`.
     */
    constexpr relation(std::size_t source,
                       std::size_t target) : target_ {target}
    {
      if (source > max_universe) {
        throw std::length_error("logical::sets::relation: universe too large");
      }
      rows_.assign(source, finite_set {target});
    }

    /*!
     * \brief The relation between `{0, …, source-1}` and `{0, …, target-1}` holding `pairs`; repetitions are ignored.
     * \throws std::length_error If `source` or `target` exceeds `max_universe`.
     * \throws std::out_of_range If a pair lies outside A × B.
     */
    [[nodiscard]] static constexpr relation from_pairs(std::size_t              source,
                                                       std::size_t              target,
                                                       const std::vector<pair>& pairs)
    {
      relation r {source, target};
      for (const auto& [a, b] : pairs) {
        r.add(a, b);
      }
      return r;
    }

    /*!
     * \brief The relation on `{0, …, n-1}` holding `pairs`.
     * \throws std::length_error If `n` exceeds `max_universe`.
     * \throws std::out_of_range If a pair lies outside the universe.
     */
    [[nodiscard]] static constexpr relation from_pairs(std::size_t              n,
                                                       const std::vector<pair>& pairs)
    {
      return from_pairs(n, n, pairs);
    }

    /*!
     * \brief The identity (equality) relation on `{0, …, n-1}`.
     * \throws std::length_error If `n` exceeds `max_universe`.
     */
    [[nodiscard]] static constexpr relation identity(std::size_t n)
    {
      relation r {n};
      for (std::size_t a {0}; a < n; ++a) {
        r.rows_[a].insert(static_cast<element>(a));
      }
      return r;
    }

    /*!
     * \brief The universal relation A × B.
     * \throws std::length_error If `source` or `target` exceeds `max_universe`.
     */
    [[nodiscard]] static constexpr relation universal(std::size_t source,
                                                      std::size_t target)
    {
      relation r {source, target};
      for (finite_set& row : r.rows_) {
        row = finite_set::full(target);
      }
      return r;
    }

    //! \brief The size of A.
    [[nodiscard]] constexpr std::size_t source_size() const noexcept
    {
      return rows_.size();
    }

    //! \brief The size of B.
    [[nodiscard]] constexpr std::size_t target_size() const noexcept
    {
      return target_;
    }

    //! \brief Whether A = B.
    [[nodiscard]] constexpr bool is_homogeneous() const noexcept
    {
      return rows_.size() == target_;
    }

    //! \brief Whether `a R b`; a pair outside A × B is not in R.
    [[nodiscard]] constexpr bool contains(element a,
                                          element b) const noexcept
    {
      return a < rows_.size() && rows_[a].contains(b);
    }

    /*!
     * \brief Adds the pair `(a, b)`.
     * \return Whether it was absent before.
     * \throws std::out_of_range If the pair lies outside A × B.
     */
    constexpr bool add(element a,
                       element b)
    {
      return checked_row(a).insert(b);
    }

    /*!
     * \brief Removes the pair `(a, b)`.
     * \return Whether it was present before.
     * \throws std::out_of_range If the pair lies outside A × B.
     */
    constexpr bool remove(element a,
                          element b)
    {
      return checked_row(a).erase(b);
    }

    //! \brief The number of pairs.
    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
      std::size_t total {0};
      for (const finite_set& row : rows_) {
        total += row.size();
      }
      return total;
    }

    //! \brief Whether R holds no pair.
    [[nodiscard]] constexpr bool empty() const noexcept
    {
      return size() == 0;
    }

    /*!
     * \brief The successors of `a`: `{b : a R b}`, a set over B.
     * \throws std::out_of_range If `a` is outside A.
     */
    [[nodiscard]] constexpr const finite_set& row(element a) const
    {
      check_source(a);
      return rows_[a];
    }

    /*!
     * \brief The predecessors of `b`: `{a : a R b}`, a set over A.
     * \throws std::out_of_range If `b` is outside B.
     */
    [[nodiscard]] constexpr finite_set column(element b) const
    {
      if (b >= target_) {
        throw std::out_of_range("logical::sets::relation: element outside the target");
      }
      finite_set out {rows_.size()};
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if (rows_[a].contains(b)) {
          out.insert(static_cast<element>(a));
        }
      }
      return out;
    }

    //! \brief The pairs, in lexicographic order.
    [[nodiscard]] constexpr std::vector<pair> pairs() const
    {
      std::vector<pair> out;
      out.reserve(size());
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        for (const element b : rows_[a]) {
          out.emplace_back(static_cast<element>(a), b);
        }
      }
      return out;
    }

    //! \brief The domain `{a : ∃b, a R b}`, a set over A.
    [[nodiscard]] constexpr finite_set domain() const
    {
      finite_set out {rows_.size()};
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if (!rows_[a].empty()) {
          out.insert(static_cast<element>(a));
        }
      }
      return out;
    }

    //! \brief The range `{b : ∃a, a R b}`, a set over B.
    [[nodiscard]] constexpr finite_set range() const
    {
      finite_set out {target_};
      for (const finite_set& row : rows_) {
        out |= row;
      }
      return out;
    }

    /*!
     * \brief The image of `s ⊆ A`: `{b : ∃a ∈ s, a R b}`, a set over B.
     * \throws std::invalid_argument If `s` is not a set over A.
     */
    [[nodiscard]] constexpr finite_set image(const finite_set& s) const
    {
      if (s.universe_size() != rows_.size()) {
        throw std::invalid_argument("logical::sets::relation::image: set not over the source");
      }
      finite_set out {target_};
      for (const element a : s) {
        out |= rows_[a];
      }
      return out;
    }

    /*!
     * \brief The preimage of `s ⊆ B`: `{a : ∃b ∈ s, a R b}`, a set over A.
     * \throws std::invalid_argument If `s` is not a set over B.
     */
    [[nodiscard]] constexpr finite_set preimage(const finite_set& s) const
    {
      if (s.universe_size() != target_) {
        throw std::invalid_argument("logical::sets::relation::preimage: set not over the target");
      }
      finite_set out {rows_.size()};
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if (!rows_[a].is_disjoint_from(s)) {
          out.insert(static_cast<element>(a));
        }
      }
      return out;
    }

    // -------------------------------------------------------------------------------------------------------------
    // Properties of an endorelation
    // -------------------------------------------------------------------------------------------------------------

    /*!
     * \brief Whether `a R a` for every a.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_reflexive() const
    {
      require_homogeneous();
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if (!rows_[a].contains(static_cast<element>(a))) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief Whether `a R a` for no a.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_irreflexive() const
    {
      require_homogeneous();
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if (rows_[a].contains(static_cast<element>(a))) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief Whether `a R b` implies `b R a`.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_symmetric() const
    {
      require_homogeneous();
      return transposed_rows() == rows_;
    }

    /*!
     * \brief Whether `a R b` and `b R a` imply `a = b`.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_antisymmetric() const
    {
      require_homogeneous();
      const std::vector<finite_set> inverse_rows {transposed_rows()};
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        finite_set both {rows_[a] & inverse_rows[a]};
        both.erase(static_cast<element>(a));
        if (!both.empty()) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief Whether `a R b` implies not `b R a` (so R is irreflexive).
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_asymmetric() const
    {
      require_homogeneous();
      const std::vector<finite_set> inverse_rows {transposed_rows()};
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if (!rows_[a].is_disjoint_from(inverse_rows[a])) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief Whether `a R b` and `b R c` imply `a R c`.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_transitive() const
    {
      require_homogeneous();
      for (const finite_set& row : rows_) {
        for (const element b : row) {
          if (!rows_[b].is_subset_of(row)) {
            return false;
          }
        }
      }
      return true;
    }

    /*!
     * \brief Whether R is total (connex): `a R b` or `b R a` for every a and b, a = b included (so R is reflexive).
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_connex() const
    {
      require_homogeneous();
      const std::vector<finite_set> inverse_rows {transposed_rows()};
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        if ((rows_[a] | inverse_rows[a]).size() != target_) {
          return false;
        }
      }
      return true;
    }

    /*!
     * \brief Whether R is an equivalence: reflexive, symmetric and transitive.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_equivalence() const
    {
      return is_reflexive() && is_symmetric() && is_transitive();
    }

    /*!
     * \brief Whether R is a preorder: reflexive and transitive.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_preorder() const
    {
      return is_reflexive() && is_transitive();
    }

    /*!
     * \brief Whether R is a partial order: reflexive, antisymmetric and transitive.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_partial_order() const
    {
      return is_reflexive() && is_antisymmetric() && is_transitive();
    }

    /*!
     * \brief Whether R is a total order: a connex partial order.
     * \throws std::invalid_argument If R is heterogeneous.
     */
    [[nodiscard]] constexpr bool is_total_order() const
    {
      return is_partial_order() && is_connex();
    }

    // -------------------------------------------------------------------------------------------------------------
    // Properties of a relation between two sets
    // -------------------------------------------------------------------------------------------------------------

    //! \brief Whether R is functional (right-unique): each a relates to at most one b.
    [[nodiscard]] constexpr bool is_functional() const noexcept
    {
      return std::ranges::all_of(rows_, [](const finite_set& row) { return row.size() <= 1; });
    }

    //! \brief Whether R is left-total: each a relates to at least one b.
    [[nodiscard]] constexpr bool is_left_total() const noexcept
    {
      return std::ranges::none_of(rows_, [](const finite_set& row) { return row.empty(); });
    }

    //! \brief Whether R is a (total) function from A to B: functional and left-total.
    [[nodiscard]] constexpr bool is_function() const noexcept
    {
      return is_functional() && is_left_total();
    }

    //! \brief Whether R is injective (left-unique): each b is related from at most one a.
    [[nodiscard]] constexpr bool is_injective() const
    {
      finite_set seen {target_};
      for (const finite_set& row : rows_) {
        if (!row.is_disjoint_from(seen)) {
          return false;
        }
        seen |= row;
      }
      return true;
    }

    //! \brief Whether R is surjective (right-total): each b is related from at least one a.
    [[nodiscard]] constexpr bool is_surjective() const
    {
      return range().size() == target_;
    }

    //! \brief Whether R is a bijection from A onto B: functional, left-total, injective and surjective.
    [[nodiscard]] constexpr bool is_bijective() const
    {
      return is_function() && is_injective() && is_surjective();
    }

    // -------------------------------------------------------------------------------------------------------------
    // Algebra
    // -------------------------------------------------------------------------------------------------------------

    /*!
     * \brief Union in place.
     * \throws std::invalid_argument If the shapes differ.
     */
    constexpr relation& operator|=(const relation& other)
    {
      check_same_shape(other);
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        rows_[a] |= other.rows_[a];
      }
      return *this;
    }

    /*!
     * \brief Intersection in place.
     * \throws std::invalid_argument If the shapes differ.
     */
    constexpr relation& operator&=(const relation& other)
    {
      check_same_shape(other);
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        rows_[a] &= other.rows_[a];
      }
      return *this;
    }

    //! \brief The union. \throws std::invalid_argument If the shapes differ.
    [[nodiscard]] friend constexpr relation operator|(relation        r,
                                                      const relation& s)
    {
      return r |= s;
    }

    //! \brief The intersection. \throws std::invalid_argument If the shapes differ.
    [[nodiscard]] friend constexpr relation operator&(relation        r,
                                                      const relation& s)
    {
      return r &= s;
    }

    //! \brief Whether the shapes and the pairs are equal.
    [[nodiscard]] friend constexpr bool operator==(const relation& r,
                                                   const relation& s) noexcept
    {
      return r.target_ == s.target_ && r.rows_ == s.rows_;
    }

    // The constructions below are free functions of the namespace, declared friends for access to the rows.
    friend constexpr relation inverse(const relation& r);
    friend constexpr relation compose(const relation& r,
                                      const relation& s);
    friend constexpr relation reflexive_closure(relation r);
    friend constexpr relation symmetric_closure(relation r);
    friend constexpr relation transitive_closure(relation r);

  private:

    [[nodiscard]] constexpr finite_set& checked_row(element a)
    {
      check_source(a);
      return rows_[a];
    }

    constexpr void check_source(element a) const
    {
      if (a >= rows_.size()) {
        throw std::out_of_range("logical::sets::relation: element outside the source");
      }
    }

    constexpr void require_homogeneous() const
    {
      if (!is_homogeneous()) {
        throw std::invalid_argument("logical::sets::relation: property of a relation on one set asked of two");
      }
    }

    constexpr void check_same_shape(const relation& other) const
    {
      if (other.rows_.size() != rows_.size() || other.target_ != target_) {
        throw std::invalid_argument("logical::sets::relation: operands of different shapes");
      }
    }

    [[nodiscard]] constexpr std::vector<finite_set> transposed_rows() const
    {
      std::vector<finite_set> out(target_, finite_set {rows_.size()});
      for (std::size_t a {0}; a < rows_.size(); ++a) {
        for (const element b : rows_[a]) {
          out[b].insert(static_cast<element>(a));
        }
      }
      return out;
    }

    std::vector<finite_set> rows_;
    std::size_t             target_ {0};
  };

  // ---------------------------------------------------------------------------------------------------------------
  // Constructions
  // ---------------------------------------------------------------------------------------------------------------

  /*!
   * \brief The inverse (converse) relation `{(b, a) : a R b}` ⊆ B × A.
   */
  [[nodiscard]] constexpr relation inverse(const relation& r)
  {
    relation out;
    out.target_ = r.rows_.size();
    out.rows_   = r.transposed_rows();
    return out;
  }

  /*!
   * \brief The composition "r then s": `{(a, c) : ∃b, a r b ∧ b s c}` ⊆ A × C, written r ; s (or s ∘ r).
   * \throws std::invalid_argument If r's target is not s's source.
   */
  [[nodiscard]] constexpr relation compose(const relation& r,
                                           const relation& s)
  {
    if (r.target_ != s.rows_.size()) {
      throw std::invalid_argument("logical::sets::compose: the first relation's target is not the second's source");
    }
    relation out {r.rows_.size(), s.target_};
    for (std::size_t a {0}; a < r.rows_.size(); ++a) {
      for (const element b : r.rows_[a]) {
        out.rows_[a] |= s.rows_[b];
      }
    }
    return out;
  }

  /*!
   * \brief The reflexive closure `R ∪ {(a, a)}`.
   * \throws std::invalid_argument If R is heterogeneous.
   */
  [[nodiscard]] constexpr relation reflexive_closure(relation r)
  {
    r.require_homogeneous();
    for (std::size_t a {0}; a < r.rows_.size(); ++a) {
      r.rows_[a].insert(static_cast<element>(a));
    }
    return r;
  }

  /*!
   * \brief The symmetric closure `R ∪ R⁻¹`.
   * \throws std::invalid_argument If R is heterogeneous.
   */
  [[nodiscard]] constexpr relation symmetric_closure(relation r)
  {
    r.require_homogeneous();
    const std::vector<finite_set> inverse_rows {r.transposed_rows()};
    for (std::size_t a {0}; a < r.rows_.size(); ++a) {
      r.rows_[a] |= inverse_rows[a];
    }
    return r;
  }

  /*!
   * \brief The transitive closure R⁺, by Warshall's algorithm over rows: O(n^3 / 64) word operations.
   * \throws std::invalid_argument If R is heterogeneous.
   */
  [[nodiscard]] constexpr relation transitive_closure(relation r)
  {
    r.require_homogeneous();
    for (std::size_t k {0}; k < r.rows_.size(); ++k) {
      const finite_set through {r.rows_[k]};
      for (finite_set& row : r.rows_) {
        if (row.contains(static_cast<element>(k))) {
          row |= through;
        }
      }
    }
    return r;
  }

  /*!
   * \brief The reflexive-transitive closure R*.
   * \throws std::invalid_argument If R is heterogeneous.
   */
  [[nodiscard]] constexpr relation reflexive_transitive_closure(relation r)
  {
    return reflexive_closure(transitive_closure(std::move(r)));
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Equivalences and partitions
  // ---------------------------------------------------------------------------------------------------------------

  /*!
   * \brief The equivalence classes of R (its quotient set), each a set over the universe, ordered by their smallest
   *        elements.
   * \throws std::invalid_argument If R is not an equivalence.
   */
  [[nodiscard]] constexpr std::vector<finite_set> equivalence_classes(const relation& r)
  {
    if (!r.is_equivalence()) {
      throw std::invalid_argument("logical::sets::equivalence_classes: not an equivalence relation");
    }
    std::vector<finite_set> classes;
    finite_set              seen {r.source_size()};
    for (std::size_t a {0}; a < r.source_size(); ++a) {
      if (!seen.contains(static_cast<element>(a))) {
        const finite_set& block {r.row(static_cast<element>(a))};
        seen |= block;
        classes.push_back(block);
      }
    }
    return classes;
  }

  /*!
   * \brief The class index of each element under the equivalence R: a restricted growth string, classes numbered in
   *        the order of their smallest elements.
   * \throws std::invalid_argument If R is not an equivalence.
   */
  [[nodiscard]] constexpr std::vector<element> equivalence_labels(const relation& r)
  {
    const std::vector<finite_set> classes {equivalence_classes(r)};
    std::vector<element>          labels(r.source_size(), 0);
    for (std::size_t c {0}; c < classes.size(); ++c) {
      for (const element a : classes[c]) {
        labels[a] = static_cast<element>(c);
      }
    }
    return labels;
  }

  /*!
   * \brief The equivalence on `{0, …, n-1}` whose classes are `blocks`.
   * \param n      The size of the universe.
   * \param blocks Nonempty, pairwise disjoint sets over the universe that cover it, in any order.
   * \throws std::invalid_argument If `blocks` is not a partition of the universe.
   */
  [[nodiscard]] constexpr relation equivalence_from_partition(std::size_t                    n,
                                                              const std::vector<finite_set>& blocks)
  {
    relation   r       {n};
    finite_set covered {n};
    for (const finite_set& block : blocks) {
      if (block.universe_size() != n || block.empty() || !block.is_disjoint_from(covered)) {
        throw std::invalid_argument("logical::sets::equivalence_from_partition: blocks do not partition the universe");
      }
      covered |= block;
      for (const element a : block) {
        for (const element b : block) {
          r.add(a, b);
        }
      }
    }
    if (covered.size() != n) {
      throw std::invalid_argument("logical::sets::equivalence_from_partition: blocks do not cover the universe");
    }
    return r;
  }

  /*!
   * \brief The equivalence on `{0, …, labels.size()-1}` relating the elements with equal labels (a kernel): a
   *        restricted growth string from `partition_enumerator` gives its partition.
   * \throws std::length_error If there are more than `max_universe` labels.
   */
  [[nodiscard]] constexpr relation equivalence_from_labels(const std::vector<element>& labels)
  {
    relation r {labels.size()};
    for (std::size_t a {0}; a < labels.size(); ++a) {
      for (std::size_t b {0}; b < labels.size(); ++b) {
        if (labels[a] == labels[b]) {
          r.add(static_cast<element>(a), static_cast<element>(b));
        }
      }
    }
    return r;
  }
} // namespace logical::sets

#endif // LOGICAL_SETS_RELATION_HPP

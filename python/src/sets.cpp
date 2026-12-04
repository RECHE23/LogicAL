// LogicAL: the Python extension module, its `sets` layer: binary relations as a type (Relation, immutable from
// Python), their closures, equivalences and partial orders as functions; the counting functions; and the enumerators
// as types that hand out their objects a batch at a time. Elements cross the boundary as indices 0 … n-1; subsets as
// iterables of them going in and as ascending lists coming out. logical.sets is the Python surface over them.
#include "binding.hpp"

#include <logical/sets/sets.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ls = logical::sets;

// A function bound with `def` may take or return a relation itself.
SCIFORGE_WRAPPED(ls::relation)

namespace logical_binding {

  namespace {

    // ----------------------------------------------------------------------------------------------------------------
    // Elements and subsets.
    // ----------------------------------------------------------------------------------------------------------------

    //! A universe size: at most `max_universe`.
    std::size_t read_universe(PyObject  * object,
                              const char* what)
    {
      return read_count(object, what, ls::max_universe);
    }

    //! The subset of `{0, …, universe-1}` an iterable of elements names; IndexError for an element outside it.
    ls::finite_set read_subset(PyObject  * elements,
                               std::size_t universe)
    {
      ls::finite_set s {universe};
      for_each_item(elements, "the subset", [&](PyObject* item) {
                      static_cast<void>(s.insert(read_index(item, "element", universe)));
                    });
      return s;
    }

    //! The subset `object` names, or the whole universe when it is None.
    ls::finite_set read_subset_or_all(PyObject  * object,
                                      std::size_t universe)
    {
      return object == Py_None ? ls::finite_set::full(universe) : read_subset(object, universe);
    }

    ref new_elements(const std::vector<ls::element>& elements)
    {
      return new_int_list(elements);
    }

    ref new_set(const ls::finite_set& s)
    {
      return new_elements(s.elements());
    }

    ref new_optional(const std::optional<ls::element>& x)
    {
      return x ? new_uint(*x) : new_none();
    }

    //! The tuple of `elements`.
    ref new_element_tuple(const std::vector<ls::element>& elements)
    {
      ref tuple {checked(PyTuple_New(static_cast<Py_ssize_t>(elements.size())))};
      for (std::size_t i {0}; i < elements.size(); ++i) {
        PyTuple_SetItem(tuple.get(), static_cast<Py_ssize_t>(i), new_uint(elements[i]).release());
      }
      return tuple;
    }

    //! Whether a computation over an n × n relation releases the GIL: the closures and the orders are at least
    //! quadratic.
    bool releases_gil_square(std::size_t n) noexcept
    {
      return releases_gil(n * n);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Relations.
    // ----------------------------------------------------------------------------------------------------------------

    //! The relation between `{0, …, source-1}` and `{0, …, target-1}` (target None: the same) holding `pairs`.
    ls::relation make_relation(PyObject* source,
                               PyObject* pairs,
                               PyObject* target)
    {
      return translated([&] {
                          const std::size_t a {read_universe(source, "n")};
                          const std::size_t b {target == Py_None ? a : read_universe(target, "m")};
                          ls::relation      r {a, b};
                          for_each_item(pairs, "the pairs", [&](PyObject* item) {
                                          std::vector<PyObject*> parts;
                                          std::vector<ref>       held;
                                          for_each_item(item, "a pair", [&](PyObject* part) {
                                                          held.emplace_back(Py_NewRef(part));
                                                          parts.push_back(part);
                                                        });
                                          if (parts.size() != 2) {
                                            raise(PyExc_ValueError, "a pair must have two elements, got " + std::to_string(parts.size()));
                                          }
                                          const ls::element x {read_index(parts[0], "element", a)};
                                          const ls::element y {read_index(parts[1], "element", b)};
                                          static_cast<void>(r.add(x, y));
                                        });
                          return r;
                        });
    }

    PyObject* source_size(const ls::relation& r)
    {
      return translated([&] { return new_uint(r.source_size()).release(); });
    }

    PyObject* target_size(const ls::relation& r)
    {
      return translated([&] { return new_uint(r.target_size()).release(); });
    }

    PyObject* pair_count(const ls::relation& r)
    {
      return translated([&] { return new_uint(r.size()).release(); });
    }

    PyObject* contains(const ls::relation& r,
                       PyObject          * a,
                       PyObject          * b)
    {
      return translated([&] {
                          const long long x {read_integer(a, "element")};
                          const long long y {read_integer(b, "element")};
                          const bool      inside {x >= 0 && y >= 0 && std::cmp_less(x, r.source_size()) && std::cmp_less(y, r.target_size())};
                          return new_bool(inside && r.contains(static_cast<ls::element>(x), static_cast<ls::element>(y))).release();
                        });
    }

    PyObject* pairs_of(const ls::relation& r)
    {
      return translated([&] {
                          return new_list(r.pairs(), [](const ls::pair& p) { return new_tuple(new_uint(p.first), new_uint(p.second)); })
                                 .release();
                        });
    }

    PyObject* row_of(const ls::relation& r,
                     PyObject          * a)
    {
      return translated([&] { return new_set(r.row(read_index(a, "element", r.source_size()))).release(); });
    }

    PyObject* column_of(const ls::relation& r,
                        PyObject          * b)
    {
      return translated([&] { return new_set(r.column(read_index(b, "element", r.target_size()))).release(); });
    }

    PyObject* domain_of(const ls::relation& r)
    {
      return translated([&] { return new_set(r.domain()).release(); });
    }

    PyObject* range_of(const ls::relation& r)
    {
      return translated([&] { return new_set(r.range()).release(); });
    }

    PyObject* image_of(const ls::relation& r,
                       PyObject          * s)
    {
      return translated([&] { return new_set(r.image(read_subset(s, r.source_size()))).release(); });
    }

    PyObject* preimage_of(const ls::relation& r,
                          PyObject          * s)
    {
      return translated([&] { return new_set(r.preimage(read_subset(s, r.target_size()))).release(); });
    }

    //! A property of the relation, as the member function `Test` decides it (ValueError where it needs a homogeneous
    //! relation and this one is not).
    template <auto Test>
    PyObject* property(const ls::relation& r)
    {
      return translated([&] {
                          const bool holds {without_gil(releases_gil_square(r.source_size()), [&] { return (r.*Test)(); })};
                          return new_bool(holds).release();
                        });
    }

    //! A closure or another relation-valued function of one relation.
    template <auto Make>
    ls::relation derived(const ls::relation& r)
    {
      return translated([&] { return without_gil(releases_gil_square(r.source_size()), [&] { return Make(r); }); });
    }

    ls::relation inverse_of(const ls::relation& r)
    {
      return ls::inverse(r);
    }

    ls::relation reflexive_closure_of(const ls::relation& r)
    {
      return ls::reflexive_closure(r);
    }

    ls::relation symmetric_closure_of(const ls::relation& r)
    {
      return ls::symmetric_closure(r);
    }

    ls::relation transitive_closure_of(const ls::relation& r)
    {
      return ls::transitive_closure(r);
    }

    ls::relation reflexive_transitive_closure_of(const ls::relation& r)
    {
      return ls::reflexive_transitive_closure(r);
    }

    ls::relation hasse_of(const ls::relation& r)
    {
      return ls::hasse_diagram(r);
    }

    ls::relation compose_with(const ls::relation& r,
                              const ls::relation& s)
    {
      return translated([&] {
                          return without_gil(releases_gil_square(r.source_size() + s.target_size()), [&] { return ls::compose(r, s); });
                        });
    }

    ls::relation union_with(const ls::relation& r,
                            const ls::relation& s)
    {
      return translated([&] { return r | s; });
    }

    ls::relation intersection_with(const ls::relation& r,
                                   const ls::relation& s)
    {
      return translated([&] { return r & s; });
    }

    bool relation_equal(const ls::relation& r,
                        const ls::relation& s)
    {
      return r == s;
    }

    std::size_t relation_hash(const ls::relation& r)
    {
      // FNV-1a over the shape and the pairs, in their lexicographic order.
      std::uint64_t h {14695981039346656037ULL};
      const auto    mix = [&h](std::uint64_t value) {
                            h ^= value;
                            h *= 1099511628211ULL;
                          };
      mix(r.source_size());
      mix(r.target_size());
      for (const ls::pair& p : r.pairs()) {
        mix((std::uint64_t {p.first} << 32U) | p.second);
      }
      return static_cast<std::size_t>(h);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Equivalences and orders.
    // ----------------------------------------------------------------------------------------------------------------

    PyObject* equivalence_classes(const ls::relation& r)
    {
      return translated([&] {
                          const std::vector<ls::finite_set> classes {
                            without_gil(releases_gil_square(r.source_size()), [&] { return ls::equivalence_classes(r); })};
                          return new_list(classes, new_set).release();
                        });
    }

    PyObject* equivalence_labels(const ls::relation& r)
    {
      return translated([&] {
                          const std::vector<ls::element> labels {
                            without_gil(releases_gil_square(r.source_size()), [&] { return ls::equivalence_labels(r); })};
                          return new_elements(labels).release();
                        });
    }

    ls::relation from_partition(PyObject* n,
                                PyObject* blocks)
    {
      return translated([&] {
                          const std::size_t           universe {read_universe(n, "n")};
                          std::vector<ls::finite_set> sets;
                          for_each_item(blocks, "the blocks", [&](PyObject* block) { sets.push_back(read_subset(block, universe)); });
                          return ls::equivalence_from_partition(universe, sets);
                        });
    }

    ls::relation from_labels(PyObject* labels)
    {
      return translated([&] {
                          const std::vector<ls::element> values {read_vector<ls::element>(labels, "the labels", [](PyObject* item) {
                                                                                            return static_cast<ls::element>(read_count(item, "a label", ls::max_universe - 1));
                                                                                          })};
                          return ls::equivalence_from_labels(values);
                        });
    }

    //! An order function of a subset (None: the universe) returning a subset.
    template <auto Pick>
    PyObject* order_subset(const ls::relation& order,
                           PyObject          * subset)
    {
      return translated([&] {
                          const ls::finite_set s {read_subset_or_all(subset, order.source_size())};
                          const ls::finite_set picked {without_gil(releases_gil_square(order.source_size()), [&] { return Pick(order, s); })};
                          return new_set(picked).release();
                        });
    }

    //! An order function of a subset (None: the universe) returning an element or nothing.
    template <auto Pick>
    PyObject* order_element(const ls::relation& order,
                            PyObject          * subset)
    {
      return translated([&] {
                          const ls::finite_set               s {read_subset_or_all(subset, order.source_size())};
                          const std::optional<ls::element> x {without_gil(releases_gil_square(order.source_size()), [&] { return Pick(order, s); })};
                          return new_optional(x).release();
                        });
    }

    //! An order predicate of a subset (None: the universe).
    template <auto Test>
    PyObject* order_test(const ls::relation& order,
                         PyObject          * subset)
    {
      return translated([&] {
                          const ls::finite_set s {read_subset_or_all(subset, order.source_size())};
                          return new_bool(without_gil(releases_gil_square(order.source_size()), [&] { return Test(order, s); })).release();
                        });
    }

    ls::finite_set minimal_of(const ls::relation&   o,
                              const ls::finite_set& s)
    {
      return ls::minimal_elements(o, s);
    }

    ls::finite_set maximal_of(const ls::relation&   o,
                              const ls::finite_set& s)
    {
      return ls::maximal_elements(o, s);
    }

    ls::finite_set upper_of(const ls::relation&   o,
                            const ls::finite_set& s)
    {
      return ls::upper_bounds(o, s);
    }

    ls::finite_set lower_of(const ls::relation&   o,
                            const ls::finite_set& s)
    {
      return ls::lower_bounds(o, s);
    }

    std::optional<ls::element> least_of(const ls::relation&   o,
                                        const ls::finite_set& s)
    {
      return ls::least_element(o, s);
    }

    std::optional<ls::element> greatest_of(const ls::relation&   o,
                                           const ls::finite_set& s)
    {
      return ls::greatest_element(o, s);
    }

    std::optional<ls::element> supremum_of(const ls::relation&   o,
                                           const ls::finite_set& s)
    {
      return ls::supremum(o, s);
    }

    std::optional<ls::element> infimum_of(const ls::relation&   o,
                                          const ls::finite_set& s)
    {
      return ls::infimum(o, s);
    }

    bool chain_of(const ls::relation&   o,
                  const ls::finite_set& s)
    {
      return ls::is_chain(o, s);
    }

    bool antichain_of(const ls::relation&   o,
                      const ls::finite_set& s)
    {
      return ls::is_antichain(o, s);
    }

    PyObject* is_lattice(const ls::relation& order)
    {
      return translated([&] {
                          return new_bool(without_gil(releases_gil_square(order.source_size()), [&] { return ls::is_lattice(order); }))
                                 .release();
                        });
    }

    PyObject* linear_extension(const ls::relation& r)
    {
      return translated([&] {
                          return new_elements(without_gil(releases_gil_square(r.source_size()), [&] { return ls::linear_extension(r); }))
                                 .release();
                        });
    }

    PyObject* longest_chain(const ls::relation& order)
    {
      return translated([&] {
                          return new_elements(without_gil(releases_gil_square(order.source_size()), [&] { return ls::longest_chain(order); }))
                                 .release();
                        });
    }

    PyObject* minimum_chain_partition(const ls::relation& order)
    {
      return translated([&] {
                          const std::vector<std::vector<ls::element>> chains {
                            without_gil(releases_gil_square(order.source_size()), [&] { return ls::minimum_chain_partition(order); })};
                          return new_list(chains, new_elements).release();
                        });
    }

    PyObject* maximum_antichain(const ls::relation& order)
    {
      return translated([&] {
                          return new_set(without_gil(releases_gil_square(order.source_size()), [&] { return ls::maximum_antichain(order); }))
                                 .release();
                        });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Counting.
    // ----------------------------------------------------------------------------------------------------------------

    //! A non-negative integer as `std::uint64_t`: ValueError when negative, OverflowError past `long long` (the
    //! counts past it overflow anyway, and logical.sets counts them in Python's integers).
    std::uint64_t read_natural(PyObject  * object,
                               const char* what)
    {
      bool            overflowed {false};
      const long long value      {read_integer(object, what, &overflowed)};
      if (value < 0) {
        raise(PyExc_ValueError, std::string {what} + " must be non-negative");
      }
      if (overflowed) {
        raise(PyExc_OverflowError, std::string {what} + " is too large for a 64-bit count");
      }
      return static_cast<std::uint64_t>(value);
    }

    PyObject* binomial(PyObject* n,
                       PyObject* k)
    {
      return translated([&] { return new_uint(ls::binomial(read_natural(n, "n"), read_natural(k, "k"))).release(); });
    }

    PyObject* factorial(PyObject* n)
    {
      return translated([&] { return new_uint(ls::factorial(read_natural(n, "n"))).release(); });
    }

    PyObject* stirling2(PyObject* n,
                        PyObject* k)
    {
      return translated([&] {
                          const std::uint64_t size {read_natural(n, "n")};
                          const std::uint64_t blocks {read_natural(k, "k")};
                          return new_uint(without_gil(releases_gil(size), [&] { return ls::stirling2(size, blocks); })).release();
                        });
    }

    PyObject* bell(PyObject* n)
    {
      return translated([&] { return new_uint(ls::bell(read_natural(n, "n"))).release(); });
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Enumerators: each hands out its next objects a batch at a time (`take`), which logical.sets turns into a Python
    // iterator; a batch amortises the call over many objects.
    // ----------------------------------------------------------------------------------------------------------------

    //! An enumerator and the flag that keeps it to one call at a time.
    template <class Enumerator>
    struct enumerator_box
    {
      Enumerator        enumerator;
      std::atomic<bool> busy {false};

      explicit enumerator_box(Enumerator e) : enumerator {std::move(e)}
      {}

      // The flag does not move: a box moves only before it is shared (into its Python object).
      enumerator_box(enumerator_box&& other) noexcept : enumerator {std::move(other.enumerator)}
      {}

      enumerator_box(const enumerator_box&)            = delete;
      enumerator_box& operator=(const enumerator_box&) = delete;
      enumerator_box& operator=(enumerator_box&&)      = delete;
      ~enumerator_box()                                = default;
    };

    using power_set_box   = enumerator_box<ls::power_set_enumerator>;
    using combination_box = enumerator_box<ls::combination_enumerator>;
    using permutation_box = enumerator_box<ls::permutation_enumerator>;
    using partition_box   = enumerator_box<ls::partition_enumerator>;
    using product_box     = enumerator_box<ls::product_enumerator>;

    //! The Python object of the enumerator's current object.
    ref current_of(const ls::power_set_enumerator& e)
    {
      return new_element_tuple(e.current().elements());
    }

    ref current_of(const ls::combination_enumerator& e)
    {
      return new_element_tuple(e.current());
    }

    ref current_of(const ls::permutation_enumerator& e)
    {
      return new_element_tuple(e.current());
    }

    ref current_of(const ls::product_enumerator& e)
    {
      return new_element_tuple(e.current());
    }

    ref current_of(const ls::partition_enumerator& e)
    {
      return new_list(e.blocks(), new_elements);
    }

    //! The next `count` objects at most (fewer at the end), the enumerator moved past them.
    template <class Enumerator>
    PyObject* take(enumerator_box<Enumerator>& self,
                   PyObject                  * count)
    {
      return translated([&] {
                          const exclusive   lock {self.busy, "the enumerator"};
                          const std::size_t wanted {read_count(count, "count", std::size_t {1} << 24U)};
                          ref               batch {checked(PyList_New(0))};
                          for (std::size_t i {0}; i < wanted && !self.enumerator.done(); ++i) {
                            const ref item {current_of(self.enumerator)};
                            if (PyList_Append(batch.get(), item.get()) != 0) {
                              throw sb::error_already_set {};
                            }
                            static_cast<void>(self.enumerator.next());
                          }
                          return batch.release();
                        });
    }

    power_set_box make_power_set(PyObject* n,
                                 bool      gray)
    {
      return translated([&] {
                          const std::size_t size {read_universe(n, "n")};
                          return power_set_box {ls::power_set_enumerator {size, gray ? ls::subset_order::gray : ls::subset_order::binary}};
                        });
    }

    combination_box make_combinations(PyObject* n,
                                      PyObject* k)
    {
      return translated([&] {
                          const std::size_t size {read_universe(n, "n")};
                          const std::size_t pick {read_count(k, "r", ls::max_universe)};
                          return combination_box {ls::combination_enumerator {size, pick}};
                        });
    }

    permutation_box make_permutations(PyObject* n)
    {
      return translated([&] { return permutation_box {ls::permutation_enumerator {read_universe(n, "n")}}; });
    }

    partition_box make_partitions(PyObject* n)
    {
      return translated([&] { return partition_box {ls::partition_enumerator {read_universe(n, "n")}}; });
    }

    product_box make_product(PyObject* extents)
    {
      return translated([&] {
                          std::vector<std::size_t> sizes {
                            read_vector<std::size_t>(extents, "the extents", [](PyObject* item) { return read_universe(item, "an extent"); })};
                          return product_box {ls::product_enumerator {std::move(sizes)}};
                        });
    }

    template <class Box>
    void register_take(sb::class_<Box, &sciforge_module_error>& type)
    {
      type.template def<&take<decltype(Box::enumerator)>>(
        "take", "take(count) -> list\nThe next count objects at most (fewer at the end).");
    }
  } // namespace

  void register_sets(module& m)
  {
    m.type<ls::relation>("logical._logical.Relation")
    .def_init<&make_relation>(sb::arg("n"), sb::arg("pairs"), sb::arg("m") = sb::none)
    .def_richcompare<&relation_equal>()
    .def_hash<&relation_hash>()
    .def<&source_size>("source_size", "source_size() -> int\nThe size of the source universe.")
    .def<&target_size>("target_size", "target_size() -> int\nThe size of the target universe.")
    .def<&pair_count>("size", "size() -> int\nThe number of pairs.")
    .def<&contains>("contains", "contains(a, b) -> bool\nWhether a relates to b.")
    .def<&pairs_of>("pairs", "pairs() -> list[tuple[int, int]]\nThe pairs, in lexicographic order.")
    .def<&row_of>("row", "row(a) -> list[int]\nThe successors of a.")
    .def<&column_of>("column", "column(b) -> list[int]\nThe predecessors of b.")
    .def<&domain_of>("domain", "domain() -> list[int]\nThe elements related to something.")
    .def<&range_of>("range", "range() -> list[int]\nThe elements something relates to.")
    .def<&image_of>("image", "image(s) -> list[int]\nThe image of a subset of the source.")
    .def<&preimage_of>("preimage", "preimage(s) -> list[int]\nThe preimage of a subset of the target.")
    .def<&property<&ls::relation::is_reflexive>>("is_reflexive", "is_reflexive() -> bool")
    .def<&property<&ls::relation::is_irreflexive>>("is_irreflexive", "is_irreflexive() -> bool")
    .def<&property<&ls::relation::is_symmetric>>("is_symmetric", "is_symmetric() -> bool")
    .def<&property<&ls::relation::is_antisymmetric>>("is_antisymmetric", "is_antisymmetric() -> bool")
    .def<&property<&ls::relation::is_asymmetric>>("is_asymmetric", "is_asymmetric() -> bool")
    .def<&property<&ls::relation::is_transitive>>("is_transitive", "is_transitive() -> bool")
    .def<&property<&ls::relation::is_connex>>("is_connex", "is_connex() -> bool")
    .def<&property<&ls::relation::is_equivalence>>("is_equivalence", "is_equivalence() -> bool")
    .def<&property<&ls::relation::is_preorder>>("is_preorder", "is_preorder() -> bool")
    .def<&property<&ls::relation::is_partial_order>>("is_partial_order", "is_partial_order() -> bool")
    .def<&property<&ls::relation::is_total_order>>("is_total_order", "is_total_order() -> bool")
    .def<&property<&ls::relation::is_functional>>("is_functional", "is_functional() -> bool")
    .def<&property<&ls::relation::is_left_total>>("is_left_total", "is_left_total() -> bool")
    .def<&property<&ls::relation::is_function>>("is_function", "is_function() -> bool")
    .def<&property<&ls::relation::is_injective>>("is_injective", "is_injective() -> bool")
    .def<&property<&ls::relation::is_surjective>>("is_surjective", "is_surjective() -> bool")
    .def<&property<&ls::relation::is_bijective>>("is_bijective", "is_bijective() -> bool")
    .def<&derived<&inverse_of>>("inverse", "inverse() -> Relation\nThe converse relation.")
    .def<&derived<&reflexive_closure_of>>("reflexive_closure", "reflexive_closure() -> Relation")
    .def<&derived<&symmetric_closure_of>>("symmetric_closure", "symmetric_closure() -> Relation")
    .def<&derived<&transitive_closure_of>>("transitive_closure", "transitive_closure() -> Relation")
    .def<&derived<&reflexive_transitive_closure_of>>("reflexive_transitive_closure",
                                                     "reflexive_transitive_closure() -> Relation")
    .def<&derived<&hasse_of>>("hasse_diagram", "hasse_diagram() -> Relation\nThe covering pairs of a partial order.")
    .def<&compose_with>("compose", "compose(s) -> Relation\nThis relation, then s.")
    .def<&union_with>("union", "union(s) -> Relation")
    .def<&intersection_with>("intersection", "intersection(s) -> Relation")
    .def<&equivalence_classes>("equivalence_classes", "equivalence_classes() -> list[list[int]]")
    .def<&equivalence_labels>("equivalence_labels", "equivalence_labels() -> list[int]")
    .def<&order_subset<&minimal_of>>("minimal_elements", "minimal_elements(s) -> list[int]")
    .def<&order_subset<&maximal_of>>("maximal_elements", "maximal_elements(s) -> list[int]")
    .def<&order_subset<&upper_of>>("upper_bounds", "upper_bounds(s) -> list[int]")
    .def<&order_subset<&lower_of>>("lower_bounds", "lower_bounds(s) -> list[int]")
    .def<&order_element<&least_of>>("least_element", "least_element(s) -> int | None")
    .def<&order_element<&greatest_of>>("greatest_element", "greatest_element(s) -> int | None")
    .def<&order_element<&supremum_of>>("supremum", "supremum(s) -> int | None")
    .def<&order_element<&infimum_of>>("infimum", "infimum(s) -> int | None")
    .def<&order_test<&chain_of>>("is_chain", "is_chain(s) -> bool")
    .def<&order_test<&antichain_of>>("is_antichain", "is_antichain(s) -> bool")
    .def<&is_lattice>("is_lattice", "is_lattice() -> bool")
    .def<&linear_extension>("linear_extension", "linear_extension() -> list[int]")
    .def<&longest_chain>("longest_chain", "longest_chain() -> list[int]")
    .def<&minimum_chain_partition>("minimum_chain_partition", "minimum_chain_partition() -> list[list[int]]")
    .def<&maximum_antichain>("maximum_antichain", "maximum_antichain() -> list[int]");

    m.def<&from_partition>("sets_equivalence_from_partition",
                           "sets_equivalence_from_partition(n, blocks) -> Relation\nThe equivalence whose classes are "
                           "the blocks.",
                           sb::arg("n"), sb::arg("blocks"));
    m.def<&from_labels>("sets_equivalence_from_labels",
                        "sets_equivalence_from_labels(labels) -> Relation\nThe equivalence of equal labels.",
                        sb::arg("labels"));
    m.def<&binomial>("sets_binomial", "sets_binomial(n, k) -> int\nC(n, k), exactly; OverflowError past 64 bits.",
                     sb::arg("n"), sb::arg("k"));
    m.def<&factorial>("sets_factorial", "sets_factorial(n) -> int\nn!; OverflowError past 64 bits.", sb::arg("n"));
    m.def<&stirling2>("sets_stirling2", "sets_stirling2(n, k) -> int\nS(n, k); OverflowError past 64 bits.",
                      sb::arg("n"), sb::arg("k"));
    m.def<&bell>("sets_bell", "sets_bell(n) -> int\nB(n); OverflowError past 64 bits.", sb::arg("n"));

    {
      auto type {m.type<power_set_box>("logical._logical.PowerSetEnumerator")};
      type.def_init<&make_power_set>(sb::arg("n"), sb::arg("gray") = false);
      register_take(type);
    }
    {
      auto type {m.type<combination_box>("logical._logical.CombinationEnumerator")};
      type.def_init<&make_combinations>(sb::arg("n"), sb::arg("r"));
      register_take(type);
    }
    {
      auto type {m.type<permutation_box>("logical._logical.PermutationEnumerator")};
      type.def_init<&make_permutations>(sb::arg("n"));
      register_take(type);
    }
    {
      auto type {m.type<partition_box>("logical._logical.PartitionEnumerator")};
      type.def_init<&make_partitions>(sb::arg("n"));
      register_take(type);
    }
    {
      auto type {m.type<product_box>("logical._logical.ProductEnumerator")};
      type.def_init<&make_product>(sb::arg("extents"));
      register_take(type);
    }
  }
} // namespace logical_binding

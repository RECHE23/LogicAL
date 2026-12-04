// The sets layer's fuzz driver: reads one problem per line on standard input and writes one answer line per problem
// on standard output, for fuzz/sets.py to compare with Python's sets and brute force.
//
// Tokens are separated by blanks. A set over a universe of size U is written `k x1 … xk` (U given by the context); a
// relation R ⊆ A × B is written `A B k a1 b1 … ak bk`. In answers a set is its ascending elements, a relation its
// pairs `a,b` in lexicographic order, an absent element `-`, and the fields of an answer are separated by ` | `
// (an empty set or relation prints as nothing between the separators). An exception thrown by the library prints
// `error`; a line that does not parse prints `parse-error`.
//
//   sets U <set a> <set b>        a|b | a&b | a-b | a^b | ~a | subset proper disjoint | cmp(-1,0,1) | |a|
//   props <rel>                   refl irrefl sym antisym asym trans connex equiv preorder partial total
//                                 (each 0/1, or the single field `-` for a heterogeneous relation)
//                                 | functional left_total function injective surjective bijective
//   views <rel> <set over A> <set over B>
//                                 domain | range | inverse | image(first set) | preimage(second set)
//   compose <rel> <rel>           the composition, first then second
//   closures <rel>                reflexive | symmetric | transitive | reflexive-transitive
//   closure_count <rel>           the number of pairs of the transitive closure
//   classes <rel>                 the equivalence classes, one field each, then `labels` and the class labels
//   partition n c <set>…          the equivalence whose c blocks are the sets (each over n)
//   labels n l1 … ln              the equivalence relating equal labels
//   order <rel>                   hasse | minimal | maximal | least | greatest | lattice | linear extension |
//                                 longest chain | maximum antichain | chains (each `a,b,c`, separated by blanks)
//   bounds <rel> <set>            upper | lower | sup | inf | minimal | maximal | least | greatest | chain antichain
//   linext <rel>                  the lexicographically smallest linear extension of a loop-free-acyclic relation
//   enum power n gray             the subsets (gray 0: binary order, 1: Gray order)
//   enum comb n k | enum perm n | enum part n | enum prod e1 … ek
//                                 the count of items, then each item as `x,y,z` (`-` when empty), blank-separated
//   count binomial n k | count stirling2 n k | count bell n | count factorial n
//                                 the number, or `overflow`
//   function m n v1 … vn          (f : n → m) fixed points | inj surj bij perm | cycles (`a,b,c` each) | inverse
//   fcompose m n v1 … vn p q w1 … wq
//                                 the images of "f then g" for f : n → m and g : q → p
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <logical/sets/sets.hpp>

namespace {

  using logical::sets::element;
  using logical::sets::finite_set;
  using logical::sets::pair;
  using logical::sets::relation;

  struct parse_error : std::runtime_error
  {
    parse_error() : std::runtime_error("parse error")
    {}
  };

  class reader
  {
  public:

    explicit reader(const std::string& line) : in_ {line}
    {}

    std::uint64_t number()
    {
      std::uint64_t v {0};
      if (!(in_ >> v)) {
        throw parse_error {};
      }
      return v;
    }

    std::size_t size()
    {
      return static_cast<std::size_t>(number());
    }

    element elem()
    {
      return static_cast<element>(number());
    }

    std::string word()
    {
      std::string w;
      if (!(in_ >> w)) {
        throw parse_error {};
      }
      return w;
    }

    finite_set set(std::size_t universe)
    {
      const std::size_t    k {size()};
      std::vector<element> xs;
      for (std::size_t i {0}; i < k; ++i) {
        xs.push_back(elem());
      }
      return finite_set {universe, xs};
    }

    relation rel()
    {
      const std::size_t a {size()};
      const std::size_t b {size()};
      const std::size_t k {size()};
      std::vector<pair> pairs;
      for (std::size_t i {0}; i < k; ++i) {
        const element x {elem()};
        const element y {elem()};
        pairs.emplace_back(x, y);
      }
      return relation::from_pairs(a, b, pairs);
    }

    std::vector<element> elems(std::size_t n)
    {
      std::vector<element> out;
      for (std::size_t i {0}; i < n; ++i) {
        out.push_back(elem());
      }
      return out;
    }

  private:

    std::istringstream in_;
  };

  std::string show(const finite_set& s)
  {
    std::string out;
    for (const element x : s) {
      out += (out.empty() ? "" : " ") + std::to_string(x);
    }
    return out;
  }

  std::string show(const relation& r)
  {
    std::string out;
    for (const auto& [a, b] : r.pairs()) {
      out += (out.empty() ? "" : " ") + std::to_string(a) + "," + std::to_string(b);
    }
    return out;
  }

  std::string show(const std::vector<element>& xs,
                   const char                * separator = " ")
  {
    std::string out;
    for (std::size_t i {0}; i < xs.size(); ++i) {
      out += (i == 0 ? "" : separator) + std::to_string(xs[i]);
    }
    return out;
  }

  std::string show(const std::optional<element>& x)
  {
    return x ? std::to_string(*x) : "-";
  }

  std::string item(const std::vector<element>& xs)
  {
    return xs.empty() ? "-" : show(xs, ",");
  }

  std::string bit(bool b)
  {
    return b ? "1" : "0";
  }

  std::string join(const std::vector<std::string>& fields)
  {
    std::string out;
    for (std::size_t i {0}; i < fields.size(); ++i) {
      out += (i == 0 ? "" : " | ") + fields[i];
    }
    return out;
  }

  std::string count_answer(reader& in)
  {
    const std::string what {in.word()};
    try {
      if (what == "binomial") {
        const std::uint64_t n {in.number()};
        return std::to_string(logical::sets::binomial(n, in.number()));
      }
      if (what == "stirling2") {
        const std::uint64_t n {in.number()};
        return std::to_string(logical::sets::stirling2(n, in.number()));
      }
      if (what == "bell") {
        return std::to_string(logical::sets::bell(in.number()));
      }
      if (what == "factorial") {
        return std::to_string(logical::sets::factorial(in.number()));
      }
    } catch (const std::overflow_error&) {
      return "overflow";
    }
    throw parse_error {};
  }

  template <typename Enumerator, typename Show>
  std::string list(Enumerator e,
                   Show       show_item)
  {
    std::size_t count {0};
    std::string items;
    for (; !e.done(); e.next()) {
      items += " " + show_item(e.current());
      ++count;
    }
    return std::to_string(count) + items;
  }

  std::string enum_answer(reader& in)
  {
    using namespace logical::sets;
    const std::string what {in.word()};
    if (what == "power") {
      const std::size_t n     {in.size()};
      const auto        order {in.number() == 1 ? subset_order::gray : subset_order::binary};
      return list(power_set_enumerator {n, order}, [](const finite_set& s) { return item(s.elements()); });
    }
    if (what == "comb") {
      const std::size_t n {in.size()};
      return list(combination_enumerator {n, in.size()}, item);
    }
    if (what == "perm") {
      return list(permutation_enumerator {in.size()}, item);
    }
    if (what == "part") {
      return list(partition_enumerator {in.size()}, item);
    }
    if (what == "prod") {
      std::vector<std::size_t> extents;
      std::size_t              e {0};
      while (true) {
        try {
          e = in.size();
        } catch (const parse_error&) {
          break;
        }
        extents.push_back(e);
      }
      return list(product_enumerator {extents}, item);
    }
    throw parse_error {};
  }

  std::string order_answer(const relation& r)
  {
    std::vector<std::string> chains;
    for (const std::vector<element>& c : minimum_chain_partition(r)) {
      chains.push_back(show(c, ","));
    }
    std::string chain_field;
    for (const std::string& c : chains) {
      chain_field += (chain_field.empty() ? "" : " ") + c;
    }
    return join({show(hasse_diagram(r)), show(minimal_elements(r)), show(maximal_elements(r)), show(least_element(r)),
                 show(greatest_element(r)), bit(is_lattice(r)), show(linear_extension(r)), show(longest_chain(r)),
                 show(maximum_antichain(r)), chain_field});
  }

  std::string function_answer(const logical::sets::function& f)
  {
    std::string fixed;
    try {
      fixed = show(fixed_points(f));
    } catch (const std::invalid_argument&) {
      fixed = "error";
    }
    std::string cycle_field;
    try {
      for (const std::vector<element>& c : cycles(f)) {
        cycle_field += (cycle_field.empty() ? "" : " ") + show(c, ",");
      }
    } catch (const std::invalid_argument&) {
      cycle_field = "error";
    }
    std::string inverse_field;
    try {
      inverse_field = show(inverse(f).images());
    } catch (const std::invalid_argument&) {
      inverse_field = "error";
    }
    return join({fixed,
                 bit(f.is_injective()) + " " + bit(f.is_surjective()) + " " + bit(f.is_bijective()) + " "
                 + bit(f.is_permutation()),
                 cycle_field, inverse_field});
  }

  std::string answer(const std::string& line)
  {
    using namespace logical::sets;
    reader            in      {line};
    const std::string command {in.word()};
    if (command == "sets") {
      const std::size_t u     {in.size()};
      const finite_set  a     {in.set(u)};
      const finite_set  b     {in.set(u)};
      const auto        order {a <=> b};
      const int         cmp   {order < 0 ? -1 : (order > 0 ? 1 : 0)};
      return join({show(a | b), show(a & b), show(a - b), show(a ^ b), show(~a),
                   bit(a.is_subset_of(b)) + " " + bit(a.is_proper_subset_of(b)) + " " + bit(a.is_disjoint_from(b)),
                   std::to_string(cmp), std::to_string(a.size())});
    }
    if (command == "props") {
      const relation r    {in.rel()};
      std::string    endo {"-"};
      if (r.is_homogeneous()) {
        endo = bit(r.is_reflexive()) + " " + bit(r.is_irreflexive()) + " " + bit(r.is_symmetric()) + " "
               + bit(r.is_antisymmetric()) + " " + bit(r.is_asymmetric()) + " " + bit(r.is_transitive()) + " "
               + bit(r.is_connex()) + " " + bit(r.is_equivalence()) + " " + bit(r.is_preorder()) + " "
               + bit(r.is_partial_order()) + " " + bit(r.is_total_order());
      }
      return join({endo, bit(r.is_functional()) + " " + bit(r.is_left_total()) + " " + bit(r.is_function()) + " "
                   + bit(r.is_injective()) + " " + bit(r.is_surjective()) + " " + bit(r.is_bijective())});
    }
    if (command == "views") {
      const relation   r {in.rel()};
      const finite_set s {in.set(r.source_size())};
      const finite_set t {in.set(r.target_size())};
      return join({show(r.domain()), show(r.range()), show(inverse(r)), show(r.image(s)), show(r.preimage(t))});
    }
    if (command == "compose") {
      const relation r {in.rel()};
      const relation s {in.rel()};
      return show(compose(r, s));
    }
    if (command == "closures") {
      const relation r {in.rel()};
      return join({show(reflexive_closure(r)), show(symmetric_closure(r)), show(transitive_closure(r)),
                   show(reflexive_transitive_closure(r))});
    }
    if (command == "closure_count") {
      return std::to_string(transitive_closure(in.rel()).size());
    }
    if (command == "classes") {
      const relation           r {in.rel()};
      std::vector<std::string> fields;
      for (const finite_set& c : equivalence_classes(r)) {
        fields.push_back(show(c));
      }
      fields.push_back("labels " + show(equivalence_labels(r)));
      return join(fields);
    }
    if (command == "partition") {
      const std::size_t       n {in.size()};
      const std::size_t       c {in.size()};
      std::vector<finite_set> blocks;
      for (std::size_t i {0}; i < c; ++i) {
        blocks.push_back(in.set(n));
      }
      return show(equivalence_from_partition(n, blocks));
    }
    if (command == "labels") {
      const std::size_t n {in.size()};
      return show(equivalence_from_labels(in.elems(n)));
    }
    if (command == "order") {
      return order_answer(in.rel());
    }
    if (command == "bounds") {
      const relation   r {in.rel()};
      const finite_set s {in.set(r.source_size())};
      return join({show(upper_bounds(r, s)), show(lower_bounds(r, s)), show(supremum(r, s)), show(infimum(r, s)),
                   show(minimal_elements(r, s)), show(maximal_elements(r, s)), show(least_element(r, s)),
                   show(greatest_element(r, s)), bit(is_chain(r, s)) + " " + bit(is_antichain(r, s))});
    }
    if (command == "linext") {
      return show(linear_extension(in.rel()));
    }
    if (command == "enum") {
      return enum_answer(in);
    }
    if (command == "count") {
      return count_answer(in);
    }
    if (command == "function") {
      const std::size_t m {in.size()};
      const std::size_t n {in.size()};
      return function_answer(function {m, in.elems(n)});
    }
    if (command == "fcompose") {
      const std::size_t m {in.size()};
      const std::size_t n {in.size()};
      const function    f {m, in.elems(n)};
      const std::size_t p {in.size()};
      const std::size_t q {in.size()};
      const function    g {p, in.elems(q)};
      return show(compose(f, g).images());
    }
    throw parse_error {};
  }
} // namespace

int main()
{
  std::ios::sync_with_stdio(false);
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) {
      continue;
    }
    std::string out;
    try {
      out = answer(line);
    } catch (const parse_error&) {
      out = "parse-error";
    } catch (const std::exception&) {
      out = "error";
    }
    std::cout << out << '\n';
  }
  std::cout.flush();
  return 0;
}

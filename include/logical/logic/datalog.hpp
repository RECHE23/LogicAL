/*!
 * \file datalog.hpp
 * \brief Stratified Datalog: facts and rules over constants (atoms and integers), negation as failure on lower
 *        strata, comparisons, evaluated bottom up by semi-naive iteration; queries return their answers as sorted
 *        tuples.
 *
 *        Its one key idea: relations only grow while a stratum is evaluated, so a relation's tuples in insertion
 *        order *are* its history. Round r of the semi-naive iteration sees the tuples below one index as "old" and
 *        those between that index and the next as "new" (the delta), without copying anything. Each literal's bound
 *        columns are known when its rule is planned, so a relation keeps one hash index per set of columns a join
 *        looks it up by, listing the tuples newest first: a lookup restricted to the delta stops as soon as it
 *        reaches an old tuple. Evaluation can be run a bounded number of rounds at a time and resumed.
 *
 *        Syntax is Prolog's (see `parser.hpp`): `edge(a, b).`, `path(X, Y) :- edge(X, Z), path(Z, Y).`,
 *        `?- path(a, X).`. A body is a conjunction of positive literals, negated ones (`\+ p(X)` or `not(p(X))`)
 *        and comparisons (`=`, `\=`, `==`, `\==`, and on integers `<`, `=<`, `>`, `>=`, `=:=`, `=\=`). Rules must be
 *        safe: every variable of the head, of a negated literal and of a comparison must be bound by a positive
 *        literal (or by `=` from a bound term). Function symbols are refused. A relation with no fact and no rule is
 *        empty.
 */
#ifndef LOGICAL_LOGIC_DATALOG_HPP
#define LOGICAL_LOGIC_DATALOG_HPP

#include "parser.hpp"
#include "sld.hpp"
#include "term.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../core/stop.hpp"

namespace logical::logic {

  using ::logical::stop_flag;
  using ::logical::stop_poll_interval;
  using ::logical::stop_requested;

  /*!
   * \brief A Datalog program and, once evaluated, its perfect model.
   *
   *        Adding clauses invalidates the model; `evaluate` (or any query) computes it again from the facts and rules.
   */
  class datalog
  {
  public:

    //! \brief A tuple of constants, each written as a Prolog term (atoms quoted where needed).
    using tuple = std::vector<std::string>;

    constexpr datalog() = default;

    /*!
     * \brief A program read from `source`.
     * \throws parse_error On a syntax error.
     * \throws std::invalid_argument On a clause outside Datalog (see `consult`).
     */
    constexpr explicit datalog(std::string_view source)
    {
      consult(source);
    }

    /*!
     * \brief Adds the facts, rules and queries of `source`.
     * \throws parse_error On a syntax error.
     * \throws std::invalid_argument On a function symbol, a non-ground fact, an unsafe rule, a body construct other
     *         than a conjunction of literals and comparisons, a head that is a built-in, or a directive.
     */
    constexpr void consult(std::string_view source)
    {
      const term_store::mark           start   {store_.top()};
      const std::vector<parsed_clause> clauses {parse_program(store_, source)};
      for (const parsed_clause& c : clauses) {
        if (c.query) {
          queries_.push_back(compile_query(c));
        }
        else {
          add_clause(c.term);
        }
      }
      store_.truncate(start); // the compiled clauses keep constant and relation ids, not terms
      invalidate();
    }

    /*!
     * \brief Computes the perfect model (a no-op when it is up to date).
     * \throws std::invalid_argument When the program is not stratifiable (a relation depends negatively on itself
     *         through a cycle), or a comparison `<`, `=<`, `>`, `>=`, `=:=`, `=\=` meets an atom.
     */
    constexpr void evaluate()
    {
      // Unbounded rounds always reach the fixpoint, so the answer is always true.
      static_cast<void>(evaluate(std::numeric_limits<std::size_t>::max()));
    }

    /*!
     * \brief Advances the computation of the perfect model by at most `max_rounds` rounds of semi-naive iteration
     *        (one round runs every rule of a recursive component once), resuming where the previous call stopped.
     * \param max_rounds The rounds allowed in this call; 0 only reports.
     * \param stop       A pointer to an atomic<bool> stop flag, or nullptr if no flag.
     * \return Whether the model is complete. While it is not, queries finish it first.
     * \throws std::invalid_argument As `evaluate()`.
     */
    constexpr bool evaluate(std::size_t max_rounds,
                            stop_flag   stop = nullptr)
    {
      if (evaluated_) {
        return true;
      }
      if (!progress_.started) {
        progress_         = {};
        progress_.order   = stratify();
        progress_.started = true;
        model_            = base_;
      }
      std::size_t rounds {0};
      while (progress_.component < progress_.order.size()) {
        if (rounds == max_rounds) {
          return false;
        }
        if ((rounds & 0xFFU) == 0) {
          if (stop_requested(stop)) {
            return false;
          }
        }
        if (evaluate_round()) {
          ++progress_.component;
          progress_.round = 0;
        }
        ++rounds;
      }
      evaluated_ = true;
      progress_  = {};
      return true;
    }

    //! \brief Whether the model is up to date with the clauses.
    [[nodiscard]] constexpr bool evaluated() const noexcept
    {
      return evaluated_;
    }

    /*!
     * \brief The answers of a query: the tuples of values of its named variables (in order of first occurrence)
     *        that satisfy its body in the model, sorted (integers before atoms, integers by value, atoms by name)
     *        and without repetition. A query without named variables has one empty tuple when it holds, none
     *        otherwise.
     * \param goal A body, as in a rule (`path(a, X), \+ edge(a, X)`); a leading `?-` and a final `.` are optional.
     * \throws parse_error On a syntax error.
     * \throws std::invalid_argument As `consult` for an unsafe body, and as `evaluate`.
     */
    constexpr std::vector<tuple> query(std::string_view goal)
    {
      const term_store::mark start {store_.top()};
      const parsed_clause    c     {parse_term(store_, goal)};
      const compiled_query   q     {compile_query(c)};
      store_.truncate(start);
      return run_query(q);
    }

    /*!
     * \brief The answers of query `index` of those read by `consult`, as `query` gives them.
     * \throws std::out_of_range When there is no such query.
     * \throws std::invalid_argument As `evaluate`.
     */
    constexpr std::vector<tuple> query(std::size_t index)
    {
      if (index >= queries_.size()) {
        throw std::out_of_range("logical::logic::datalog: no such query");
      }
      return run_query(queries_[index]);
    }

    //! \brief The number of queries read by `consult`.
    [[nodiscard]] constexpr std::size_t query_count() const noexcept
    {
      return queries_.size();
    }

    /*!
     * \brief The tuples of relation `name`/`arity` in the model, sorted as `query` sorts.
     * \throws std::invalid_argument As `evaluate`.
     */
    constexpr std::vector<tuple> facts(std::string_view name,
                                       std::size_t      arity)
    {
      evaluate();
      const std::uint32_t r {find_relation(name, arity)};
      if (r == no_id) {
        return {};
      }
      const relation& rel {model_[r]};
      // A relation holds no duplicate; a zero-arity one holds at most the empty tuple.
      return render(rel.data, arity, rel.count);
    }

    /*!
     * \brief The number of tuples in the model, all relations together.
     * \throws std::invalid_argument As `evaluate`.
     */
    constexpr std::size_t fact_count()
    {
      evaluate();
      std::size_t total {0};
      for (const relation& rel : model_) {
        total += rel.count;
      }
      return total;
    }

    /*!
     * \brief The number of strata: 1 + the longest chain of negative dependencies between relations.
     * \throws std::invalid_argument When the program is not stratifiable.
     */
    [[nodiscard]] constexpr std::size_t strata() const
    {
      const std::vector<std::vector<std::uint32_t>> order {stratify()};
      std::vector<std::size_t>                      level(relations_.size(), 0);
      std::size_t                                   most  {0};
      for (const std::vector<std::uint32_t>& component : order) {
        std::size_t here {0};
        for (const rule& r : rules_) {
          if (!contains(component, r.head.relation)) {
            continue;
          }
          for (const literal& l : r.body) {
            if (l.kind == literal_kind::positive) {
              here = std::max(here, level[l.relation]);
            }
            else if (l.kind == literal_kind::negative) {
              here = std::max(here, level[l.relation] + 1);
            }
          }
        }
        for (const std::uint32_t r : component) {
          level[r] = here;
        }
        most = std::max(most, here);
      }
      return relations_.empty() ? 0 : most + 1;
    }

  private:

    enum class literal_kind : std::uint8_t { positive, negative, compare };
    enum class compare_op : std::uint8_t { unify, same, differ, less, less_equal, greater, greater_equal, num_equal,
                                           num_differ };

    struct argument
    {
      bool          variable {false};
      std::uint32_t id       {0}; //!< A variable index of the rule, or a constant id.
    };
    struct literal
    {
      literal_kind               kind     {literal_kind::positive};
      std::uint32_t              relation {no_id};
      compare_op                 op       {compare_op::unify};
      std::vector<argument>      args;
      std::vector<std::uint32_t> key; //!< A positive literal's columns bound when it is reached, in order.
    };
    struct rule
    {
      literal              head;
      std::vector<literal> body; //!< In evaluation order.
      std::size_t          variables {0};
    };
    struct compiled_query
    {
      rule                       body;   //!< Its head lists the answer variables.
    };
    struct constant
    {
      bool         integer {false};
      std::int64_t value   {0};
      std::string  name;
    };

    //! \brief Mixes a sequence of 32-bit values into a 64-bit hash (never 0, which marks an empty slot).
    [[nodiscard]] static constexpr std::uint64_t mix(std::uint64_t h,
                                                     std::uint32_t v) noexcept
    {
      h  = (h ^ v) * 0x9E3779B97F4A7C15ULL;
      h ^= h >> 32U;
      return h;
    }

    //! \brief The tuples of a relation that agree on some columns, newest first, found by hashing those columns.
    struct column_index
    {
      std::vector<std::uint32_t> columns;    //!< The columns hashed, in order.
      std::vector<std::uint64_t> keys;       //!< Per slot: the hash of the columns' values, or 0 for an empty slot.
      std::vector<std::uint32_t> heads;      //!< Per slot: the newest tuple + 1 with that hash.
      std::vector<std::uint32_t> next;       //!< Per tuple: the next older tuple + 1 with the same hash, or 0.
      std::size_t                used {0};   //!< The slots in use.

      //! \brief The newest tuple + 1 whose columns hash to `key`, or 0.
      [[nodiscard]] constexpr std::uint32_t newest(std::uint64_t key) const
      {
        if (keys.empty()) {
          return 0;
        }
        const std::size_t mask {keys.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(key) & mask};
        while (keys[s] != 0 && keys[s] != key) {
          s = (s + 1) & mask;
        }
        return keys[s] == key ? heads[s] : 0;
      }

      //! \brief Files tuple `t` (0-based) under `key`, the newest of its chain.
      constexpr void link(std::uint64_t key,
                          std::size_t   t)
      {
        if (2 * (used + 1) > keys.size()) {
          grow();
        }
        const std::size_t mask {keys.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(key) & mask};
        while (keys[s] != 0 && keys[s] != key) {
          s = (s + 1) & mask;
        }
        if (keys[s] == 0) {
          keys[s] = key;
          ++used;
        }
        next.push_back(heads[s]);
        heads[s] = static_cast<std::uint32_t>(t + 1);
      }

      constexpr void grow()
      {
        const std::vector<std::uint64_t> old_keys  {std::move(keys)};
        const std::vector<std::uint32_t> old_heads {std::move(heads)};
        keys.assign(std::max<std::size_t>(16, 2 * old_keys.size()), 0);
        heads.assign(keys.size(), 0);
        const std::size_t mask {keys.size() - 1};
        for (std::size_t k {0}; k < old_keys.size(); ++k) {
          if (old_keys[k] != 0) {
            std::size_t s {static_cast<std::size_t>(old_keys[k]) & mask};
            while (keys[s] != 0) {
              s = (s + 1) & mask;
            }
            keys[s]  = old_keys[k];
            heads[s] = old_heads[k];
          }
        }
      }
    };

    //! \brief A set of tuples in insertion order, with a hash set and the indexes its joins use.
    //!
    //!        For one or two columns a slot is the tuple itself, packed in 64 bits (a lookup never reads the tuples;
    //!        no constant id is `no_id`, so all ones marks an empty slot); for more, a hash beside the tuple's index,
    //!        confirmed against the tuple.
    struct relation
    {
      struct slot
      {
        std::uint64_t key   {0};
        std::uint32_t tuple {0}; //!< Tuple index + 1, or 0 for an empty slot.
      };

      std::size_t                arity {0};
      std::size_t                count {0};
      std::vector<std::uint32_t> data;
      std::vector<slot>          slots;   //!< The set, for more than two columns.
      std::vector<std::uint64_t> packed;  //!< The set, for one or two columns.
      std::vector<column_index>  indexes;

      //! \brief The key of `values`: exact for one or two columns, a hash otherwise.
      [[nodiscard]] constexpr std::uint64_t key(std::span<const std::uint32_t> values) const noexcept
      {
        if (arity == 1) {
          return values[0];
        }
        if (arity == 2) {
          return (std::uint64_t {values[0]} << 32U) | values[1];
        }
        std::uint64_t h {0xCBF29CE484222325ULL};
        for (const std::uint32_t v : values) {
          h = mix(h, v);
        }
        return h;
      }

      [[nodiscard]] constexpr bool same(std::size_t                    t,
                                        std::span<const std::uint32_t> values) const
      {
        const std::size_t base {t * arity};
        for (std::size_t c {0}; c < arity; ++c) {
          if (data[base + c] != values[c]) {
            return false;
          }
        }
        return true;
      }

      static constexpr std::uint64_t empty_key {~std::uint64_t {0}};

      //! \brief The packed slot holding `k`, or the empty one where it would go.
      [[nodiscard]] constexpr std::size_t find_packed(std::uint64_t k) const
      {
        const std::size_t mask {packed.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(mix(k, 0x5BD1E995U)) & mask};
        while (packed[s] != empty_key && packed[s] != k) {
          s = (s + 1) & mask;
        }
        return s;
      }

      //! \brief The slot holding `values` (whose key is `k`), or the empty slot where they would go.
      [[nodiscard]] constexpr std::size_t probe(std::span<const std::uint32_t> values,
                                                std::uint64_t                  k) const
      {
        const std::size_t mask {slots.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(mix(k, 0x5BD1E995U)) & mask};
        while (slots[s].tuple != 0 && !same(slots[s].tuple - 1, values)) {
          s = (s + 1) & mask;
        }
        return s;
      }

      [[nodiscard]] constexpr bool contains(std::span<const std::uint32_t> values) const
      {
        if (arity == 0 || count == 0) {
          return count != 0;
        }
        if (arity <= 2) {
          return packed[find_packed(key(values))] != empty_key;
        }
        return slots[probe(values, key(values))].tuple != 0;
      }

      //! \brief The hash of the values of tuple `t`, or of a binding, at the columns of `ix`.
      template <typename Value>
      [[nodiscard]] static constexpr std::uint64_t key_of(const column_index& ix,
                                                          Value               value)
      {
        std::uint64_t h {0x84222325CBF29CE4ULL};
        for (const std::uint32_t c : ix.columns) {
          h = mix(h, value(c));
        }
        return h | 1U;
      }

      //! \brief The position of the index on `columns`, built from the tuples present when it is new.
      constexpr std::size_t index_on(const std::vector<std::uint32_t>& columns)
      {
        for (std::size_t k {0}; k < indexes.size(); ++k) {
          if (indexes[k].columns == columns) {
            return k;
          }
        }
        column_index ix;
        ix.columns = columns;
        for (std::size_t t {0}; t < count; ++t) {
          ix.link(key_of(ix, [&](std::uint32_t c) { return data[(t * arity) + c]; }), t);
        }
        indexes.push_back(std::move(ix));
        return indexes.size() - 1;
      }

      //! \brief Adds a tuple unless present; returns whether it was new.
      constexpr bool insert(std::span<const std::uint32_t> values)
      {
        if (arity == 0) {
          const bool added {count == 0};
          count = 1;
          return added;
        }
        const std::uint64_t k {key(values)};
        if (arity <= 2) {
          if (2 * (count + 1) > packed.size()) {
            const std::vector<std::uint64_t> old {std::move(packed)};
            packed.assign(std::max<std::size_t>(16, 2 * old.size()), empty_key);
            for (const std::uint64_t o : old) {
              if (o != empty_key) {
                packed[find_packed(o)] = o;
              }
            }
          }
          const std::size_t s {find_packed(k)};
          if (packed[s] != empty_key) {
            return false;
          }
          packed[s] = k;
        }
        else {
          if (2 * (count + 1) > slots.size()) {
            const std::vector<slot> old {std::move(slots)};
            slots.assign(std::max<std::size_t>(16, 2 * old.size()), slot {});
            const std::size_t mask      {slots.size() - 1};
            for (const slot& o : old) {
              if (o.tuple != 0) {
                std::size_t s {static_cast<std::size_t>(mix(o.key, 0x5BD1E995U)) & mask};
                while (slots[s].tuple != 0) {
                  s = (s + 1) & mask;
                }
                slots[s] = o;
              }
            }
          }
          const std::size_t s {probe(values, k)};
          if (slots[s].tuple != 0) {
            return false;
          }
          slots[s] = {.key = k, .tuple = static_cast<std::uint32_t>(count + 1)};
        }
        data.insert(data.end(), values.begin(), values.end());
        for (column_index& ix : indexes) {
          ix.link(key_of(ix, [&](std::uint32_t c) { return values[c]; }), count);
        }
        ++count;
        return true;
      }
    };

    // ---- constants and relations ----

    constexpr std::uint32_t constant_id(const term_store& s,
                                        term_id           t)
    {
      std::string key;
      constant    c;
      if (s.is_integer(t)) {
        c.integer = true;
        c.value   = s.value(t);
        key       = "i";
        detail::append_integer(key, c.value);
      }
      else {
        c.name = std::string {s.name(t)};
        key    = "a" + c.name;
      }
      const symbol_id id {constant_keys_.intern(key)};
      if (id == constants_.size()) {
        constants_.push_back(std::move(c));
      }
      return id;
    }

    [[nodiscard]] constexpr std::uint32_t find_relation(std::string_view name,
                                                        std::size_t      arity) const
    {
      for (std::size_t r {0}; r < relations_.size(); ++r) {
        if (relations_[r].first == name && relations_[r].second == arity) {
          return static_cast<std::uint32_t>(r);
        }
      }
      return no_id;
    }

    constexpr std::uint32_t relation_id(std::string_view name,
                                        std::size_t      arity)
    {
      const std::uint32_t found {find_relation(name, arity)};
      if (found != no_id) {
        return found;
      }
      relations_.emplace_back(std::string {name}, arity);
      invalidate(); // the model has no room for it yet
      relation r;
      r.arity = arity;
      base_.push_back(r);
      return static_cast<std::uint32_t>(relations_.size() - 1);
    }

    [[nodiscard]] static constexpr bool contains(const std::vector<std::uint32_t>& v,
                                                 std::uint32_t                     x)
    {
      return std::ranges::find(v, x) != v.end();
    }

    // ---- compilation ----

    struct variable_map
    {
      std::vector<term_id> terms;

      constexpr std::uint32_t index(term_id v)
      {
        for (std::size_t k {0}; k < terms.size(); ++k) {
          if (terms[k] == v) {
            return static_cast<std::uint32_t>(k);
          }
        }
        terms.push_back(v);
        return static_cast<std::uint32_t>(terms.size() - 1);
      }
    };

    [[noreturn]] static void refuse(const std::string& why)
    {
      throw std::invalid_argument("logical::logic::datalog: " + why);
    }

    [[nodiscard]] static constexpr bool is_builtin_name(std::string_view n,
                                                        std::size_t      arity)
    {
      constexpr std::pair<std::string_view, std::size_t> reserved[] {
        {",", 2},   {";", 2},  {"->", 2}, {"=", 2},    {"\\=", 2},  {"==", 2},   {"\\==", 2},  {"is", 2},
        {"<", 2},   {">", 2},  {"=<", 2}, {">=", 2},   {"=:=", 2},  {"=\\=", 2}, {":-", 2},    {"\\+", 1},
        {"not", 1}, {"call", 1}, {":-", 1}, {"?-", 1}, {"true", 0}, {"fail", 0}, {"false", 0}, {"!", 0}};
      return std::ranges::any_of(reserved, [&](const auto& r) { return r.first == n && r.second == arity; });
    }

    constexpr literal atom_literal(const term_store& s,
                                   term_id           t,
                                   variable_map&     vars,
                                   literal_kind      kind)
    {
      if (s.is_variable(t) || s.is_integer(t)) {
        refuse("a literal must be an atom or a compound term");
      }
      literal l;
      l.kind = kind;
      if (is_builtin_name(s.name(t), s.arity(t))) {
        refuse("unsupported construct " + std::string {s.name(t)});
      }
      l.relation = relation_id(s.name(t), s.arity(t));
      for (const term_id a : s.args(t)) {
        l.args.push_back(term_argument(s, a, vars));
      }
      return l;
    }

    constexpr argument term_argument(const term_store& s,
                                     term_id           a,
                                     variable_map&     vars)
    {
      if (s.is_compound(a)) {
        refuse("function symbols are not allowed: " + s.to_string(a));
      }
      if (s.is_variable(a)) {
        return {.variable = true, .id = vars.index(a)};
      }
      return {.variable = false, .id = constant_id(s, a)};
    }

    constexpr void body_literals(const term_store&     s,
                                 term_id               body,
                                 variable_map&         vars,
                                 std::vector<literal>& out)
    {
      std::vector<term_id> pending {body};
      while (!pending.empty()) {
        const term_id g {pending.back()};
        pending.pop_back();
        if (s.is_compound(g) && s.arity(g) == 2 && s.name(g) == ",") {
          pending.push_back(s.arg(g, 1));
          pending.push_back(s.arg(g, 0));
          continue;
        }
        if (s.is_atom(g) && s.name(g) == "true") {
          continue;
        }
        if (s.is_compound(g) && s.arity(g) == 1 && (s.name(g) == "\\+" || s.name(g) == "not")) {
          out.push_back(atom_literal(s, s.arg(g, 0), vars, literal_kind::negative));
          continue;
        }
        if (s.is_compound(g) && s.arity(g) == 2) {
          constexpr std::pair<std::string_view, compare_op> ops[] {
            {"=", compare_op::unify},          {"==", compare_op::same},        {"\\=", compare_op::differ},
            {"\\==", compare_op::differ},      {"<", compare_op::less},         {"=<", compare_op::less_equal},
            {">", compare_op::greater},        {">=", compare_op::greater_equal}, {"=:=", compare_op::num_equal},
            {"=\\=", compare_op::num_differ}};
          bool matched {false};
          for (const auto& [name, op] : ops) {
            if (s.name(g) == name) {
              literal l;
              l.kind = literal_kind::compare;
              l.op   = op;
              l.args = {term_argument(s, s.arg(g, 0), vars), term_argument(s, s.arg(g, 1), vars)};
              out.push_back(std::move(l));
              matched = true;
            }
          }
          if (matched) {
            continue;
          }
        }
        out.push_back(atom_literal(s, g, vars, literal_kind::positive));
      }
    }

    //! \brief Orders a body for evaluation: literals in the order written, each test delayed until its variables
    //!        are bound; throws when one never is or when a head variable is not bound.
    static constexpr std::vector<literal> plan(std::vector<literal> body,
                                               const literal&       head,
                                               std::size_t          variables)
    {
      std::vector<bool>    bound(variables, false);
      std::vector<literal> out;
      std::vector<literal> waiting;
      auto                 is_bound = [&](const argument& a) { return !a.variable || bound[a.id]; };
      auto                 flush    = [&] {
                                        bool progress {true};
                                        while (progress) {
                                          progress = false;
                                          for (std::size_t k {0}; k < waiting.size(); ++k) {
                                            literal&   l     {waiting[k]};
                                            const bool all   {std::ranges::all_of(l.args, is_bound)};
                                            const bool binds {l.kind == literal_kind::compare && l.op == compare_op::unify
                                                              && (is_bound(l.args[0]) || is_bound(l.args[1]))};
                                            if (all || binds) {
                                              for (const argument& a : l.args) {
                                                if (a.variable) {
                                                  bound[a.id] = true;
                                                }
                                              }
                                              out.push_back(std::move(l));
                                              waiting.erase(waiting.begin() + static_cast<std::ptrdiff_t>(k));
                                              progress = true;
                                              break;
                                            }
                                          }
                                        }
                                      };
      for (literal& l : body) {
        if (l.kind == literal_kind::positive) {
          for (std::size_t c {0}; c < l.args.size(); ++c) {
            if (is_bound(l.args[c])) {
              l.key.push_back(static_cast<std::uint32_t>(c));
            }
          }
          for (const argument& a : l.args) {
            if (a.variable) {
              bound[a.id] = true;
            }
          }
          out.push_back(std::move(l));
        }
        else {
          waiting.push_back(std::move(l));
        }
        flush();
      }
      if (!waiting.empty()) {
        refuse("unsafe clause: a variable of a negated literal or a comparison is not bound by a positive literal");
      }
      if (!std::ranges::all_of(head.args, is_bound)) {
        refuse("unsafe clause: a head variable is not bound by the body");
      }
      return out;
    }

    constexpr void add_clause(term_id clause)
    {
      const term_store& s {store_};
      if (s.is_compound(clause) && s.arity(clause) == 1 && s.name(clause) == ":-") {
        refuse("directives are not supported");
      }
      const bool    is_rule {s.is_compound(clause) && s.arity(clause) == 2 && s.name(clause) == ":-"};
      const term_id head    {is_rule ? s.arg(clause, 0) : clause};
      variable_map  vars;
      rule          r;
      r.head = atom_literal(s, head, vars, literal_kind::positive);
      if (is_rule) {
        body_literals(s, s.arg(clause, 1), vars, r.body);
      }
      r.variables = vars.terms.size();
      r.body      = plan(std::move(r.body), r.head, r.variables);
      if (!is_rule || r.body.empty()) {
        std::vector<std::uint32_t> values;
        values.reserve(r.head.args.size());
        for (const argument& a : r.head.args) {
          values.push_back(a.id); // plan() made sure no argument is a variable
        }
        base_[r.head.relation].insert(values);
        return;
      }
      rules_.push_back(std::move(r));
    }

    constexpr compiled_query compile_query(const parsed_clause& c)
    {
      const term_store& s {store_};
      variable_map      vars;
      compiled_query    q;
      body_literals(s, c.term, vars, q.body.body);
      for (const auto& [name, v] : c.variables) {
        if (name.front() != '_') {
          q.body.head.args.push_back({true, vars.index(v)});
        }
      }
      q.body.variables = vars.terms.size();
      q.body.body      = plan(std::move(q.body.body), q.body.head, q.body.variables);
      return q;
    }

    // ---- stratification ----

    //! \brief The strongly connected components of the dependency graph, bodies before heads; throws when a
    //!        component holds a negative dependency.
    [[nodiscard]] constexpr std::vector<std::vector<std::uint32_t>> stratify() const
    {
      const std::size_t                       n {relations_.size()};
      std::vector<std::vector<std::uint32_t>> successors(n);
      for (const rule& r : rules_) {
        for (const literal& l : r.body) {
          if (l.kind != literal_kind::compare) {
            successors[l.relation].push_back(r.head.relation);
          }
        }
      }
      // Tarjan's algorithm, iteratively; components come out heads first, and are reversed at the end.
      std::vector<std::uint32_t>                         index(n, no_id);
      std::vector<std::uint32_t>                         low(n, 0);
      std::vector<bool>                                  on_stack(n, false);
      std::vector<std::uint32_t>                         stack;
      std::vector<std::pair<std::uint32_t, std::size_t>> calls;
      std::vector<std::vector<std::uint32_t>>            components;
      std::uint32_t                                      counter {0};
      auto                                               open = [&](std::uint32_t v) {
                                                                  index[v] = low[v] = counter++;
                                                                  stack.push_back(v);
                                                                  on_stack[v] = true;
                                                                  calls.emplace_back(v, 0);
                                                                };
      for (std::uint32_t root {0}; root < n; ++root) {
        if (index[root] != no_id) {
          continue;
        }
        open(root);
        while (!calls.empty()) {
          auto& [v, edge] {calls.back()};
          if (edge < successors[v].size()) {
            const std::uint32_t w {successors[v][edge++]};
            if (index[w] == no_id) {
              open(w);
            }
            else if (on_stack[w]) {
              low[v] = std::min(low[v], index[w]);
            }
            continue;
          }
          const std::uint32_t done {v};
          calls.pop_back();
          if (!calls.empty()) {
            low[calls.back().first] = std::min(low[calls.back().first], low[done]);
          }
          if (low[done] == index[done]) {
            std::vector<std::uint32_t> component;
            bool                       closed {false};
            while (!closed) {
              const std::uint32_t w {stack.back()};
              stack.pop_back();
              on_stack[w] = false;
              component.push_back(w);
              closed = w == done;
            }
            components.push_back(std::move(component));
          }
        }
      }
      std::ranges::reverse(components);
      std::vector<std::uint32_t> component_of(n, 0);
      for (std::size_t c {0}; c < components.size(); ++c) {
        for (const std::uint32_t r : components[c]) {
          component_of[r] = static_cast<std::uint32_t>(c);
        }
      }
      for (const rule& r : rules_) {
        for (const literal& l : r.body) {
          if (l.kind == literal_kind::negative && component_of[l.relation] == component_of[r.head.relation]) {
            refuse("the program is not stratifiable: " + relations_[r.head.relation].first
                   + " depends negatively on itself through " + relations_[l.relation].first);
          }
        }
      }
      return components;
    }

    // ---- evaluation ----

    //! \brief Where a join's results go.
    struct sink
    {
      const literal*              head     {nullptr}; //!< The tuple built from each binding.
      std::vector<std::uint32_t>* rows     {nullptr}; //!< Appended here, flat, or else added to the head's relation.
      std::vector<std::uint32_t>  values;
      std::size_t                 produced {0};       //!< The rows appended.
    };
    struct range
    {
      std::size_t low  {0};
      std::size_t high {0};
    };

    //! \brief Where an evaluation stands between two calls of `evaluate(max_rounds)`.
    struct evaluation
    {
      bool                                    started   {false};
      std::vector<std::vector<std::uint32_t>> order;            //!< The components, bodies before heads.
      std::size_t                             component {0};    //!< The component being evaluated.
      std::size_t                             round     {0};    //!< Its rounds done.
      std::vector<std::size_t>                old_end;          //!< Per relation: the tuples before the delta.
      std::vector<std::size_t>                new_end;          //!< Per relation: the tuples up to the delta's end.
    };

    constexpr void invalidate() noexcept
    {
      evaluated_ = false;
      progress_  = {};
    }

    //! \brief Whether the test `l` holds under `binding` (binding a variable for `=`).
    [[nodiscard]] constexpr bool test(const literal&              l,
                                      std::vector<std::uint32_t>& binding)
    {
      auto value = [&](const argument& a) { return a.variable ? binding[a.id] : a.id; };
      if (l.kind == literal_kind::negative) {
        scratch_.clear();
        for (const argument& a : l.args) {
          scratch_.push_back(value(a));
        }
        return !model_[l.relation].contains(scratch_);
      }
      const std::uint32_t x {value(l.args[0])};
      const std::uint32_t y {value(l.args[1])};
      switch (l.op) {
        case compare_op::unify:
          if (x == no_id) {
            binding[l.args[0].id] = y;
            return true;
          }
          if (y == no_id) {
            binding[l.args[1].id] = x;
            return true;
          }
          return x == y;
        case compare_op::same:
          return x == y;
        case compare_op::differ:
          return x != y;
        default:
          break;
      }
      const constant& cx {constants_[x]};
      const constant& cy {constants_[y]};
      if (!cx.integer || !cy.integer) {
        refuse("arithmetic comparison of an atom");
      }
      switch (l.op) {
        case compare_op::less:
          return cx.value < cy.value;
        case compare_op::less_equal:
          return cx.value <= cy.value;
        case compare_op::greater:
          return cx.value > cy.value;
        case compare_op::greater_equal:
          return cx.value >= cy.value;
        case compare_op::num_equal:
          return cx.value == cy.value;
        default: // num_differ
          return cx.value != cy.value;
      }
    }

    //! \brief Builds the indexes the positive literals of `body` are looked up by, before a join runs: a join
    //!        never creates one, which would move the indexes an outer level is walking.
    constexpr void prepare(const std::vector<literal>& body)
    {
      for (const literal& l : body) {
        if (l.kind == literal_kind::positive && !l.key.empty()) {
          (void)model_[l.relation].index_on(l.key);
        }
      }
    }

    //! \brief Matches tuple `t` of `rel` against `l` under `binding` and, when it fits, joins the rest of the body.
    constexpr void try_tuple(const std::vector<literal>& body,
                             std::size_t                 level,
                             std::vector<std::uint32_t>& binding,
                             const std::vector<range>&   ranges,
                             sink&                       out,
                             std::size_t                 t)
    {
      const literal&    l    {body[level]};
      const relation&   rel  {model_[l.relation]};
      const std::size_t mark {trail_.size()};
      const std::size_t base {t * rel.arity};
      bool              ok   {true};
      for (std::size_t c {0}; c < rel.arity && ok; ++c) {
        const argument&     a {l.args[c]};
        const std::uint32_t v {rel.data[base + c]};
        if (!a.variable) {
          ok = v == a.id;
        }
        else if (binding[a.id] == no_id) {
          binding[a.id] = v;
          trail_.push_back(a.id);
        }
        else {
          ok = binding[a.id] == v;
        }
      }
      if (ok) {
        join(body, level + 1, binding, ranges, out);
      }
      while (trail_.size() > mark) {
        binding[trail_.back()] = no_id;
        trail_.pop_back();
      }
    }

    /*!
     * \brief Enumerates the bindings satisfying `body[level…]` given `binding`, each positive literal `k` read from
     *        the tuples in `ranges[k]`; at each complete binding, the tuple of `out.head` is appended to `out.rows`,
     *        or without rows added to the head's relation.
     */
    constexpr void join(const std::vector<literal>& body,
                        std::size_t                 level,
                        std::vector<std::uint32_t>& binding,
                        const std::vector<range>&   ranges,
                        sink&                       out)
    {
      if (level == body.size()) {
        out.values.clear();
        for (const argument& a : out.head->args) {
          out.values.push_back(a.variable ? binding[a.id] : a.id);
        }
        if (out.rows != nullptr) {
          out.rows->insert(out.rows->end(), out.values.begin(), out.values.end());
          ++out.produced;
        }
        else {
          model_[out.head->relation].insert(out.values);
        }
        return;
      }
      const literal& l {body[level]};
      if (l.kind != literal_kind::positive) {
        // Only `=` binds, and only one variable: the one unbound before the test.
        std::uint32_t unbound {no_id};
        for (const argument& a : l.args) {
          if (a.variable && binding[a.id] == no_id) {
            unbound = a.id;
          }
        }
        if (test(l, binding)) {
          join(body, level + 1, binding, ranges, out);
        }
        if (unbound != no_id) {
          binding[unbound] = no_id;
        }
        return;
      }
      relation&   rel {model_[l.relation]};
      const range rg  {ranges[level]};
      if (rel.arity == 0) {
        if (rg.low < rg.high) {
          join(body, level + 1, binding, ranges, out);
        }
        return;
      }
      if (l.key.empty()) {
        for (std::size_t t {rg.low}; t < rg.high; ++t) {
          try_tuple(body, level, binding, ranges, out, t);
        }
        return;
      }
      const std::size_t   k   {rel.index_on(l.key)};
      const std::uint64_t key {relation::key_of(rel.indexes[k], [&](std::uint32_t c) {
                                                  const argument& a {l.args[c]};
                                                  return a.variable ? binding[a.id] : a.id;
                                                })};
      for (std::uint32_t t {rel.indexes[k].newest(key)}; t != 0; t = rel.indexes[k].next[t - 1]) {
        if (t - 1 < rg.low) {
          break; // the chain runs newest first
        }
        if (t - 1 < rg.high) {
          try_tuple(body, level, binding, ranges, out, t - 1);
        }
      }
    }

    /*!
     * \brief One round of the component `progress_` stands at: every rule once on the full relations in the first
     *        round, then once per recursive literal on its delta.
     * \return Whether the component has reached its fixpoint.
     */
    constexpr bool evaluate_round()
    {
      const std::vector<std::uint32_t>& component {progress_.order[progress_.component]};
      std::vector<const rule*>          rules;
      for (const rule& r : rules_) {
        if (contains(component, r.head.relation)) {
          rules.push_back(&r);
        }
      }
      if (rules.empty()) {
        return true;
      }
      std::vector<std::size_t>& old_end {progress_.old_end};
      std::vector<std::size_t>& new_end {progress_.new_end};
      const bool                first   {progress_.round == 0};
      if (first) {
        old_end.assign(model_.size(), 0);
        new_end.assign(model_.size(), 0);
        for (std::size_t r {0}; r < model_.size(); ++r) {
          new_end[r] = model_[r].count;
        }
        for (const rule* r : rules) {
          prepare(r->body);
        }
      }
      for (const std::uint32_t r : component) {
        new_end[r] = model_[r].count;
      }
      for (const rule* r : rules) {
        sink                       emit {.head = &r->head, .rows = nullptr, .values = {}, .produced = 0};
        std::vector<std::uint32_t> binding(r->variables, no_id);
        std::vector<range>         ranges(r->body.size());
        for (std::size_t k {0}; k < r->body.size(); ++k) {
          const literal& l {r->body[k]};
          ranges[k] = {.low = 0, .high = l.kind == literal_kind::positive ? new_end[l.relation] : 0};
        }
        if (first) {
          join(r->body, 0, binding, ranges, emit);
          continue;
        }
        for (std::size_t d {0}; d < r->body.size(); ++d) {
          const literal& l {r->body[d]};
          if (l.kind != literal_kind::positive || !contains(component, l.relation)) {
            continue;
          }
          for (std::size_t k {0}; k < r->body.size(); ++k) {
            const std::uint32_t rel       {r->body[k].relation};
            const bool          recursive {r->body[k].kind == literal_kind::positive && contains(component, rel)};
            if (!recursive) {
              continue;
            }
            if (k < d) {
              ranges[k] = {.low = 0, .high = old_end[rel]};
            }
            else if (k == d) {
              ranges[k] = {.low = old_end[rel], .high = new_end[rel]};
            }
            else {
              ranges[k] = {.low = 0, .high = new_end[rel]};
            }
          }
          if (ranges[d].low < ranges[d].high) {
            join(r->body, 0, binding, ranges, emit);
          }
        }
      }
      ++progress_.round;
      bool grew {false};
      for (const std::uint32_t r : component) {
        old_end[r] = new_end[r];
        grew       = grew || model_[r].count > new_end[r];
      }
      return !grew;
    }

    //! \brief Ranks the constants in the order answers are sorted by (integers by value, then atoms by name) and
    //!        writes each once; both are kept until a constant is added.
    constexpr void rank_constants()
    {
      if (rank_.size() == constants_.size()) {
        return;
      }
      std::vector<std::uint32_t> order(constants_.size());
      for (std::size_t c {0}; c < order.size(); ++c) {
        order[c] = static_cast<std::uint32_t>(c);
      }
      std::ranges::sort(order, [this](std::uint32_t a, std::uint32_t b) {
                          const constant& x {constants_[a]};
                          const constant& y {constants_[b]};
                          if (x.integer != y.integer) {
                            return x.integer;
                          }
                          return x.integer ? x.value < y.value : x.name < y.name;
                        });
      rank_.assign(order.size(), 0);
      for (std::size_t r {0}; r < order.size(); ++r) {
        rank_[order[r]] = static_cast<std::uint32_t>(r);
      }
      by_rank_ = std::move(order);
      text_.clear();
      for (const constant& c : constants_) {
        std::string text;
        if (c.integer) {
          detail::append_integer(text, c.value);
        }
        else {
          detail::append_atom(text, c.name);
        }
        text_.push_back(std::move(text));
      }
    }

    /*!
     * \brief The `rows` tuples of `width` constants stored flat in `values`, sorted, written, and without repeats when
     *        `distinct` is asked for.
     */
    constexpr std::vector<tuple> render(const std::vector<std::uint32_t>& values,
                                        std::size_t                       width,
                                        std::size_t                       rows)
    {
      if (width == 0) {
        return std::vector<tuple>(std::min<std::size_t>(rows, 1));
      }
      rank_constants();
      // Each row as its constants' ranks: sorting ranks sorts in the answers' order. One or two columns pack into a
      // 64-bit key; wider rows sort a permutation.
      std::vector<std::uint32_t> ranked(values.size());
      for (std::size_t k {0}; k < values.size(); ++k) {
        ranked[k] = rank_[values[k]];
      }
      std::vector<std::size_t> order(rows);
      if (width <= 2) {
        std::vector<std::uint64_t> keys(rows);
        for (std::size_t r {0}; r < rows; ++r) {
          keys[r] = width == 1 ? ranked[r] : (std::uint64_t {ranked[2 * r]} << 32U) | ranked[(2 * r) + 1];
        }
        std::ranges::sort(keys);
        keys.erase(std::ranges::unique(keys).begin(), keys.end());
        order.resize(keys.size());
        ranked.resize(keys.size() * width);
        for (std::size_t r {0}; r < keys.size(); ++r) {
          order[r] = r;
          if (width == 1) {
            ranked[r] = static_cast<std::uint32_t>(keys[r]);
          }
          else {
            ranked[2 * r]       = static_cast<std::uint32_t>(keys[r] >> 32U);
            ranked[(2 * r) + 1] = static_cast<std::uint32_t>(keys[r]);
          }
        }
      }
      else {
        for (std::size_t r {0}; r < rows; ++r) {
          order[r] = r;
        }
        const auto row = [&](std::size_t r) {
                           return std::span<const std::uint32_t> {ranked}.subspan(r * width, width);
                         };
        std::ranges::sort(order, [&](std::size_t a, std::size_t b) { return std::ranges::lexicographical_compare(row(a), row(b)); });
        order.erase(std::ranges::unique(order, [&](std::size_t a, std::size_t b) { return std::ranges::equal(row(a), row(b)); })
                    .begin(),
                    order.end());
      }
      std::vector<tuple> out;
      out.reserve(order.size());
      for (const std::size_t r : order) {
        tuple t;
        t.reserve(width);
        for (std::size_t c {0}; c < width; ++c) {
          t.push_back(text_[by_rank_[ranked[(r * width) + c]]]);
        }
        out.push_back(std::move(t));
      }
      return out;
    }

    constexpr std::vector<tuple> run_query(const compiled_query& q)
    {
      evaluate();
      prepare(q.body.body);
      std::vector<std::uint32_t> rows;
      sink                       emit {.head = &q.body.head, .rows = &rows, .values = {}, .produced = 0};
      std::vector<std::uint32_t> binding(q.body.variables, no_id);
      std::vector<range>         ranges;
      ranges.reserve(q.body.body.size());
      for (const literal& l : q.body.body) {
        ranges.push_back({.low = 0, .high = l.kind == literal_kind::positive ? model_[l.relation].count : 0});
      }
      join(q.body.body, 0, binding, ranges, emit);
      return render(rows, q.body.head.args.size(), emit.produced);
    }

    term_store                                       store_;
    symbol_table                                     constant_keys_;
    std::vector<constant>                            constants_;
    std::vector<std::pair<std::string, std::size_t>> relations_;
    std::vector<relation>                            base_;
    std::vector<relation>                            model_;
    std::vector<rule>                                rules_;
    std::vector<compiled_query>                      queries_;
    bool                                             evaluated_ {false};
    evaluation                                       progress_;
    std::vector<std::uint32_t>                       trail_;   //!< The variables a join bound, to unbind.
    std::vector<std::uint32_t>                       scratch_; //!< A negated literal's values.
    std::vector<std::uint32_t>                       rank_;    //!< Per constant: its rank in the answers' order.
    std::vector<std::uint32_t>                       by_rank_; //!< Per rank: the constant.
    std::vector<std::string>                         text_;    //!< Per constant: its text.
  };
} // namespace logical::logic

#endif // LOGICAL_LOGIC_DATALOG_HPP

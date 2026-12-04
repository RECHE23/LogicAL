/*!
 * \file datalog.hpp
 * \brief Stratified Datalog: facts and rules over constants (atoms and integers), negation as failure on lower
 *        strata, comparisons, evaluated bottom up by semi-naive iteration; queries return their answers as sorted
 *        tuples.
 *
 *        Its one key idea: relations only grow while a stratum is evaluated, so a relation's tuples in insertion
 *        order *are* its history. Round r of the semi-naive iteration sees the tuples below one index as "old" and
 *        those between that index and the next as "new" (the delta), without copying anything; per-column hash
 *        indices list the tuples newest first, so a lookup restricted to the delta stops as soon as it reaches an
 *        old tuple.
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
#include "term.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logical::logic {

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
      evaluated_ = false;
    }

    /*!
     * \brief Computes the perfect model (a no-op when it is up to date).
     * \throws std::invalid_argument When the program is not stratifiable (a relation depends negatively on itself
     *         through a cycle), or a comparison `<`, `=<`, `>`, `>=`, `=:=`, `=\=` meets an atom.
     */
    constexpr void evaluate()
    {
      if (evaluated_) {
        return;
      }
      const std::vector<std::vector<std::uint32_t>> order {stratify()};
      model_ = base_;
      for (const std::vector<std::uint32_t>& component : order) {
        evaluate_component(component);
      }
      evaluated_ = true;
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
      const std::uint32_t                     r {find_relation(name, arity)};
      std::vector<std::vector<std::uint32_t>> rows;
      if (r != no_id) {
        const relation& rel {model_[r]};
        for (std::size_t t {0}; t < rel.count; ++t) {
          rows.emplace_back(rel.row(t).begin(), rel.row(t).end());
        }
      }
      return render(std::move(rows));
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
      literal_kind          kind     {literal_kind::positive};
      std::uint32_t         relation {no_id};
      compare_op            op       {compare_op::unify};
      std::vector<argument> args;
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

    //! \brief A set of tuples in insertion order, with a hash set, and per column the tuples holding each value
    //!        chained newest first (constant ids are dense, so a column's chain heads are indexed by the value).
    struct relation
    {
      std::size_t                             arity {0};
      std::size_t                             count {0};
      std::vector<std::uint32_t>              data;
      std::vector<std::uint32_t>              slots; //!< Tuple index + 1, or 0 for an empty slot.
      std::vector<std::vector<std::uint32_t>> heads; //!< Per column, per value: the newest tuple + 1, or 0.
      std::vector<std::vector<std::uint32_t>> next;  //!< Per column, per tuple: the next older tuple + 1, or 0.

      [[nodiscard]] constexpr std::span<const std::uint32_t> row(std::size_t t) const
      {
        return std::span<const std::uint32_t> {data}.subspan(t * arity, arity);
      }

      [[nodiscard]] static constexpr std::uint64_t hash(std::span<const std::uint32_t> values) noexcept
      {
        std::uint64_t h {0xCBF29CE484222325ULL};
        for (const std::uint32_t v : values) {
          h ^= v;
          h *= 0x100000001B3ULL;
          h ^= h >> 29U;
        }
        return h;
      }

      [[nodiscard]] constexpr bool contains(std::span<const std::uint32_t> values) const
      {
        if (arity == 0 || count == 0) {
          return count != 0;
        }
        const std::size_t mask {slots.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(hash(values)) & mask};
        while (slots[s] != 0) {
          const auto stored {row(slots[s] - 1)};
          if (std::equal(stored.begin(), stored.end(), values.begin())) {
            return true;
          }
          s = (s + 1) & mask;
        }
        return false;
      }

      //! \brief The newest tuple + 1 whose column `c` holds `value`, or 0.
      [[nodiscard]] constexpr std::uint32_t newest(std::size_t   c,
                                                   std::uint32_t value) const
      {
        return value < heads[c].size() ? heads[c][value] : 0;
      }

      //! \brief Adds a tuple unless present; returns whether it was new.
      constexpr bool insert(std::span<const std::uint32_t> values)
      {
        if (contains(values)) {
          return false;
        }
        ++count;
        if (arity == 0) {
          return true;
        }
        data.insert(data.end(), values.begin(), values.end());
        if (2 * count > slots.size()) {
          slots.assign(std::max<std::size_t>(16, std::bit_ceil(4 * count)), 0);
          for (std::size_t t {0}; t + 1 < count; ++t) {
            place(t);
          }
        }
        place(count - 1);
        for (std::size_t c {0}; c < arity; ++c) {
          const std::uint32_t v {values[c]};
          if (heads[c].size() <= v) {
            heads[c].resize(static_cast<std::size_t>(v) + 1 + (heads[c].size() / 2), 0);
          }
          next[c].push_back(heads[c][v]);
          heads[c][v] = static_cast<std::uint32_t>(count);
        }
        return true;
      }

      constexpr void place(std::size_t t)
      {
        const std::size_t mask {slots.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(hash(row(t))) & mask};
        while (slots[s] != 0) {
          s = (s + 1) & mask;
        }
        slots[s] = static_cast<std::uint32_t>(t + 1);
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
      evaluated_ = false; // the model has no room for it yet
      relation r;
      r.arity = arity;
      r.heads.resize(arity);
      r.next.resize(arity);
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
      const literal*                           head {nullptr}; //!< The tuple built from each binding.
      std::vector<std::vector<std::uint32_t>>* rows {nullptr}; //!< Collected here, or else added to the relation.
      std::vector<std::uint32_t>               values;
    };
    struct range
    {
      std::size_t low  {0};
      std::size_t high {0};
    };

    //! \brief Whether the test `l` holds under `binding` (binding a variable for `=`).
    [[nodiscard]] constexpr bool test(const literal&              l,
                                      std::vector<std::uint32_t>& binding) const
    {
      auto value = [&](const argument& a) { return a.variable ? binding[a.id] : a.id; };
      if (l.kind == literal_kind::negative) {
        std::vector<std::uint32_t> values;
        values.reserve(l.args.size());
        for (const argument& a : l.args) {
          values.push_back(value(a));
        }
        return !model_[l.relation].contains(values);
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

    /*!
     * \brief Enumerates the bindings satisfying `body[level…]` given `binding`, each positive literal `k` read from
     *        the tuples in `ranges[k]`; at each complete binding, the tuple of `out.head` is added to `out.rows`, or
     *        without rows to the head's relation.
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
          out.rows->push_back(out.values);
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
      const relation& rel {model_[l.relation]};
      const range     rg  {ranges[level]};
      if (rel.arity == 0) {
        if (rg.low < rg.high) {
          join(body, level + 1, binding, ranges, out);
        }
        return;
      }
      std::size_t   key_column {rel.arity};
      std::uint32_t key_value  {0};
      for (std::size_t c {0}; c < rel.arity; ++c) {
        const argument&     a {l.args[c]};
        const std::uint32_t v {a.variable ? binding[a.id] : a.id};
        if (v != no_id) {
          key_column = c;
          key_value  = v;
          break;
        }
      }
      std::vector<std::uint32_t> fresh;
      auto                       try_tuple = [&](std::size_t t) {
                                               const auto row {rel.row(t)};
                                               fresh.clear();
                                               bool ok        {true};
                                               for (std::size_t c {0}; c < rel.arity && ok; ++c) {
                                                 const argument& a {l.args[c]};
                                                 if (!a.variable) {
                                                   ok = row[c] == a.id;
                                                 }
                                                 else if (binding[a.id] == no_id) {
                                                   binding[a.id] = row[c];
                                                   fresh.push_back(a.id);
                                                 }
                                                 else {
                                                   ok = binding[a.id] == row[c];
                                                 }
                                               }
                                               if (ok) {
                                                 join(body, level + 1, binding, ranges, out);
                                               }
                                               for (const std::uint32_t v : fresh) {
                                                 binding[v] = no_id;
                                               }
                                             };
      if (key_column == rel.arity) {
        for (std::size_t t {rg.low}; t < rg.high; ++t) {
          try_tuple(t);
        }
        return;
      }
      for (std::uint32_t t {rel.newest(key_column, key_value)}; t != 0; t = rel.next[key_column][t - 1]) {
        if (t - 1 < rg.low) {
          break; // the chain runs newest first
        }
        if (t - 1 < rg.high) {
          try_tuple(t - 1);
        }
      }
    }

    //! \brief Runs the rules of one component of the dependency graph to their fixpoint, semi-naively.
    constexpr void evaluate_component(const std::vector<std::uint32_t>& component)
    {
      std::vector<const rule*> rules;
      for (const rule& r : rules_) {
        if (contains(component, r.head.relation)) {
          rules.push_back(&r);
        }
      }
      if (rules.empty()) {
        return;
      }
      std::vector<std::size_t> old_end(model_.size(), 0);
      std::vector<std::size_t> new_end(model_.size(), 0);
      for (std::size_t r {0}; r < model_.size(); ++r) {
        new_end[r] = model_[r].count;
      }
      bool first_round {true};
      while (true) {
        for (const std::uint32_t r : component) {
          new_end[r] = model_[r].count;
        }
        for (const rule* r : rules) {
          sink                       emit {.head = &r->head, .rows = nullptr, .values = {}};
          std::vector<std::uint32_t> binding(r->variables, no_id);
          std::vector<range>         ranges(r->body.size());
          for (std::size_t k {0}; k < r->body.size(); ++k) {
            const literal& l {r->body[k]};
            ranges[k] = {.low = 0, .high = l.kind == literal_kind::positive ? new_end[l.relation] : 0};
          }
          if (first_round) {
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
        first_round = false;
        bool grew {false};
        for (const std::uint32_t r : component) {
          old_end[r] = new_end[r];
          grew       = grew || model_[r].count > new_end[r];
        }
        if (!grew) {
          return;
        }
      }
    }

    //! \brief Whether constant `a` comes before constant `b`: integers by value, then atoms by name.
    [[nodiscard]] constexpr bool before(std::uint32_t a,
                                        std::uint32_t b) const
    {
      const constant& x {constants_[a]};
      const constant& y {constants_[b]};
      if (x.integer != y.integer) {
        return x.integer;
      }
      return x.integer ? x.value < y.value : x.name < y.name;
    }

    [[nodiscard]] constexpr std::vector<tuple> render(std::vector<std::vector<std::uint32_t>> rows) const
    {
      auto less = [this](const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b) {
                    for (std::size_t k {0}; k < a.size(); ++k) {
                      if (a[k] != b[k]) {
                        return before(a[k], b[k]);
                      }
                    }
                    return false;
                  };
      std::ranges::sort(rows, less);
      rows.erase(std::ranges::unique(rows).begin(), rows.end());
      std::vector<tuple> out;
      for (const std::vector<std::uint32_t>& row : rows) {
        tuple t;
        for (const std::uint32_t c : row) {
          std::string text;
          if (constants_[c].integer) {
            detail::append_integer(text, constants_[c].value);
          }
          else {
            detail::append_atom(text, constants_[c].name);
          }
          t.push_back(std::move(text));
        }
        out.push_back(std::move(t));
      }
      return out;
    }

    constexpr std::vector<tuple> run_query(const compiled_query& q)
    {
      evaluate();
      std::vector<std::vector<std::uint32_t>> rows;
      sink                                    emit {.head = &q.body.head, .rows = &rows, .values = {}};
      std::vector<std::uint32_t>              binding(q.body.variables, no_id);
      std::vector<range>                      ranges;
      ranges.reserve(q.body.body.size());
      for (const literal& l : q.body.body) {
        ranges.push_back({0, l.kind == literal_kind::positive ? model_[l.relation].count : 0});
      }
      join(q.body.body, 0, binding, ranges, emit);
      return render(std::move(rows));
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
  };
} // namespace logical::logic

#endif // LOGICAL_LOGIC_DATALOG_HPP

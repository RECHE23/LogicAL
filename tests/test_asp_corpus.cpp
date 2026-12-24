// Programs from the comparative fuzzing (fuzz/asp.py) that reach grounding and solving paths the hand-written tests
// do not: aggregates decided while grounding, assignments, objectives and conditions mixed with recursion. Expected
// answer sets and optimum costs (levels of cost 0 left out) are clingo 5.8's.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>
#include <sciforge/test/framework.hpp>

using logical::asp::answer_set_solver;
using logical::asp::ground;
using logical::asp::optimisation;
using logical::asp::program;
using logical::sat::status;

namespace {

  struct corpus_case
  {
    std::string_view         text;
    std::vector<std::string> answers;
    const char*              costs; // nullptr: no objective
  };

  // Every answer set of `text`: its atoms sorted as text and joined by spaces; the answer sets sorted.
  std::vector<std::string> answers(std::string_view text)
  {
    answer_set_solver        s {ground(program {text})};
    std::vector<std::string> out;
    while (s.next() == status::satisfiable) {
      std::vector<std::string> atoms {s.answer()};
      std::ranges::sort(atoms);
      std::string line;
      for (const std::string& a : atoms) {
        line += (line.empty() ? "" : " ") + a;
      }
      out.push_back(line);
    }
    std::ranges::sort(out);
    return out;
  }

  // The optimum costs of `text` by `strategy` without the levels of cost 0, or "unsatisfiable".
  std::string costs(std::string_view text,
                    optimisation     strategy)
  {
    answer_set_solver s {ground(program {text})};
    if (s.minimise(nullptr, logical::sat::unlimited, strategy) != status::satisfiable) {
      return "unsatisfiable";
    }
    std::string out;
    for (const std::int64_t c : s.costs()) {
      if (c != 0) {
        out += (out.empty() ? "" : " ") + std::to_string(c);
      }
    }
    return out;
  }

  // The optimum costs of `text` by the linear search, marked when the core-guided search finds others.
  std::string costs(std::string_view text)
  {
    std::string       linear {costs(text, optimisation::linear)};
    const std::string cored  {costs(text, optimisation::core_guided)};
    if (cored != linear) {
      linear.append(" (core-guided: ").append(cored).append(")");
    }
    return linear;
  }
} // namespace

TEST(asp_fuzz_corpus)
{
  const std::vector<corpus_case> cases {
    {.text    = R"lp(d(3).
d(3).
p(a).
t.
p(3).
q(-1,2) :- q(Y,Z), p(a), Y = 2, #sum{-1,k : s; V,V,p(V) : p(V), d(V)} <= 2, r(V) : d(V), V > 1.
r(2) ; r(2) :- q(Y,X), not s, not #sum{-1,k : s; V,V : p(V)} >= 3.
:- d(Z), q(X,X), not s, 1 <= #sum+{V,V,p(V) : p(V); -2,V,p(V) : p(V)} != 1.
0 {p(-1)} 2 :- t, s, p(Y), not r(_), not 0 = #sum+{-1,k : not s} >= 3, p(V) : d(V).
v(S) :- S = #sum{V : q(V,Z), d(V)}, r(3).
t :- t, t.
s :- d(Z), Z != a, not 2 < #sum{V,V,r(V) : r(V), d(V)} != 1.
:~ r(X), d(X). [-1@2,X])lp",
     .answers = {R"a(d(3) p(-1) p(3) p(a) s t)a", R"a(d(3) p(3) p(a) s t)a"},
     .costs   = ""},
    {.text    = R"lp(d(3).
d(1..3).
s(-1,1).
s(2,a).
s(2,2).
0 {t : d(U); p(1,Z)} 2 :- t, s(-1,Y), d(Z), -1 < #max{1,V : p(V,2), d(V); 1,k : t} != 1.
0 {s(a,U) : d(U); p(-1,X)} 2 :- q(a,Y), r(X), r(Z), not q(3,3), #max{1,k,t : t; 2,V : s(V,a)} >= 3.
v(S) :- S = #count{V : r(Y), d(V)}, s(1,Y), not r(2), p(V,V) : d(V).
v(S) :- S = #count{V : p(Y,Y), d(V)}, p(Z,1), t, s(X,1), not not r(Z), Z = X.
t :- s(Z,1), not r(Z), not s(3,Z).
q(X,-1) :- r(Y), s(Y,X), p(X,3), not p(_,_), not t, Y >= a.
:~ s(X,3), d(X). [2@1,X])lp",
     .answers = {R"a(d(1) d(2) d(3) s(-1,1) s(2,2) s(2,a) t)a"},
     .costs   = ""},
    {.text    = R"lp(d(2).
d(2).
d(3).
d(3).
r(2).
r(2).
{p(-1); p(Z)} 2 :- t, r(Z), r(X), not q, not #count{2,k : q} >= 3.
s :- d(Z), not p(Z), 0 = #max{1,V : r(V)} <= 2.
s :- r(a), not q.
:- d(Z), not s, not p(1), 0 = #count{2,k,s : s}.
:- q, p(Z).
1 {q; r(-1)} 1 :- q, s, s, #count{V,V : r(V)} <= 2.
:~ p(X), d(X). [X@2,X])lp",
     .answers = {},
     .costs   = "unsatisfiable"},
    {.text    = R"lp(d(a).
d(-1).
d(1..3).
r(a).
r(a).
q.
:- s(Z,Y), r(Z), not not p(a,_).
q ; t :- q.
0 {p(1,a); s(a,2)} 2 :- q, t, q.
s(1,Y) :- d(Y), not r(_), not not p(3,1), -1 < #sum{-1,k : not q; V,V : r(V), d(V)} > 0.
{t; p(Y,Y) : d(U)} :- s(1,Y), r(2), Y >= 2, not 2 < #min{2,k : t; V,V : p(V,Y), d(V)} >= 3.
r(Z) :- r(Z), r(1), not p(_,_).
#maximize{X@2,X : s(X,2), d(X)}.
:~ s(X,2), d(X). [2@0,X])lp",
     .answers = {R"a(d(-1) d(1) d(2) d(3) d(a) q r(a))a"},
     .costs   = ""},
    {.text    = R"lp(d(1).
d(1..3).
s(a).
q(1).
0 {p(1,a)} 2 :- r, r, not 2 < #sum+{V,V : s(V)}.
:- d(Z), Z != 2, q(V) : d(V).
s(Y) :- q(-1), p(a,Z), d(Y), not p(a,3), s(V) : d(V), V > 1.
r :- r, r, s(X), not p(-1,-1), not s(X).
t :- q(Y), t, not r, not not p(-1,Y), Y <= 2, not 2 < #count{1,k : t} <= 2.
1 {s(Z); s(a)} :- p(X,Z), r, not r, not t.
p(X,Z) ; s(X) :- s(X), q(Z), X = 1.
:~ q(X), d(X). [X@2,X]
:~ q(X), d(X). [1@2,X])lp",
     .answers = {R"a(d(1) d(2) d(3) q(1) s(a))a"},
     .costs   = "1"},
    {.text    = R"lp(d(-1).
d(1).
d(-1).
t.
s(3).
q(1) :- t, d(X), X <= a, not 2 < #max{2,V : p(V); V,V : q(V)} >= 3.
v(S) :- S = #min{V : q(Z), d(V)}, d(Y).
{r; s(a)} 2 :- s(Z), d(X), not t, not q(3), #max{2,k : r} != 1.
s(a) ; t :- s(X), not r.
v(S) :- S = #sum{V : p(V), d(V)}, q(X).
1 {t; t} :- t, d(X), r, X <= a.)lp",
     .answers = {R"a(d(-1) d(1) q(1) s(3) t v(-1) v(0))a"},
     .costs   = nullptr},
    {.text    = R"lp(d(-1).
p(-1,1).
s(3,3).
p(-1,a).
s(3,1) :- d(X), s(X,Y), s(Y,3), 2 < #min{-1,k : t} >= 3.
v(S) :- S = #min{V : r(Y), d(V)}, q(Z), p(Y,Y).
1 {s(1,-1)} 1 :- p(a,Z), q(1), not s(1,_), not q(1), Z < 2, #max{V,V : q(V)} > 0.
:~ s(X,a), d(X). [1@1,X])lp",
     .answers = {R"a(d(-1) p(-1,1) p(-1,a) s(3,3))a"},
     .costs   = ""},
    {.text    = R"lp(d(-1).
d(a).
d(2).
d(a).
t.
p(1,a).
q(2).
r(-1) :- d(Y), t, p(Z,Z), not p(Z,Z).
p(Y,2) :- q(Y), not s(3,-1), -1 < #count{V,V,q(V) : q(V), d(V); V,V : s(V,3)} > 0.
t :- t.
:- s(Z,X), r(Y), p(Y,Z).
p(1,2) :- t, q(X), not p(X,-1), not r(3), 0 = #sum+{2,V,r(V) : r(V), d(V)} <= 2.
s(2,Z) :- r(Z), r(X), not q(3), s(V,V) : d(V).)lp",
     .answers = {R"a(d(-1) d(2) d(a) p(1,2) p(1,a) p(2,2) q(2) t)a"},
     .costs   = nullptr},
    {.text    = R"lp(d(-1..1).
t.
r(a,2).
p((3,)) :- d(X), d(Y), p(X), not t, Y = b.
p(X) :- d(Z), d(X), d(Y), not not q(1), W = Z + 1, d(W).
q(f(a)) :- d(Y), d(Z), d(X), not p(_), Y >= "a".
q(X) :- d(X), d(Y), W = X + 1, d(W).
-q(2) ; p(Z) :- d(X), d(Z), d(Y), t, not not r(3,2), not q(_).
r(a,-2) ; -q(1) :- d(1), not not p(0).
reach(X) :- seed(X), d(X).
reach(Y) :- reach(X), edge(X,Y), d(X), d(Y), not blocked(X,Y).
seed(1).
#const k = 2.
#show.
#show p/1.)lp",
     .answers = {R"a()a"},
     .costs   = nullptr},
    {.text    = R"lp(d(3).
d(2).
d(2).
d(1..3).
q(-1).
r.
t :- r, not s, not r, 2 < #sum+{2,k : s; 2,k : not p} >= 3.
v(S) :- S = #count{V : q(Y), d(V)}, q(Z), r, 2 < #max{2,k : r; V,V,q(V) : q(V)}.
s :- s, s, q(V) : d(V), V > 1.)lp",
     .answers = {R"a(d(1) d(2) d(3) q(-1) r)a"},
     .costs   = nullptr},
    {.text    = R"lp(d(a).
d(3).
d(1).
q(2).
r.
s :- r, q(X), not q(3), #count{1,k : s} <= 2, q(V) : d(V).
0 {q(1); t} 1 :- s, d(X), not s, X = 1.
{s; s} 1 :- q(Z), not q(3).
:- r, not not t.)lp",
     .answers = {R"a(d(1) d(3) d(a) q(2) r)a", R"a(d(1) d(3) d(a) q(2) r s)a"},
     .costs   = nullptr},
    {.text    = R"lp(d(3).
d(a).
d(3).
q(3) :- s(Z), r(1), t, not p(Z,1), not q(2).
p(X,2) :- p(-1,a), q(X), t.
p(Z,X) :- q(3), p(Z,X), s(-1), not not s(2), not s(-1), p(V,V) : d(V), V > 1.
v(S) :- S = #max{V : q(Y), d(V)}, s(X), p(1,X), d(X), not s(-1), -1 < #min{V,V : q(V), d(V); 1,V : r(V), d(V)} != 1.
r(3) ; p(3,X) :- d(X), d(Y), not s(_), Y >= 3.
r(1) :- d(X), t, t, not q(X).)lp",
     .answers = {R"a(d(3) d(a) p(3,3) p(3,a))a", R"a(d(3) d(a) r(3))a"},
     .costs   = nullptr},
    {.text    = R"lp(d(3).
d(2).
p(1).
t :- s(Z), s(X), t, 1 <= #min{2,k,q : q; -2,V : s(V), d(V)} != 1, s(V) : d(V).
{t; t} 2 :- p(-1), q, not q.
v(S) :- S = #count{V : p(Z), d(V)}, p(Y), s(a), p(3), not t, not not t.
q ; q :- q, d(Y).
r(a) :- d(Z), not r(a), not q, -1 < #sum{2,V,s(V) : s(V), d(V); 2,V : p(V), d(V)} != 1, p(V) : d(V), V > 1.
:~ s(X), d(X). [1@2,X]
#maximize{X@2,X : r(X), d(X)}.)lp",
     .answers = {R"a(d(2) d(3) p(1))a"},
     .costs   = ""},
    {.text    = R"lp(d(1).
d(-1).
d(a).
d(2).
d(1..3).
t.
q.
s(3).
p(2) ; s(a) :- r, p(a), r, not not r, #sum+{1,k : q; V,V,s(V) : s(V), d(V)} != 1.
{s(Z); q} 1 :- q, s(Z), t.
0 {s(3); p(a)} 2 :- t, #sum+{V,V : s(V)} > 0.
{r; r} :- d(Y), d(Y).)lp",
     .answers = {},
     .costs   = nullptr},
    {.text    = R"lp(d(1;2;3).
t.
p(3).
r((1,2),"b").
q(3) :- d(2), q(b), r(a,-1), r(1,0).
r(W,3) :- d(Y), d(Z), d(X), not t, W = Z + 1, d(W).
t ; t :- d(Z), Z < f(a), W = Z + 1, d(W), not q(_).
t :- d(Z), not q(_), "a" < f(1).)lp",
     .answers = {R"a(d(1) d(2) d(3) p(3) r((1,2),"b") t)a"},
     .costs   = nullptr},
    {.text    = R"lp(d(3).
d(1..3).
p(1).
t.
t.
p(-1) :- d(X), d(Y), not p(2), not r, Y < Y.
v(S) :- S = #min{V : p(V), d(V)}, p(-1), not t.
t :- s, 2 < #count{V,V : q(V,a)} > 0, q(V,V) : d(V).
v(S) :- S = #min{V : p(Y), d(V)}, p(X), not s, 0 = #sum+{-1,k,s : s; 2,k : s} <= 2.
s :- t, t, d(X), not q(3,X), not q(2,1), X != 2, p(V) : d(V), V > 1.
p(-1) :- p(3).
1 {r} 2 :- d(X), not q(a,_), not t.
:~ q(X,-1), d(X). [X@1,X])lp",
     .answers = {R"a(d(1) d(2) d(3) p(1) t v(1))a"},
     .costs   = ""},
    {.text    = R"lp(d(3).
d(1).
p(a,a).
q.
q.
q :- r, p(V,V) : d(V), V > 1.
r :- t, p(Z,X).
:- r, p(-1,Z).
p(-1,3) ; r :- d(Y), q, d(Y), Y != 1.
t :- r, r.)lp",
     .answers = {R"a(d(1) d(3) p(-1,3) p(a,a) q)a", R"a(d(1) d(3) p(a,a) q r t)a"},
     .costs   = nullptr},
    {.text    = R"lp(d(-1).
d(-1).
t.
s(a).
0 {p(2); s(1)} 2 :- r, d(X), not not q(_,2), #max{V,V,q(V,1) : q(V,1)} >= 3.
v(S) :- S = #count{V : q(Y,Z), d(V)}, d(Y), p(1), s(3), not r, #count{V,V : q(V,2)} <= 2.
p(Z) :- d(X), d(Z), not p(2), X >= Z, q(V,V) : d(V), V > 1.
:- d(Y), p(V) : d(V).
r :- d(Y), not s(-1).
s(3) :- q(Z,X), not p(2), 0 = #sum+{2,k : r; V,V,p(V) : p(V), d(V)} >= 3.)lp",
     .answers = {},
     .costs   = nullptr},
    {.text    = R"lp(d(2).
q(a,a).
p(a).
t.
v(S) :- S = #max{V : p(Y), d(V)}, p(a), not r.
v(S) :- S = #min{V : q(Z,V), d(V)}, r, d(Y), r.
r ; t :- r.
s(1,1) :- s(3,Z), not p(a), not not p(_).
{t; s(X,3)} 1 :- d(Y), d(X), not not p(X), not r, Y < Y, s(V,V) : d(V).
r :- q(1,Z), d(Y), d(Z), not r.)lp",
     .answers = {R"a(d(2) p(a) q(a,a) t v(2))a"},
     .costs   = nullptr},
    {.text    = R"lp(d(-1).
d(1).
d(-1).
r(2).
p(2).
q :- t, p(Z), s(Z,-1), not q, #sum{2,k : not q; V,V,r(V) : r(V)} <= 2.
p(-1) ; q :- p(Y).
0 {t; p(a)} :- p(X), r(Z), p(Y).
:- p(1).
:- r(X), r(X), not s(2,X), X < 2, 2 < #min{1,k,t : t} <= 2.
:- p(X), q, s(Z,Y), 0 = #sum{1,V : p(V)} > 0.
:~ p(X), d(X). [X@0,X]
#maximize{2@2,X : r(X), d(X)}.)lp",
     .answers = {R"a(d(-1) d(1) p(-1) p(2) p(a) r(2))a", R"a(d(-1) d(1) p(-1) p(2) p(a) r(2) t)a", R"a(d(-1) d(1) p(-1) p(2) r(2))a", R"a(d(-1) d(1) p(-1) p(2) r(2) t)a", R"a(d(-1) d(1) p(2) p(a) q r(2))a", R"a(d(-1) d(1) p(2) p(a) q r(2) t)a", R"a(d(-1) d(1) p(2) q r(2))a", R"a(d(-1) d(1) p(2) q r(2) t)a"},
     .costs   = "-1"},
  };
  for (const corpus_case& c : cases) {
    EXPECT_EQ(answers(c.text), c.answers);
    if (c.costs != nullptr) {
      EXPECT_EQ(costs(c.text), std::string {c.costs});
    }
  }
}

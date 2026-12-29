% b <-> regular over a deterministic automaton whose symbols are the set S, as a chain of ternary tables over states
% 0..Q, 0 a dead state (a transition to 0, any transition from 0, and any symbol outside S, which the symbol min(S) - 1
% stands for, lead there): b holds when the last state is accepting. The variables are free when b is false, outside S
% included. MiniZinc's library has the same semantics from 2.10 on (2.9 aborts on a reified regular).
include "fzn_table_int.mzn";

predicate fzn_regular_set_reif(
  array [int] of var int: xs,
  int: Q,
  set of int: S,
  array [int, int] of int: d,
  int: q0,
  set of int: F,
  var bool: b,
) =
  if length(xs) = 0 then
    b = (q0 in F)
  else
    let {
      int: m = min(index_set(xs));
      int: n = max(index_set(xs)) + 1;
      int: outside = min(S) - 1;
      array [m..n] of var 0..Q: a;
      array [int] of int: flat =
        [if k = 1 then q elseif k = 2 then s elseif q = 0 \/ s = outside then 0 else d[q, s] endif
        | q in 0..Q, s in {outside} union S, k in 1..3];
      array [int, int] of int: t = array2d(1..length(flat) div 3, 1..3, flat);
    } in
      a[m] = q0 /\
      forall (i in index_set(xs)) (
        let {
          var ({outside} union S): c = if xs[i] in S then xs[i] else outside endif;
        } in fzn_table_int([a[i], c, a[i + 1]], t)
      ) /\
      b = (a[n] in F)
  endif;

% The library's deprecated form of b <-> regular over a set of symbols, which this file also defines in its library.
predicate fzn_regular_reif(
  array [int] of var int: xs,
  int: Q,
  set of int: S,
  array [int, int] of int: d,
  int: q0,
  set of int: F,
  var bool: b,
) = fzn_regular_set_reif(xs, Q, S, d, q0, F, b);

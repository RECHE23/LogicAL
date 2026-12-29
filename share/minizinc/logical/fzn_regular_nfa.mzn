% regular over a nondeterministic automaton, as a chain of ternary tables (state, symbol, next state), one tuple per
% transition: domain consistent, as for fzn_regular.
include "fzn_table_int.mzn";

predicate fzn_regular_nfa(
  array [int] of var int: xs,
  int: Q,
  int: S,
  array [int, int] of set of int: d,
  int: q0,
  set of int: F,
) =
  if length(xs) = 0 then
    q0 in F
  else
    let {
      int: m = min(index_set(xs));
      int: n = max(index_set(xs)) + 1;
      array [m..n] of var 1..Q: a;
      array [int] of int: flat =
        [if k = 1 then q elseif k = 2 then s else r endif
        | q in 1..Q, s in 1..S, r in d[q, s] where r in 1..Q, k in 1..3];
      array [int, int] of int: t = array2d(1..length(flat) div 3, 1..3, flat);
    } in
      a[m] = q0 /\
      forall (i in index_set(xs)) (fzn_table_int([a[i], xs[i], a[i + 1]], t)) /\
      a[n] in F
  endif;

% regular over a deterministic automaton, as a chain of ternary tables (state, symbol, next state) along the
% sequence: domain consistent, as the chain is Berge-acyclic, where the library's decomposition (an element on a
% linearised index) only bounds the index. Still a decomposition for regular_reif.
include "fzn_table_int.mzn";

fzn_regular_is_decomposed = true;

predicate fzn_regular(
  array [int] of var int: xs,
  int: Q,
  int: S,
  array [int, int] of int: d,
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
        [if k = 1 then q elseif k = 2 then s else d[q, s] endif
        | q in 1..Q, s in 1..S where d[q, s] in 1..Q, k in 1..3];
      array [int, int] of int: t = array2d(1..length(flat) div 3, 1..3, flat);
    } in
      a[m] = q0 /\
      forall (i in index_set(xs)) (fzn_table_int([a[i], xs[i], a[i + 1]], t)) /\
      a[n] in F
  endif;

% regular over a deterministic automaton with symbols 1..S: the chain of ternary tables of fzn_regular_set.
include "fzn_regular_set.mzn";

predicate fzn_regular(
  array [int] of var int: xs,
  int: Q,
  int: S,
  array [int, int] of int: d,
  int: q0,
  set of int: F,
) = fzn_regular_set(xs, Q, 1..S, d, q0, F);

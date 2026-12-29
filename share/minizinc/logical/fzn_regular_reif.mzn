% b <-> regular over a deterministic automaton with symbols 1..S: the tables of fzn_regular_set_reif.
include "fzn_regular_set_reif.mzn";

predicate fzn_regular_reif(
  array [int] of var int: xs,
  int: Q,
  int: S,
  array [int, int] of int: d,
  int: q0,
  set of int: F,
  var bool: b,
) = fzn_regular_set_reif(xs, Q, 1..S, d, q0, F, b);

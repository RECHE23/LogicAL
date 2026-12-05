predicate logical_all_different_int(array [int] of var int: x);

predicate fzn_all_different_int(array [int] of var int: x) =
  logical_all_different_int(array1d(x));

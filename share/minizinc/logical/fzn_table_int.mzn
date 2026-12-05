predicate logical_table_int(array [int] of var int: x, array [int] of int: t);

predicate fzn_table_int(array [int] of var int: x, array [int, int] of int: t) =
  logical_table_int(array1d(x), array1d(t));

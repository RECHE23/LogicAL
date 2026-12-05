predicate logical_table_bool(array [int] of var bool: x, array [int] of bool: t);

predicate fzn_table_bool(array [int] of var bool: x, array [int, int] of bool: t) =
  logical_table_bool(array1d(x), array1d(t));

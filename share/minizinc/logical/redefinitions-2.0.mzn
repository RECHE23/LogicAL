% MiniZinc 2.0 FlatZinc builtin redefinitions for LogicAL.

predicate bool_clause_reif(array [int] of var bool: xs, array [int] of var bool: ys, var bool: b) =
  clause(xs, ys ++ [b]) /\
    forall (i in index_set(xs)) (xs[i] -> b) /\
    forall (i in index_set(ys)) (ys[i] \/ b);

predicate logical_array_int_maximum(var int: m, array [int] of var int: x);
predicate array_int_maximum(var int: m, array [int] of var int: x) =
  logical_array_int_maximum(m, array1d(x));

predicate logical_array_int_minimum(var int: m, array [int] of var int: x);
predicate array_int_minimum(var int: m, array [int] of var int: x) =
  logical_array_int_minimum(m, array1d(x));

predicate array_float_maximum(var float: m, array [int] of var float: x) =
  abort("float variables are not supported by LogicAL");

predicate array_float_minimum(var float: m, array [int] of var float: x) =
  abort("float variables are not supported by LogicAL");

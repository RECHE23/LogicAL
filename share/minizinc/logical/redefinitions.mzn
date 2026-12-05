% Standard FlatZinc builtin redefinitions for LogicAL.
% Decomposes set variables (via nosets.mzn), int_div, int_mod, int_pow, and array_bool_xor
% into primitives supported natively by logical::csp::parse_flatzinc.

include "nosets.mzn";

% Native half-reified integer and Boolean constraints (logical::csp::model::imply).
predicate int_eq_imp(var int: a, var int: b, var bool: r);
predicate int_ne_imp(var int: a, var int: b, var bool: r);
predicate int_le_imp(var int: a, var int: b, var bool: r);
predicate int_lt_imp(var int: a, var int: b, var bool: r);
predicate int_lin_eq_imp(array [int] of int: as, array [int] of var int: bs, int: c, var bool: r);
predicate int_lin_ne_imp(array [int] of int: as, array [int] of var int: bs, int: c, var bool: r);
predicate int_lin_le_imp(array [int] of int: as, array [int] of var int: bs, int: c, var bool: r);
predicate bool_eq_imp(var bool: a, var bool: b, var bool: r);
predicate bool_le_imp(var bool: a, var bool: b, var bool: r);
predicate bool_lt_imp(var bool: a, var bool: b, var bool: r);

% Decompose n-ary XOR into binary bool_xor.
predicate array_bool_xor(array [int] of var bool: bs) =
  let {
    int: l = min(index_set(bs));
    int: u = max(index_set(bs));
    int: n = length(bs);
  } in if n == 0 then
    false
  elseif n == 1 then
    bs[l]
  elseif n == 2 then
    bs[l] xor bs[u]
  elseif n == 3 then
    bs[l] = (bs[l + 1] = bs[u])
  else
    let {
      int: cs_l = l + 1;
      int: cs_u = u - 1;
      array [cs_l..cs_u] of var bool: cs;
    } in forall (i in cs_l..cs_u - 1) (cs[i + 1] = (bs[i + 1] xor cs[i])) /\
      (cs[cs_l] = (bs[l] xor bs[l + 1])) /\
      (bs[u] xor cs[cs_u])
  endif;

% Truncated-toward-zero integer division and remainder.
function array [1..2] of var int: logical_div_mod_aux(var int: x, var int: y) =
  let {
    constraint y != 0;
    set of int: dom_q =
      if lb(y) > 0 \/ ub(y) < 0 then
        let {
          set of int: ep = {ub(x) div ub(y), ub(x) div lb(y), lb(x) div ub(y), lb(x) div lb(y)};
        } in min(ep)..max(ep)
      else
        let { int: mm = max(abs(lb(x)), abs(ub(x))) } in -mm..mm
      endif;
    var dom_q: q;
    int: by = max(abs(lb(y)), abs(ub(y)));
    var -by + 1..by - 1: r;
    var 1..by: ay = abs(y);
    constraint x = y * q + r;
    constraint (x >= 0) -> (r >= 0);
    constraint (x < 0) -> (r <= 0);
    constraint r < ay /\ -r < ay;
  } in [q, r];

predicate int_div(var int: x, var int: y, var int: z) =
  if lb(y) == 0 /\ ub(y) == 0 then
    false
  else
    z == logical_div_mod_aux(x, y)[1]
  endif;

predicate int_mod(var int: x, var int: y, var int: z) =
  if lb(y) == 0 /\ ub(y) == 0 then
    false
  else
    z == logical_div_mod_aux(x, y)[2]
  endif;

% Integer exponentiation via repeated squaring (fixed exponent) or 2D lookup table.
predicate int_pow(var int: x, var int: y, var int: z) =
  if is_fixed(y) /\ fix(y) == 0 then
    z == 1
  elseif is_fixed(y) /\ fix(y) == 1 then
    z == x
  elseif is_fixed(y) /\ fix(y) == 2 then
    z == x * x
  elseif is_fixed(y) /\ fix(y) == 3 then
    z == x * x * x
  else
    let {
      constraint y >= 0 \/ x != 0;
      array [int, int] of int: tbl = array2d(
        lb(x)..ub(x),
        lb(y)..ub(y),
        [if b < 0 /\ a == 0 then 0 else pow(a, b) endif | a in lb(x)..ub(x), b in lb(y)..ub(y)],
      );
    } in z == tbl[x, y]
  endif;

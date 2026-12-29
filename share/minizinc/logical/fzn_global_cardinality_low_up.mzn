% global_cardinality_low_up as the library's counts, plus the count of the variables outside the cover and the sum of
% them all: each variable takes one value, so they add up to the number of variables. The sum bounds each count by
% what the others leave (as a native propagator's reasoning on the cardinalities does), which the counts alone miss:
% with exact counts for some values, the rest of the variables take the others.
predicate fzn_global_cardinality_low_up(
  array [int] of var int: xs,
  array [int] of int: cover,
  array [int] of int: lower_bound,
  array [int] of int: upper_bound,
) =
  let {
    set of int: covered = {cover[i] | i in index_set(cover)};
    array [index_set(cover)] of var int: counts = [count (x in xs) (x = cover[i]) | i in index_set(cover)];
  } in
    forall (i in index_set(cover)) (counts[i] in lower_bound[i]..upper_bound[i]) /\
    if card(covered) = length(cover) then
      sum (counts) + count (x in xs) (not (x in covered)) = length(xs)
    else
      true
    endif;

#!/bin/sh
# Builds the MiniZinc Challenge image of LogicAL from the committed tree (HEAD), for linux/amd64 (the only platform of
# the Challenge image), then checks it: the test model of the image under its FD, FREE and PAR parameter files (PAR
# runs a portfolio, `-p 4`) must give a solution, and an optimisation run as the Challenge calls solvers must prove its
# known optimum, and a model of the library's decompositions must give all its solutions. Fails on any other outcome
# (=====UNKNOWN=====, an error, a wrong value).
#
# Usage: tools/mznc/build.sh [tag]          (default tag: logical-mznc:latest)
# Environment: MZNC_IMAGE (default minizinc/mznc2026:latest), GCC_IMAGE (default gcc:14); CHECK_ONLY=1 skips the build
# and checks an existing image.
set -eu
tag=${1:-logical-mznc:latest}
cd "$(git rev-parse --show-toplevel)"
if [ "${CHECK_ONLY:-0}" != 1 ]; then
  git archive --format=tar HEAD include benchmarks/compete/common.hpp benchmarks/compete/csp_runner.cpp share/minizinc \
      tools/mznc/Dockerfile |
    docker build -q --platform linux/amd64 -t "$tag" -f tools/mznc/Dockerfile \
      --build-arg "MZNC_IMAGE=${MZNC_IMAGE:-minizinc/mznc2026:latest}" --build-arg "GCC_IMAGE=${GCC_IMAGE:-gcc:14}" -
  echo "built $tag"
fi
fail() { echo "FAIL: $1" >&2; exit 1; }
for mpc in fd free par; do
  echo "== /minizinc/$mpc.mpc /minizinc/test.mzn /minizinc/2.dzn"
  out=$(docker run --rm "$tag" minizinc /minizinc/$mpc.mpc /minizinc/test.mzn /minizinc/2.dzn 2>/dev/null) ||
    fail "$mpc: minizinc exited with status $?"
  printf '%s\n' "$out"
  printf '%s\n' "$out" | grep -qx -- '----------' || fail "$mpc: no solution"
  if printf '%s\n' "$out" | grep -qE 'UNKNOWN|ERROR|UNSATISFIABLE'; then fail "$mpc: $(printf '%s' "$out" | tail -1)"; fi
done
echo "== an optimisation, as the Challenge runs it (-i --output-mode dzn --output-objective); its optimum is 18"
out=$(docker run --rm -i "$tag" sh -c 'cat > /tmp/k.mzn && minizinc -i --output-mode dzn --output-objective /tmp/k.mzn' \
        2>/dev/null <<'MZN'
array[1..8] of var 0..1: x;
constraint sum(i in 1..8)(i * x[i]) <= 17;
solve maximize sum(i in 1..8)((i * i mod 7 + 1) * x[i]);
MZN
) || fail "optimisation: minizinc exited with status $?"
printf '%s\n' "$out"
printf '%s\n' "$out" | grep -qx -- '==========' || fail "optimisation: optimum not proved"
[ "$(printf '%s\n' "$out" | sed -n 's/^_objective = \([0-9-]*\);$/\1/p' | tail -1)" = 18 ] ||
  fail "optimisation: last objective is not 18"
echo "== the library's decompositions on the image's MiniZinc: regular, reified, and global_cardinality_low_up"
out=$(docker run --rm -i "$tag" sh -c 'cat > /tmp/r.mzn && minizinc -a /tmp/r.mzn' 2>/dev/null <<'MZN'
include "globals.mzn";
array[1..3] of var 1..3: x;
var bool: b;
constraint b <-> regular(x, 3, 3, [| 1, 2, 0 | 3, 0, 1 | 0, 3, 2 |], 1, {1, 3});
constraint global_cardinality_low_up(x, [1], [0], [2]);
solve satisfy;
MZN
) || fail "decompositions: minizinc exited with status $?"
[ "$(printf '%s\n' "$out" | grep -cx -- '----------')" = 26 ] || fail "decompositions: not the 26 solutions"
echo "all checks passed"

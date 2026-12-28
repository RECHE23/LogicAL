#!/bin/sh
# Builds the MiniZinc Challenge image of LogicAL from the committed tree (HEAD), then runs the Challenge's own checks
# (the test model of the image under its FD and FREE parameter files) and a small optimisation model.
#
# Usage: tools/mznc/build.sh [tag]          (default tag: logical-mznc:latest)
# Environment: MZNC_IMAGE (default minizinc/mznc2026:latest), GCC_IMAGE (default gcc:14).
set -eu
tag=${1:-logical-mznc:latest}
cd "$(git rev-parse --show-toplevel)"
git archive --format=tar HEAD include benchmarks/compete/common.hpp benchmarks/compete/csp_runner.cpp share/minizinc \
    tools/mznc/Dockerfile |
  docker build -q -t "$tag" -f tools/mznc/Dockerfile \
    --build-arg "MZNC_IMAGE=${MZNC_IMAGE:-minizinc/mznc2026:latest}" --build-arg "GCC_IMAGE=${GCC_IMAGE:-gcc:14}" -
echo "built $tag"
for mpc in fd free; do
  echo "== /minizinc/$mpc.mpc /minizinc/test.mzn /minizinc/2.dzn"
  docker run --rm "$tag" minizinc /minizinc/$mpc.mpc /minizinc/test.mzn /minizinc/2.dzn
done
echo "== an optimisation, as the Challenge runs it (-i --output-mode dzn --output-objective)"
docker run --rm -i "$tag" sh -c 'cat > /tmp/k.mzn && minizinc -i --output-mode dzn --output-objective /tmp/k.mzn' <<'EOF'
array[1..8] of var 0..1: x;
constraint sum(i in 1..8)(i * x[i]) <= 17;
solve maximize sum(i in 1..8)((i * i mod 7 + 1) * x[i]);
EOF

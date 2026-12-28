# The MiniZinc Challenge entry: LogicAL's FlatZinc runner (benchmarks/compete/csp_runner.cpp) as the default solver
# of the Challenge image. Build it with tools/mznc/build.sh, which sends only the files below as the context.
#
# The Challenge image has no compiler, so the runner is built statically in a GCC image and copied in. It keeps the
# repository's layout under /logical, so share/minizinc/solvers/logical.msc finds the runner and its MiniZinc library
# (share/minizinc/logical) by the same relative paths as in a build tree.
#
# The Challenge image exists for linux/amd64 only; build.sh passes --platform linux/amd64, so both stages are amd64
# on any host.
ARG MZNC_IMAGE=minizinc/mznc2026:latest
ARG GCC_IMAGE=gcc:14

FROM ${GCC_IMAGE} AS builder
COPY include /src/include
COPY benchmarks/compete/common.hpp benchmarks/compete/csp_runner.cpp /src/
# The flags of `make compete-build` (CMake's Release, -O3 -DNDEBUG, no -march), so the entry is the measured binary.
RUN g++ -std=c++20 -O3 -DNDEBUG -static -pthread -I/src/include -I/src /src/csp_runner.cpp -o /src/csp_runner

FROM ${MZNC_IMAGE}
COPY --from=builder /src/csp_runner /logical/build/compete/compete/csp_runner
COPY share/minizinc /logical/share/minizinc
# The entry's solver is MiniZinc's default: the Challenge runs `minizinc` without --solver.
RUN echo '{"mzn_solver_path": ["/logical/share/minizinc/solvers"], "tagDefaults": [["", "org.sciforge.logical"]]}' \
      > /root/.minizinc/Preferences.json

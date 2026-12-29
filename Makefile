# Thin orchestrator over CMake (build, test, sanitize, coverage, fuzz drivers, benchmarks) and the QA tools
# (clang-tidy, Doxygen, Uncrustify). CMake owns all compilation policy (CMakeLists.txt); this file only wires the
# frequent commands.
#
# Override the compiler with CXX on the command line, e.g.
#   make test CXX=g++-14
# Switching compilers reuses a cached build dir, so run `make clean` first (test-gcc keeps a directory of its own).
#
# LogicAL is a header-only leaf library: no dependency beyond the C++ standard library. SciForge, checked out as a
# sibling (../sciforge), provides the test harness, the bench collector, the lint configuration and the gates.

CMAKE  ?= cmake
CTEST  ?= ctest
# The oracles of the fuzz campaigns and comparative benchmarks (python-sat, networkx, ortools, z3…) live in ./.venv.
PYTHON ?= $(if $(wildcard .venv/bin/python),.venv/bin/python,python3)
# SciForge's dev-only Python (sciforge.bench), for the benchmark reports; never a build or runtime dependency.
SCIFORGE_PYTHON ?= ../sciforge/python
PYRUN  := PYTHONPATH=$(CURDIR)/python:$(abspath $(SCIFORGE_PYTHON)) $(PYTHON)
BUILD  := build
JOBS   ?= $(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)

ifeq ($(origin CXX),command line)
CMAKE_CXX := -DCMAKE_CXX_COMPILER=$(CXX)
endif

CXXSTD   := -std=c++20
INCLUDES := -Iinclude
WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror
# SciForge's headers (test harness, bench collector, binding substrate), lint configuration, gates and tools.
SCIFORGE_INCLUDE ?= ../sciforge/include
SCIFORGE_LINT    ?= ../sciforge/lint
SCIFORGE_MAKE    ?= ../sciforge/make
SCIFORGE_TOOLS   ?= ../sciforge/tools
# The test sources built, a glob under tests/: TESTS='test_core_*.cpp' builds one layer's alone.
TESTS ?= test_*.cpp
FORMAT_FILES = $(shell find include tests fuzz benchmarks python/src cmake/smoke -name '*.hpp' -o -name '*.cpp' 2>/dev/null)

# A library listed in /etc/ld.so.preload loads ahead of GCC's ASan runtime, which then refuses to start unless told
# that the order is expected; the sanitizers' findings are unaffected.
export ASAN_OPTIONS ?= verify_asan_link_order=0

.PHONY: help all build test test-gcc test-small-stack sanitize coverage coverage-build lint lint-gate misra format format-check doc doc-check \
        headers-alone constexpr-check python python-test fuzz fuzz-build fuzz-long bench bench-build bench-compare \
        compete compete-fetch compete-build compete-run \
        check-pins check-layers stubtest check-shared-core version-check release-bump actionlint install uninstall clean always

.DEFAULT_GOAL := help

help:
	@echo "LogicAL — build orchestrator (CMake + QA tools)"
	@echo ""
	@echo "  make build           Configure and build the test binary (CMake; TESTS='test_core_*.cpp' narrows it)"
	@echo "  make test            Build and run the test suite (ctest)"
	@echo "  make test-gcc        The suite built by g++-14"
	@echo "  make sanitize        The suite under ASan + UBSan"
	@echo "  make coverage        LLVM coverage of include/logical (COV_PATHS= narrows it), text + HTML"
	@echo "  make coverage-gate   The coverage report at 100 % on every dimension"
	@echo "  make constexpr-check The tests' static_asserts (the compile-time solves) under clang++ and g++-14 at -O0"
	@echo "  make headers-alone   Each public header compiles alone, under clang++ and g++-14"
	@echo "  make lint            clang-tidy over the test sources (lint-gate: fail on any warning)"
	@echo "  make misra           MISRA C++:2023-oriented analysis (SciForge's profile)"
	@echo "  make format          Uncrustify, in place"
	@echo "  make format-check    Uncrustify, dry run, non-zero on a difference"
	@echo "  make doc             API reference (Doxygen, every warning fatal)"
	@echo "  make doc-check       The same under CI's Doxygen 1.9.8 (Docker)"
	@echo "  make python          Build the Python extension in place (abi3)"
	@echo "  make python-test     Run the Python binding's test suite"
	@echo "  make fuzz            Every fuzz/<layer>.py against its driver, briefly (ITERATIONS=, SEED=)"
	@echo "  make fuzz-long       The same, long, from a fresh seed (ITERATIONS=, SEED=)"
	@echo "  make fuzz-python     Every fuzz/py_<layer>.py through the extension against its oracle (ITERATIONS=, SEED=)"
	@echo "  make bench           The C++ benchmarks (benchmarks/bench_*.cpp), informational"
	@echo "  make bench-compare   The drivers against the oracles, timed (informational)"
	@echo "  make compete-build   Build the native head-to-head runners (benchmarks/compete/*_runner.cpp)"
	@echo "  make compete         Fetch standard datasets, build native runners and run the head-to-head campaign"
	@echo "  make check-pins      One SciForge version pinned everywhere"
	@echo "  make stubtest        The Python stubs agree with the built modules (mypy.stubtest)"
	@echo "  make check-layers    Each header includes only the layers below its own (docs/design.md)"
	@echo "  make check-shared-core  core/random.hpp and core/freeze.hpp agree with AlgebraicAL's copies"
	@echo "  make version-check   pyproject = __init__ = logical.msc = CMake-derived version"
	@echo "  make check-commit    Before each commit: format, headers, doc, coverage at 100 %"
	@echo "  make check-push      Before each push: the above, both compilers, sanitizers, lint, MISRA, Python, fuzz"
	@echo "  make check-release   Before each release: the above, the long fuzzing"
	@echo "  make release         Cut a calendar-versioned release (DRY_RUN=1 to rehearse)"
	@echo "  make clean           Remove build artifacts"
	@echo ""
	@echo "  Override the compiler: make test CXX=g++-14"

all: build

build:
	$(CMAKE) -S . -B $(BUILD) $(CMAKE_CXX) -DCMAKE_BUILD_TYPE=Release -DSCIFORGE_INCLUDE_DIR=$(abspath $(SCIFORGE_INCLUDE)) \
	    "-DLOGICAL_TEST_PATTERN=$(TESTS)"
	$(CMAKE) --build $(BUILD) --parallel $(JOBS)

test: build
	$(CTEST) --test-dir $(BUILD) --output-on-failure

test-gcc:
	@$(MAKE) --no-print-directory test CXX=g++-14 BUILD=$(BUILD)/gcc

# The suite on a 1 MiB stack, a Windows thread's (MSVC's default reserve), where Linux gives 8 MiB: an algorithm that
# recurses with its input passes here only if it would pass there.
test-small-stack: build
	@test -x $(BUILD)/logical_tests_bin || { echo "test-small-stack: $(BUILD)/logical_tests_bin absent"; exit 1; }
	@ulimit -s 1024 && $(BUILD)/logical_tests_bin

sanitize:
	$(CMAKE) -S . -B $(BUILD)/sanitize $(CMAKE_CXX) -DLOGICAL_SANITIZE=ON -DSCIFORGE_INCLUDE_DIR=$(abspath $(SCIFORGE_INCLUDE)) \
	    "-DLOGICAL_TEST_PATTERN=$(TESTS)"
	$(CMAKE) --build $(BUILD)/sanitize --parallel $(JOBS)
	$(CTEST) --test-dir $(BUILD)/sanitize --output-on-failure

# Coverage uses LLVM's source-based instrumentation, so it pins a Clang toolchain end to end. On macOS the Apple
# toolchain is required (Homebrew's clang links a profile runtime its llvm-profdata cannot read).
ifeq ($(shell uname -s),Darwin)
COV_CXX  ?= /usr/bin/clang++
PROFDATA ?= xcrun llvm-profdata
LLVM_COV ?= xcrun llvm-cov
else
COV_CXX  ?= clang++
PROFDATA ?= llvm-profdata
LLVM_COV ?= llvm-cov
endif
COV_DIR   := $(BUILD)/coverage
# The headers the report covers: every layer by default; COV_PATHS=include/logical/core with TESTS='test_core_*.cpp'
# measures one layer by its own tests.
COV_PATHS ?= include/logical
# COV_SHARDS processes share the suite (tests/main.cpp's --shard=i/n), each writing a profile of its own.
COV_SHARDS ?= $(JOBS)

coverage-build:
	$(CMAKE) -S . -B $(COV_DIR) -DLOGICAL_COVERAGE=ON -DCMAKE_CXX_COMPILER=$(COV_CXX) -DCMAKE_BUILD_TYPE=Debug \
	    -DSCIFORGE_INCLUDE_DIR=$(abspath $(SCIFORGE_INCLUDE)) "-DLOGICAL_TEST_PATTERN=$(TESTS)"
	$(CMAKE) --build $(COV_DIR) --parallel $(JOBS)
	rm -f $(COV_DIR)/tests-*.profraw $(COV_DIR)/shard-*.log
	@pids=""; \
	 for i in $$(seq 0 $$(($(COV_SHARDS) - 1))); do \
	   LLVM_PROFILE_FILE=$(COV_DIR)/tests-%p.profraw \
	     $(COV_DIR)/logical_tests_bin --shard=$$i/$(COV_SHARDS) > $(COV_DIR)/shard-$$i.log 2>&1 & pids="$$pids $$!"; \
	 done; \
	 status=0; for pid in $$pids; do wait $$pid || status=1; done; \
	 for i in $$(seq 0 $$(($(COV_SHARDS) - 1))); do echo "── shard $$i of $(COV_SHARDS)"; tail -n 2 $(COV_DIR)/shard-$$i.log; done; \
	 if [ $$status -ne 0 ]; then cat $(COV_DIR)/shard-*.log; fi; \
	 exit $$status
	$(PROFDATA) merge -sparse $(COV_DIR)/tests-*.profraw -o $(COV_DIR)/tests.profdata

coverage: coverage-build
	$(LLVM_COV) report $(COV_DIR)/logical_tests_bin -instr-profile=$(COV_DIR)/tests.profdata \
	    $(foreach p,$(COV_PATHS),$(abspath $(p)))
	@$(LLVM_COV) show $(COV_DIR)/logical_tests_bin -instr-profile=$(COV_DIR)/tests.profdata \
	    -format=html -output-dir=$(COV_DIR)/html -show-line-counts-or-regions $(foreach p,$(COV_PATHS),$(abspath $(p)))
	@echo "HTML coverage report: $(COV_DIR)/html/index.html"

# The tests' static_asserts are the compile-time half of the suite: each test file compiled (not linked) by both
# compilers at -O0, with the default constant-evaluation limits, so that a solve that only fits the limits of one
# compiler, or only under optimisation, fails here. `make test` builds them too, with one compiler.
CONSTEXPR_CXX ?= clang++ g++-14
constexpr-check:
	@status=0; for c in $(CONSTEXPR_CXX); do \
	   for f in $(wildcard tests/$(TESTS)); do \
	     $$c $(CXXSTD) -O0 $(WARNINGS) -fsyntax-only $(INCLUDES) -I$(SCIFORGE_INCLUDE) $$f \
	       || { echo "constexpr-check: $$f fails under $$c"; status=1; }; \
	   done; \
	 done; \
	 [ $$status -eq 0 ] && echo "constexpr-check: $(words $(wildcard tests/$(TESTS))) test files under $(CONSTEXPR_CXX)"; \
	 exit $$status

# Each public header compiles alone, under Clang and GCC 14, with the tests' warnings: a consumer may include only
# the header it uses, and a name a header takes from one it does not include compiles only behind logical.hpp's order.
HEADERS_ALONE_CXX ?= clang++ g++-14
ALONE_HEADERS     := $(patsubst include/%,%,$(shell find include/logical -name '*.hpp' | sort))
headers-alone:
	@$(MAKE) --no-print-directory -j$(JOBS) $(ALONE_HEADERS:%=alone/%)
	@echo "headers-alone: each of the $(words $(ALONE_HEADERS)) headers compiles alone"

alone/%: always
	@for c in $(HEADERS_ALONE_CXX); do \
	  out=$$(printf '#include <%s>\n' '$*' | $$c $(CXXSTD) $(WARNINGS) -fsyntax-only $(INCLUDES) -x c++ - 2>&1) \
	    || { echo "$$out"; echo "headers-alone: $* does not compile alone ($$c)"; exit 1; }; \
	done

always:

# clang-tidy over the test sources and, through them, the headers (.clang-tidy's HeaderFilterRegex matches the absolute
# include path, which a relative -Iinclude would not give).
LINT_SOURCES = tests/main.cpp $(wildcard tests/$(TESTS))
# The binding's units (python/src) too, against the interpreter's headers and the limited API setup.py compiles them for.
PYTHON_INCLUDE = $(shell $(PYTHON) -c 'import sysconfig; print(sysconfig.get_paths()["include"])')
# The competitor runners (Boost.Graph, LEMON) are thin wrappers over optional third-party headers, which CI lacks.
LINT_RUNNERS = $(filter-out %/graph_boost_runner.cpp %/graph_lemon_runner.cpp,$(wildcard benchmarks/compete/*_runner.cpp))
lint:
	@ls $(LINT_SOURCES) | xargs -P $(JOBS) -I{} clang-tidy --quiet {} -- $(CXXSTD) -I$(CURDIR)/include -I$(SCIFORGE_INCLUDE)
	@ls python/src/*.cpp | xargs -P $(JOBS) -I{} clang-tidy --quiet {} -- $(CXXSTD) -I$(CURDIR)/include \
	    -I$(abspath $(SCIFORGE_INCLUDE)) -I$(PYTHON_INCLUDE) -DLOGICAL_VERSION=0 -DPy_LIMITED_API=0x030B0000
	@ls $(LINT_RUNNERS) | xargs -P $(JOBS) -I{} clang-tidy --quiet {} -- $(CXXSTD) -I$(CURDIR)/include

lint-gate:
	@mkdir -p $(BUILD)
	@$(MAKE) --no-print-directory lint 2>&1 | tee $(BUILD)/lint.log; ! grep -qE 'warning:|error:' $(BUILD)/lint.log

# The clang-tidy version CI pins, named in SciForge's lint/misra.mk (MISRA_TIDY, MISRA_TIDY_CHECK): optional, so that
# the other targets load without SciForge's lint beside the repository; misra alone needs it.
-include $(SCIFORGE_LINT)/misra.mk
misra:
	@[ -f $(SCIFORGE_LINT)/misra.mk ] || { echo "misra: SciForge's lint is not at $(SCIFORGE_LINT) (set SCIFORGE_LINT)"; exit 1; }
	@mkdir -p $(BUILD)
	@printf '%s\n' '#include <logical/logical.hpp>' \
	  'int main() { try { logical::dynamic_bitset b {8}; b.set(3); return b.count() == 1 ? 0 : 1; } catch (...) { return 2; } }' \
	  > $(BUILD)/misra_tu.cpp
	@$(MISRA_TIDY_CHECK)
	$(MISRA_TIDY) --quiet --config-file=$(SCIFORGE_LINT)/clang-tidy-misra --header-filter='include/logical/.*' \
	    $(BUILD)/misra_tu.cpp -- $(CXXSTD) $(INCLUDES)

# Uncrustify with SciForge's shared configuration. Without Uncrustify on the path (UNCRUSTIFY= names another binary)
# the check cannot run: it says so and fails, never passing what it did not check; CI's lint job runs the pinned
# version.
UNCRUSTIFY ?= uncrustify
format:
	@command -v $(UNCRUSTIFY) >/dev/null || { echo "format: $(UNCRUSTIFY) not found (set UNCRUSTIFY=)"; exit 1; }
	$(UNCRUSTIFY) -c $(SCIFORGE_LINT)/uncrustify.cfg --replace --no-backup -q $(FORMAT_FILES)

format-check:
	@command -v $(UNCRUSTIFY) >/dev/null || { echo "format-check: WARN — $(UNCRUSTIFY) not found, the format was NOT checked (set UNCRUSTIFY=, or rely on CI's lint job)"; exit 1; }
	$(UNCRUSTIFY) -c $(SCIFORGE_LINT)/uncrustify.cfg --check -q $(FORMAT_FILES)

# The API reference, every Doxygen warning fatal (the Doxyfile's WARN_AS_ERROR).
doc:
	@mkdir -p $(BUILD)/doc
	doxygen Doxyfile
	@echo "API reference: $(BUILD)/doc/html/index.html"

# The same under the exact Doxygen CI runs (1.9.8), which a newer local Doxygen can be more lenient than: a local
# 1.9.8 binary when DOXYGEN_CI names one (the release tarball, unpacked), else Docker (SciForge's
# tools/doxygen-check.sh). Skipped with a warning without either: visible, never a false green; the Docs workflow is
# the backstop.
DOXYGEN_CI ?= $(HOME)/.local/opt/doxygen-1.9.8/bin/doxygen
doc-check:
	@if test -x "$(DOXYGEN_CI)" && "$(DOXYGEN_CI)" --version | grep -q '^1\.9\.8'; then \
	   mkdir -p $(BUILD)/doc && "$(DOXYGEN_CI)" Doxyfile && echo "doc-check: clean under Doxygen 1.9.8 ($(DOXYGEN_CI))"; \
	 elif command -v docker >/dev/null 2>&1 && test -x $(SCIFORGE_TOOLS)/doxygen-check.sh; then \
	   $(SCIFORGE_TOOLS)/doxygen-check.sh "$(CURDIR)" Doxyfile; \
	 else \
	   echo "doc-check: WARN — Docker or $(SCIFORGE_TOOLS)/doxygen-check.sh absent, CI-Doxygen check skipped (the Docs workflow is the backstop)"; \
	 fi

# The workflows' syntax, expressions and run scripts: a workflow that does not parse runs nothing on its event.
actionlint:
	actionlint .github/workflows/*.yml

# Python binding (CPython Limited API, abi3), built in place for development. --force: build_ext tracks the .cpp, not
# the headers it includes, and would keep a stale object.
python:
	SCIFORGE_INCLUDE=$(abspath $(SCIFORGE_INCLUDE)) $(PYTHON) setup.py -q build_ext --inplace --force

python-test: python
	$(PYRUN) -m unittest discover -s python/tests

# The stubs (python/logical/*.pyi) against the built modules (mypy.stubtest); the exceptions, constructors the
# library alone calls, are in python/stubtest_allowlist.txt.
stubtest: python
	$(PYRUN) -m mypy.stubtest logical --allowlist python/stubtest_allowlist.txt

# The comparative fuzzing: every fuzz/<layer>_driver.cpp built by CMake (sanitized unless FUZZ_SANITIZE=OFF), then
# fuzz/<layer>.py run against it and its oracle. A campaign whose oracle is missing says so and skips; a disagreement
# prints the seed and the shrunk instance and fails.
FUZZ_DIR      := $(BUILD)/fuzz
FUZZ_SANITIZE ?= ON
FUZZ_LAYERS    = $(patsubst fuzz/%_driver.cpp,%,$(wildcard fuzz/*_driver.cpp))

fuzz-build:
	$(CMAKE) -S . -B $(FUZZ_DIR) $(CMAKE_CXX) -DCMAKE_BUILD_TYPE=Release -DLOGICAL_BUILD_TESTS=OFF -DLOGICAL_BUILD_FUZZ=ON \
	    -DLOGICAL_SANITIZE=$(FUZZ_SANITIZE)
	$(CMAKE) --build $(FUZZ_DIR) --parallel $(JOBS)

# fuzz-run ITERATIONS SEED: each layer's campaign in turn, every one run even after a failure, the failures named.
define fuzz-run
	@[ -n "$(FUZZ_LAYERS)" ] || { echo "fuzz: no fuzz/*_driver.cpp"; exit 1; }
	@failed=""; for layer in $(FUZZ_LAYERS); do \
	   [ -f fuzz/$$layer.py ] || { echo "fuzz: fuzz/$${layer}_driver.cpp has no campaign fuzz/$$layer.py"; failed="$$failed $$layer"; continue; }; \
	   echo "── fuzz/$$layer.py --seed $(2) --iterations $(1)"; \
	   $(PYRUN) fuzz/$$layer.py --seed $(2) --iterations $(1) --driver $(FUZZ_DIR)/fuzz/$${layer}_driver \
	     || failed="$$failed $$layer"; \
	 done; \
	 [ -z "$$failed" ] || { echo "fuzz: FAILED:$$failed"; exit 1; }
endef

fuzz: fuzz-build
	$(call fuzz-run,$(or $(ITERATIONS),300),$(or $(SEED),20261203))

fuzz-long: fuzz-build
	$(call fuzz-run,$(or $(ITERATIONS),20000),$(or $(SEED),$(shell date +%s)))

# The Python binding's comparative fuzzing: every fuzz/py_<layer>.py through the extension (built first) against its
# oracle, every one run even after a failure, the failures named.
PY_FUZZ_CAMPAIGNS = $(wildcard fuzz/py_*.py)

fuzz-python: python
	@failed=""; for campaign in $(PY_FUZZ_CAMPAIGNS); do \
	   echo "── $$campaign --seed $(or $(SEED),20261224) --iterations $(or $(ITERATIONS),200)"; \
	   $(PYRUN) $$campaign --seed $(or $(SEED),20261224) --iterations $(or $(ITERATIONS),200) || failed="$$failed $$campaign"; \
	 done; \
	 [ -z "$$failed" ] || { echo "fuzz-python: FAILED:$$failed"; exit 1; }

# The C++ benchmarks and the fuzz drivers, built optimised and uninstrumented. Each benchmark writes its run
# (sciforge.bench's JSON) to standard output, kept in $(BUILD)/bench/benchmarks/<name>.json and summarised.
# Informational: benchmarks never gate.
BENCH_DIR := $(BUILD)/bench
bench-build:
	$(CMAKE) -S . -B $(BENCH_DIR) $(CMAKE_CXX) -DCMAKE_BUILD_TYPE=Release -DLOGICAL_BUILD_TESTS=OFF -DLOGICAL_BUILD_FUZZ=ON \
	    -DLOGICAL_BUILD_BENCHMARKS=ON -DSCIFORGE_INCLUDE_DIR=$(abspath $(SCIFORGE_INCLUDE))
	$(CMAKE) --build $(BENCH_DIR) --parallel $(JOBS)

bench: bench-build
	@[ -n "$(wildcard benchmarks/bench_*.cpp)" ] || { echo "bench: no benchmarks/bench_*.cpp"; exit 1; }
	@for source in $(wildcard benchmarks/bench_*.cpp); do \
	   name=$$(basename $$source .cpp); \
	   echo "── $$name"; \
	   $(BENCH_DIR)/benchmarks/$$name > $(BENCH_DIR)/benchmarks/$$name.json || exit 1; \
	   $(PYRUN) tools/bench_report.py $(BENCH_DIR)/benchmarks/$$name.json || exit 1; \
	 done

# Each layer's driver (optimised, uninstrumented) against its oracle on the same instances:
# benchmarks/bench_<layer>_compare.py --driver PATH.
bench-compare: bench-build
	@[ -n "$(wildcard benchmarks/bench_*_compare.py)" ] || { echo "bench-compare: no benchmarks/bench_*_compare.py"; exit 1; }
	@for script in $(wildcard benchmarks/bench_*_compare.py); do \
	   layer=$$(basename $$script _compare.py); layer=$${layer#bench_}; \
	   echo "── $$script"; \
	   $(PYRUN) $$script --driver $(BENCH_DIR)/fuzz/$${layer}_driver || exit 1; \
	 done

# Head-to-head native benchmark campaign against established tools (SAT, Graphs, Prolog, Datalog).
COMPETE_DIR    := $(BUILD)/compete
COMPETE_PYTHON ?= $(if $(wildcard /opt/oracles/bin/python),/opt/oracles/bin/python,$(PYTHON))
COMPETE_ARGS   ?=

compete-fetch:
	bash benchmarks/compete/fetch.sh

compete-build:
	$(CMAKE) -S . -B $(COMPETE_DIR) $(CMAKE_CXX) -DCMAKE_BUILD_TYPE=Release -DLOGICAL_BUILD_TESTS=OFF -DLOGICAL_BUILD_COMPETE=ON
	$(CMAKE) --build $(COMPETE_DIR) --parallel $(JOBS)

compete-run: compete-build
	$(COMPETE_PYTHON) benchmarks/compete/run.py --build-dir $(COMPETE_DIR)/compete $(COMPETE_ARGS)

compete: compete-fetch compete-build compete-run

# Pin drift: one SciForge version across the workflows, CMake and pyproject's sciforge-build floor, and the sibling
# checkout at that version (SciForge's tools/check-pins.sh). Skipped with a warning when the tool is absent.
check-pins:
	@if test -x $(SCIFORGE_TOOLS)/check-pins.sh; then $(SCIFORGE_TOOLS)/check-pins.sh .; \
	 else echo "check-pins: WARN — $(SCIFORGE_TOOLS)/check-pins.sh absent, skipped"; fi

# core/random.hpp and core/freeze.hpp are copied in AlgebraicAL, each project keeping its own: asserts the code (not the
# comments) still agrees with AlgebraicAL's main branch, or with SHARED_CORE (its include/algebraical/core directory).
check-layers:
	@python3 tools/check_layers.py

check-shared-core:
	@python3 tools/check_shared_core.py $(SHARED_CORE)

# pyproject.toml is the single source of the version: `make release` bumps it and __init__.py, CMakeLists.txt and
# setup.py derive it. Asserts the two literals agree and that CMake still derives (a literal there would go stale).
version-check:
	@py=$$(sed -nE 's/^version = "([0-9][0-9.]*)"/\1/p' pyproject.toml); \
	 ini=$$(sed -nE 's/^__version__ = "([0-9][0-9.]*)"/\1/p' python/logical/__init__.py); \
	 lit=$$(sed -nE 's/^project\([A-Za-z_]+ VERSION ([0-9][0-9.]*).*/\1/p' CMakeLists.txt); \
	 msc=$$(sed -nE 's/^  "version": "([0-9][0-9.]*)",/\1/p' share/minizinc/solvers/logical.msc); \
	 hpp=$$(sed -nE 's/^#define LOGICAL_VERSION_STRING "([0-9][0-9.]*)"$$/\1/p' include/logical/version.hpp); \
	 parts=$$(sed -nE 's/^#define LOGICAL_VERSION_(MAJOR|MINOR|PATCH) ([0-9]+)$$/\2/p' include/logical/version.hpp | paste -sd.); \
	 if [ -z "$$py" ]; then echo "version-check: no version found in pyproject.toml"; exit 1; fi; \
	 if [ "$$py" != "$$ini" ]; then echo "version-check: DRIFT pyproject=$$py vs __init__=$$ini"; exit 1; fi; \
	 if [ "$$py" != "$$msc" ]; then echo "version-check: DRIFT pyproject=$$py vs logical.msc=$$msc"; exit 1; fi; \
	 if [ "$$py" != "$$hpp" ]; then echo "version-check: DRIFT pyproject=$$py vs version.hpp=$$hpp"; exit 1; fi; \
	 if [ "$$py" != "$$parts" ]; then echo "version-check: DRIFT pyproject=$$py vs version.hpp's parts=$$parts"; exit 1; fi; \
	 if [ -n "$$lit" ]; then echo "version-check: CMakeLists.txt hardcodes VERSION $$lit (must derive from pyproject.toml = $$py)"; exit 1; fi; \
	 if ! grep -q 'file(READ.*pyproject\.toml' CMakeLists.txt; then echo "version-check: CMakeLists.txt must derive its version from pyproject.toml"; exit 1; fi; \
	 echo "version-check: $$py (pyproject = __init__ = logical.msc = version.hpp = CMake-derived)"

# The version `make release` (SciForge's make/release.mk, below) writes.
release-bump:
	@test -n "$(VERSION)" || { echo "release-bump: VERSION= is required"; exit 1; }
	@sed -i.bak -E "s/^version = \".*\"/version = \"$(VERSION)\"/" pyproject.toml && rm -f pyproject.toml.bak
	@sed -i.bak -E "s/^__version__ = \".*\"/__version__ = \"$(VERSION)\"/" python/logical/__init__.py && rm -f python/logical/__init__.py.bak
	@sed -i.bak -E "s/^  \"version\": \".*\",/  \"version\": \"$(VERSION)\",/" share/minizinc/solvers/logical.msc && rm -f share/minizinc/solvers/logical.msc.bak
	@y=$$(echo "$(VERSION)" | cut -d. -f1); mo=$$(echo "$(VERSION)" | cut -d. -f2); pa=$$(echo "$(VERSION)" | cut -d. -f3); \
	 sed -i.bak -E -e "s/^(#define LOGICAL_VERSION_MAJOR ).*/\1$$y/" -e "s/^(#define LOGICAL_VERSION_MINOR ).*/\1$$mo/" \
	   -e "s/^(#define LOGICAL_VERSION_PATCH ).*/\1$$pa/" -e "s/^(#define LOGICAL_VERSION_STRING ).*/\1\"$(VERSION)\"/" \
	   include/logical/version.hpp && rm -f include/logical/version.hpp.bak

install:
	$(PYTHON) -m pip install .

uninstall:
	$(PYTHON) -m pip uninstall -y scilang-logical

clean:
	rm -rf $(BUILD) dist ./*.egg-info python/*.egg-info python/logical/*.so python/logical/*.pyd
	find python -name '__pycache__' -type d -prune -exec rm -rf {} +

# The verification tiers every SciForge project shares (the sibling checkout's make/quality.mk). Optional, so that a
# checkout without the sibling still runs every other target. Cheapest first, so that a slip fails in seconds.
QUALITY_COMMIT   := format-check version-check check-layers headers-alone doc coverage-gate
QUALITY_PUSH     := actionlint check-pins doc-check misra lint-gate constexpr-check test test-gcc test-small-stack sanitize python-test fuzz fuzz-python
QUALITY_RELEASE  := fuzz-long
-include $(SCIFORGE_MAKE)/quality.mk

# The calendar release every SciForge project cuts (the sibling checkout's make/release.mk): CHANGELOG.md's
# Unreleased section becomes the release's, CI green on the commit tagged.
RELEASE_FILES      := pyproject.toml python/logical/__init__.py share/minizinc/solvers/logical.msc include/logical/version.hpp
RELEASE_CI         := ci.yml
# ci.yml's paths-ignore: a HEAD changed in those paths alone is judged by ci.yml's run before it.
RELEASE_CI_IGNORED := *.md docs/*
-include $(SCIFORGE_MAKE)/release.mk

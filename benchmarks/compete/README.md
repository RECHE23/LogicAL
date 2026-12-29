# LogicAL Head-to-Head Benchmark Campaign (`benchmarks/compete/`)

Native, reproducible head-to-head benchmarks comparing **LogicAL**'s C++20 header-only engines directly against
established solvers and libraries on standard instance sets — without Python-binding overhead on the LogicAL side and
with independent certificate / answer verification on every run.

## Quick start (fresh Debian box)

The target environment is a 4-core / 8 GiB Debian system (e.g. Debian testing / trixie / sid). Install the native
competitors and Python graph libraries into `/opt/oracles`:

```sh
# 1. Compilers, build tools, SAT solvers, SWI-Prolog, and (when packaged) Soufflé
sudo apt-get update
sudo apt-get install -y \
  build-essential cmake curl xz-utils \
  g++-14 clang \
  kissat cadical minisat \
  swi-prolog-nox \
  python3 python3-venv python3-dev

# Optional: Soufflé Datalog engine (available in Debian testing/unstable or via souffle-lang releases;
# if absent, run.py automatically falls back to / compares against its stdlib Python semi-naive baseline)
sudo apt-get install -y souffle || true

# 2. Python competitor venv (/opt/oracles — auto-detected by Makefile and run.py)
sudo python3 -m venv /opt/oracles
sudo /opt/oracles/bin/pip install --upgrade pip
sudo /opt/oracles/bin/pip install networkx python-sat ortools z3-solver

# Optional native C/C++ graph libraries (pip wheels on x86_64/arm64 Linux; skipped cleanly if absent)
sudo /opt/oracles/bin/pip install igraph networkit || true
```

Then, from the repository root (`LogicAL/`):

```sh
# Full campaign: fetch pinned checksummed datasets + build native runners + run all 5 domains
make compete JOBS=3

# Or step by step:
make compete-fetch
make compete-build JOBS=3
make compete-run COMPETE_ARGS="--timeout 60 --repeats 3"

# Run one domain or pass custom flags:
make compete-run COMPETE_ARGS="--domains sat --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains sat --sat-group holdout --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains sat --sat-group competition --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains graph --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains graph --graph-group large --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains prolog --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains datalog --timeout 60 --repeats 3"
make compete-run COMPETE_ARGS="--domains csp --timeout 60 --repeats 3"

# Offline smoke test on tiny synthetic inputs (zero network required):
python3 benchmarks/compete/run.py --smoke --build-dir build/compete/compete \
  --out-dir /tmp/logical-smoke/results --report /tmp/logical-smoke/report.md
```

Building `make compete-build` sets `-DLOGICAL_BUILD_TESTS=OFF -DLOGICAL_BUILD_COMPETE=ON` and `CMAKE_BUILD_TYPE=Release`
(`-O3 -DNDEBUG`, no `-march`). It requires a C++20 compiler and CMake — no sibling `sciforge` checkout. `libboost-graph-dev`
and `liblemon-dev` are optional: when their headers are found, `graph_boost_runner` and `graph_lemon_runner` are built
with the same warning flags; otherwise they are left out and `run.py` skips them with a reason.

Outputs (gitignored under `benchmarks/compete/data/` and `benchmarks/compete/results/`):
- `benchmarks/compete/results/{sat,graph,prolog,datalog,csp}.jsonl`: per-(tool, instance) JSONL records with median time,
  all repetition timings, peak RSS (KiB), verified answer, and status. On Linux the peak RSS is measured by GNU time
  (`/usr/bin/time`, package `time`), which forks the program from its own small process: `wait4` from `run.py` would
  add `run.py`'s own RSS, which Linux folds into a child's peak at `exec`. Without GNU time, `run.py` falls back to the
  runner's own report, else `wait4`, and the figures carry that inflation.
- `benchmarks/compete/report.md`: Markdown tables per domain showing each tool's median time, `LogicAL / best` ratio,
  LogicAL peak RSS, answer verification status, and any timeouts or failures.

---

## Native C++ runners

Built into `build/compete/compete/` by `make compete-build`. Every runner prints one JSON line (on standard output for
`sat`/`graph`/`prolog`/`datalog`, and on standard error for `csp_runner` so stdout remains pure FlatZinc output for
MiniZinc's `solns2out`) with the schema `{"tool","instance","answer","seconds","peak_rss_kb",...}`:

| Binary | Usage | What `seconds` measures |
| --- | --- | --- |
| `sat_runner` | `sat_runner file.cnf [--model-out path] [--luby]` | File read + DIMACS parse + CDCL solve (also emits `solve_seconds`) |
| `graph_runner` | `graph_runner file.txt <algo> [--source u] [--sink v]` | Algorithm call on pre-built CSR graph (also emits `load_seconds`) |
| `graph_boost_runner` | same arguments, tool name `boost` | Same split: BGL graph built in `load_seconds`, algorithm in `seconds`. Built only with Boost.Graph headers |
| `graph_lemon_runner` | same arguments, tool name `lemon` | Same split. Built only with LEMON headers, as C++17 (LEMON 1.3.1 does not compile as C++20) |
| `prolog_runner` | `prolog_runner file.pl <goal> [--first] [--occurs-check 0\|1]` | SLD query solve time (also emits `consult_seconds`, `inferences`) |
| `datalog_runner` | `datalog_runner file.dl [relation arity] [--hash]` | File read + parse + fixpoint evaluation + query (also emits `parse_seconds`, `eval_seconds`) |
| `csp_runner` | `csp_runner [-a] [-t ms] [-f] file.fzn` | File read + FlatZinc parse + CSP solve; standard FlatZinc on stdout, JSON on stderr |

---

## Domains and standard instances

All downloaded archives are pinned by URL and verified against hardcoded SHA-256 digests in
[`fetch.sh`](fetch.sh).

### 1. Satisfiability (SAT) — 55 main-suite instances (+ optional held-out set)

Competitors: `kissat`, `cadical`, `minisat` native binaries. Every `SAT` answer has its full assignment verified
against every clause of the original DIMACS `.cnf` file, and all solvers must agree on `SAT`/`UNSAT`.

| Family | Source | Count | Properties |
| --- | --- | ---: | --- |
| `uf250` | SATLIB `uf250-1065.tar.gz` (`uf250-01`..`020`) | 20 | Uniform random 3-SAT at phase transition (250 vars, 1,065 clauses, SAT) |
| `flat200` | SATLIB `flat200-479.tar.gz` (`flat200-1`..`10`) | 10 | Flat graph 3-colouring (600 vars, 2,237 clauses, SAT) |
| `logistics` | SATLIB `logistics.tar.gz` (`a`..`d`) | 4 | STRIPS planning (828–4,713 vars, 6.7k–22k clauses, SAT) |
| `bmc` | SATLIB `bmc.tar.gz` (`bmc-ibm-1,3,4,6,11,13`) | 6 | Industrial IBM bounded model checking (9.7k–51.6k vars, 55.8k–368k clauses, SAT) |
| `pigeonhole` | SATLIB `pigeon-hole.tar.gz` (`hole6`..`hole10`) | 5 | Combinatorial pigeonhole PHP(7,6)..PHP(11,10) (UNSAT) |
| `parity` | SATLIB `parity.tar.gz` (`par16-1-c`..`5-c`) | 5 | Compressed 16-bit XOR parity learning (317–349 vars, SAT) |
| `sgen` | SAT-Comp Anni 2022 via `benchmark-database.de` (`s57-100`, `s61-100`, `sgen1-sat-100-100`, `sgen1-sat-120-100`, `sgen1-unsat-73-100`) | 5 | Spence's small hard formulas (SAT + UNSAT; GBD `minisat1m = yes`) |

`prepare_data.py` also writes `sat/manifest_holdout.json` (37 instances from distinct SATLIB families such as
`uf200`, `uuf200`, `flat150`, `ais`, `bw_large`, `qg`, `hanoi`, `ii`, `jnh`, `ssa`, `bf`, `dubois`) for tuning
validation outside the reported 55-instance table. Run it explicitly with `--sat-group holdout` (or `all`) when
needed. The `main` and `holdout` instance lists are unchanged.

#### Opt-in group: `--sat-group competition` (30 instances)

`fetch.sh` also pins 30 SAT Competition formulas (GBD, `https://benchmark-database.de/file/<md5>?context=cnf`) and
`prepare_data.py` writes `sat/manifest_competition.json`. `make compete` does not run them. `--sat-group competition`
does, and `--sat-group all` is main + holdout + competition. The set was fixed by the rule below before any LogicAL
run on it, and nothing was added or dropped after seeing a LogicAL result.

**Universe.** Sequential Main tracks of 2022, 2023 and 2024, plus the sequential Anniversary track of 2022. There is
no anniversary track in 2023 or 2024 (the GBD `track` table has `anni_2022` and `main_2022`/`main_2023`/`main_2024`
only; the 2023 and 2024 anniversary pages are empty). Parallel and cloud tracks are excluded.

**Solver and time.** Armin Biere's kissat, not a MAB, SBVA or HyWalk portfolio. The published result files and columns:

- 2022: [sc2022-detailed-results.zip](https://satcompetition.github.io/2022/downloads/sc2022-detailed-results.zip), `main-seq.csv` and `anni-seq.csv`, column `kissat-sc2022-bulky`, status `verified-result`.
- 2023: [sc2023-detailed-results.zip](https://satcompetition.github.io/2023/downloads/sc2023-detailed-results.zip), `results_main_detailed.csv`, column `kissat-3.1.0`, status `vresult`. Family and filename come from `bench_meta.csv` in that zip.
- 2024: [detailed_results.zip](https://satcompetition.github.io/2024/downloads/detailed_results.zip), `detailed_main.csv`, column `kissat-sc2024`, status `vresult`. Family and filename come from [meta.csv](https://satcompetition.github.io/2024/downloads/meta.csv) (whitespace-separated). The 2024 downloads page itself is still "tbd"; the zip is linked from the 2024 index.

Solved runs store seconds. The unsolved sentinel is `10000` (PAR-2 of the 5000 s limit). An instance qualifies when the
status is `sat` or `unsat` and `1.0 <= t <= 60.0`. Family is the 2022 GBD `features.family` (the 2022 CSV has no family
column), the 2023 `bench_meta` family, and the 2024 `meta.csv` family.

**Hardware.** The 2022, 2023 and 2024 track pages say the sequential tracks ran on StarExec with a 5000 s limit and up
to 128 GB. The 2024 slides say this was the last SAT Competition on StarExec and do not state a core count. The
cluster CPU documented for that StarExec setup is an Intel Xeon E5-2609 at 2.40 GHz, which is a 4-core CPU (Intel ARK
64588); a paper on the same cluster states "Intel Xeon E5-2609 2.40GHz processor with 128 GByte". The 2014 StarExec
paper described dual-socket nodes (two of those 4-core CPUs). Kissat is single-threaded. The result CSVs themselves do
not say "4 cores".

**Size, dedup, pick.** Before the diversity pick, the xz `Content-Length` must be at most 50 MiB (`52428800`). That
dropped 7 of 1429 hash-deduped candidates (0 HEAD errors). Duplicates keep the earliest source: 2022 main, then 2022
anniversary, then 2023 main, then 2024 main. Within each `(source, status)` the rows are sorted by `(family, filename,
hash)`. The pick round-robins those four sources and alternates SAT then UNSAT (SAT first when the counts are equal)
until 15 SAT and 15 UNSAT, skipping a row whose family already has 3. The result is 30 instances, 15/15, sources
8/8/7/7, 16 families, six families at the cap of 3. Two `knights-tour` filenames contain `.sat.` but the verified
result is UNSAT; the status is the CSV, not the filename.

| Family | File | Result | Kissat (s) | Year | Track |
| --- | --- | --- | ---: | ---: | --- |
| `cryptography` | `combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2.cnf` | SAT | 52.421 | 2022 | main |
| `2d-strip-packing` | `E00N15.cnf` | UNSAT | 2.791 | 2022 | anniversary |
| `brent-equations` | `brent_51_0.07.cnf` | SAT | 1.412 | 2023 | main |
| `clique-formulas` | `clique_n2_k10.sanitized.cnf` | UNSAT | 18.143 | 2024 | main |
| `cryptography` | `mp1-21.7.cnf` | SAT | 37.032 | 2022 | main |
| `2d-strip-packing` | `E02F17.cnf` | UNSAT | 22.221 | 2022 | anniversary |
| `brent-equations` | `brent_51_0.17.cnf` | SAT | 17.670 | 2023 | main |
| `equivalence-chain-principle` | `FmlaEquivChain_4_6_6.sanitized.cnf` | UNSAT | 34.827 | 2024 | main |
| `cryptography` | `satcoin-genesis-SAT-4.cnf` | SAT | 19.842 | 2022 | main |
| `2d-strip-packing` | `E03N17.cnf` | UNSAT | 2.756 | 2022 | anniversary |
| `brent-equations` | `brent_51_0.28.cnf` | SAT | 32.184 | 2023 | main |
| `hardware-miter` | `hwmcc12miters-xits-iso-6s111.sanitized.cnf` | UNSAT | 3.171 | 2024 | main |
| `graph-isomorphism` | `cfi-rigid-r2-0072-01-or_3.cnf` | SAT | 43.428 | 2022 | main |
| `alloy-vpn-models` | `narain-vpn-clauses-10.cnf` | UNSAT | 51.296 | 2022 | anniversary |
| `cryptography-ascon` | `asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c.cnf` | SAT | 34.192 | 2023 | main |
| `hardware-miter` | `hwmcc17miters-xits-iso-6s281b35.sanitized.cnf` | UNSAT | 15.119 | 2024 | main |
| `graph-isomorphism` | `cfi-rigid-t2-0048-01-or_3.cnf` | SAT | 6.063 | 2022 | main |
| `argumentation` | `ER_500_40_2.apx_0.cnf` | UNSAT | 45.254 | 2022 | anniversary |
| `hgen` | `170223547.cnf` | SAT | 28.735 | 2023 | main |
| `hardware-miter` | `hwmcc17miters-xits-iso-oski15a08b00s.sanitized.cnf` | UNSAT | 9.131 | 2024 | main |
| `graph-isomorphism` | `cfi-rigid-t2-0048-01-or_3_shuffle_all.cnf` | SAT | 50.533 | 2022 | main |
| `argumentation` | `WS_300_24_90_10.apx_0.cnf` | UNSAT | 49.228 | 2022 | anniversary |
| `profitable-robust-production` | `PRP_20_40.cnf` | SAT | 35.488 | 2023 | main |
| `knights-tour` | `x9-08014.sat.sanitized.cnf` | UNSAT | 24.514 | 2024 | main |
| `hardware-model-checking` | `intel046_Iter124.cnf` | SAT | 33.776 | 2022 | main |
| `argumentation` | `n320p5q2_n.apx_17.cnf` | UNSAT | 50.877 | 2022 | anniversary |
| `profitable-robust-production` | `PRP_20_50.cnf` | SAT | 19.143 | 2023 | main |
| `knights-tour` | `x9-08075.sat.sanitized.cnf` | UNSAT | 26.864 | 2024 | main |
| `hardware-verification` | `velev-vliw-sat-4.0-b8.cnf` | SAT | 26.099 | 2022 | main |
| `automata-synchronization` | `crn_11_99_u.cnf` | UNSAT | 1.619 | 2022 | anniversary |

Every download is pinned by URL and SHA-256 in `fetch.sh`. `SAT` models are checked against the CNF and `UNSAT`
requires the solvers to agree, the same as the main suite.

### 2. Graphs — 3 SNAP datasets (28 graph × algorithm tasks)

Competitors: `networkx`, plus `igraph` and `networkit` when installed in `/opt/oracles` (single-threaded
`nk.setNumberOfThreads(1)` for fair comparison). Each library loads the SNAP file into its native graph structure
before timing the algorithm call (`load_seconds` is recorded separately).

| Dataset | Source | Vertices | Directed arcs | Undirected simple edges | Algorithms |
| --- | --- | ---: | ---: | ---: | --- |
| `ca-GrQc` | SNAP arXiv GR-QC collaboration | 5,242 | 28,968 | 14,484 | `bfs`, `scc`, `wcc`, `cc`, `dijkstra`, `mst`, `bridges`, `maxflow`, `matching`, `bipartite_matching` |
| `soc-Epinions1` | SNAP Epinions trust network | 75,879 | 508,837 | 405,740 | `bfs`, `scc`, `wcc`, `cc`, `dijkstra`, `mst`, `bridges`, `maxflow`, `bipartite_matching` |
| `web-Stanford` | SNAP Stanford web graph | 281,903 | 2,312,497 | 1,992,636 | `bfs`, `scc`, `wcc`, `cc`, `dijkstra`, `mst`, `bridges`, `maxflow`, `bipartite_matching` |

**Canonical preprocessing (shared by `snap_load.hpp`, used by `graph_runner`, `graph_boost_runner` and
`graph_lemon_runner`, and duplicated in `graph_competitor.py`):**
- Distinct raw node IDs are sorted ascending and densely remapped to `0..n-1`; self-loops and duplicate arcs are
  dropped so simple-graph libraries (`networkx`, `igraph`, `networkit`) and LogicAL solve identical graphs.
- Deterministic positive integer weights/capacities in `[1, 100]`: `w(u, v) = ((u * 31 + v * 17) % 100) + 1`.
- Canonical hub `source` and `sink` are chosen deterministically as the top two vertices ranked by
  `(out_deg * in_deg, out_deg, -v)` — ensuring BFS, Dijkstra and max-flow traverse each graph's giant SCC rather than
  an isolated leaf component.
- General Edmonds blossom `matching` is run only on `ca-GrQc` (O(V³) worst-case), while Hopcroft–Karp
  `bipartite_matching` (on the bipartite double cover) runs on all three graphs.

#### Opt-in group: `--graph-group large`

`graphs/manifest_large.json` adds three bigger SNAP graphs. `make compete` keeps the three above (`--graph-group main`).
`--graph-group all` runs both. Algorithms match `web-Stanford` (no blossom matching). `soc-LiveJournal1.txt.gz` is not
included: it is 259,619,239 bytes compressed, 4,847,571 nodes and 68,993,773 edges, and the uncompressed edge list plus
a residual graph does not fit an 8 GiB machine (it also cannot load under a 4 GiB cap). That is a size decision, made
before any timing.

| Dataset | Archive | Nodes | Edges | Kind |
| --- | --- | ---: | ---: | --- |
| `roadNet-CA` | `roadNet-CA.txt.gz` (17,892,860 bytes) | 1,965,206 | 2,766,607 | undirected |
| `web-Google` | `web-Google.txt.gz` (21,168,784 bytes) | 875,713 | 5,105,039 | directed |
| `com-Youtube` | `bigdata/communities/com-youtube.ungraph.txt.gz` (10,590,328 bytes; `com-Youtube.txt.gz` is 404) | 1,134,890 | 2,987,624 | undirected |

#### Boost.Graph and LEMON

When the headers are present, `run.py` runs `boost` and `lemon` on the same files and the same algorithms, in that
order after LogicAL and before the Python libraries. A missing binary is skipped with a reason, the same way a missing
Python module is. `seconds` is the algorithm call after the library graph exists, for every tool. Answers are compared
as exact strings.

Two library limits, recorded so the timings stay interpretable:

- Boost 1.90 has no Hopcroft–Karp entry point (`max_cardinality_matching.hpp` is Edmonds). LEMON's `MaxMatching` is
  Edmonds too, and `matchingSize()` is the matched-edge count. Both `matching` and `bipartite_matching` therefore run
  Edmonds. Bipartite matching uses the same directed double cover as LogicAL, so the cardinality is the Hopcroft–Karp
  number; the algorithm is not Hopcroft–Karp.
- Boost max-flow builds the residual reverse arcs with the flow graph, before the timer, and times
  `push_relabel_max_flow` only. LEMON `Preflow` builds its residual inside the timed call, which is what LogicAL's
  `max_flow` does. The flow value is what the agreement check compares.

### 3. Prolog — 18 classic van Roy / Warren / SWI `bench` programs

Competitor: `swipl -q -s file.pl -g ... -t halt` (SWI-Prolog 9.2). Both engines run with ISO default
`occurs_check = false`, verify exact solution counts on each program's `verify_goal`, and time the same calibrated
failure-driven `bench_run(K)` goal inside the engine (`steady_clock` in C++, `get_time/1` in `swipl`).

Pinned upstream archive: `SWI-Prolog/bench` commit `d7109d7704c1e1b0831ae06bcafff16e22add696` (35 programs audited
against `include/logical/logic/parser.hpp` and `include/logical/logic/sld.hpp`).

#### Included programs (18)

| Program | Upstream source | Adaptation |
| --- | --- | --- |
| `nreverse` | `SWI-Prolog/bench/programs/nreverse.pl` | Unmodified |
| `qsort` | `SWI-Prolog/bench/programs/qsort.pl` | Unmodified |
| `queens_8` | `SWI-Prolog/bench/programs/queens_8.pl` | Unmodified |
| `crypt` | `SWI-Prolog/bench/programs/crypt.pl` | Unmodified |
| `derive` | `SWI-Prolog/bench/programs/derive.pl` | Unmodified (combines `ops8`, `log10`, `divide10`) |
| `times10` | `SWI-Prolog/bench/programs/times10.pl` | Unmodified |
| `tak` | `SWI-Prolog/bench/programs/tak.pl` | Unmodified |
| `query` | `SWI-Prolog/bench/programs/query.pl` | Unmodified |
| `zebra` | `SWI-Prolog/bench/programs/zebra.pl` | Unmodified |
| `sendmore` | `SWI-Prolog/bench/programs/sendmore.pl` | Unmodified |
| `mu` | `SWI-Prolog/bench/programs/mu.pl` | Removed non-ISO `:- mode(theorem(+,+,-)).` directive |
| `eval` | `SWI-Prolog/bench/programs/eval.pl` | Removed non-ISO `:- mode(add(+,-)).` directive |
| `meta_qsort` | `SWI-Prolog/bench/programs/meta_qsort.pl` | `number(G)` → `integer(G)` (all values are integers) |
| `serialise` | `SWI-Prolog/bench/programs/serialise.pl` | Inlined ASCII code list for `atom_codes/2` (as in 1989 original) |
| `fast_mu` | `SWI-Prolog/bench/programs/fast_mu.pl` | Replaced `Diff /\ 1` and `>> 1` with `Diff mod 2` and `// 2` (for `Diff > 0`) |
| `poly_10` | `SWI-Prolog/bench/programs/poly_10.pl` | Removed `:- op(700,xfx,less_than)` (prefix `less_than/2`); `>> 1`/`<< 1` → `// 2`/`* 2` |
| `prover` | `SWI-Prolog/bench/programs/prover.pl` | Removed custom `:- op/3` directives for `#`/`&` (canonical `or/2`, `and/2`) |
| `primes` | Classic Clocksin & Mellish / van Roy list sieve | Pure-SLD replacement for SWI's `sieve.pl` (which uses `assertz`/`retractall`) |

*(Note: `ops8.pl`, `log10.pl`, and `divide10.pl` are already executed together inside `derive.pl` and are therefore not
duplicated as separate rows.)*

#### Excluded programs from `SWI-Prolog/bench` (15) and reasons

| Program | Reason excluded (unsupported in `include/logical/logic/sld.hpp` / `parser.hpp`) |
| --- | --- |
| `boyer` | Requires `functor/3`, `arg/3`, `length/2`, `append/3` builtins |
| `browse` | Requires `functor/3`, `arg/3` |
| `chat_parser` | Requires `arg/3`, `name/2`, I/O (`write/1`, `nl/0`) |
| `det` | Requires SWI-Prolog single-sided unification (`=>`) and `use_module(library(clpfd))` |
| `fib` | Requires `:- table` (SLG tabling) and unbounded bigints |
| `flatten` | Requires `functor/3`, `arg/3`, `=../2`, `@<`, `sort/2`, `name/2` |
| `moded_path` | Requires `:- table` with mode-directed lattice answer subsumption |
| `nand` | Requires `:- dynamic`, `assert/1`, `retract/1`, I/O |
| `perfect` | Requires `findall/3` and arbitrary-precision integers |
| `pingpong` | Requires `:- table` (SLG tabling) |
| `queens_clpfd` | Requires `:- use_module(library(clpfd))` |
| `reducer` | Requires `functor/3`, `arg/3`, `compare/3` |
| `sieve` | Requires `:- dynamic`, `assertz/1`, `retract/1`, `retractall/1` (covered by pure-SLD `primes.pl` instead) |
| `simple_analyzer` | Requires `functor/3`, `arg/3`, `compare/3`, `sort/2` |
| `unify` | Requires `functor/3`, `arg/3`, `compare/3`, `^` |

### 4. Datalog — 10 programs (SNAP + Soufflé suite)

Competitors: `souffle` (when available on `PATH`, invoked as `souffle -F <facts_dir> <prog.souffle.dl>`) and a pure
Python stdlib indexed semi-naive baseline (`py-seminaive`, always run). All tools must agree on exact output tuple
counts, and `logical` vs `py-seminaive` additionally cross-check a 64-bit FNV-1a hash of the sorted output relation.

Pinned upstream archive: `souffle-lang/benchmarks` commit `acd6b9ec5043109fc1e6674e759a86164634e70b`.

| Instance | Program | Facts / Workload |
| --- | --- | --- |
| `snap_tc_ca_grqc_dag` | Transitive closure (`tc`) | Full `ca-GrQc` DAG orientation `u < v` (5,242 V, 14,484 E → 185,972 tuples) |
| `snap_tc_ca_grqc_cyc400` | Transitive closure (`tc`) | Cyclic `ca-GrQc` hub-BFS-400 induced subgraph (400 V, 4,568 E → 160,000 tuples) |
| `snap_tc_epinions_dag500` | Transitive closure (`tc`) | `soc-Epinions1` hub-BFS-500 DAG (500 V → 110,595 tuples) |
| `snap_tc_stanford_dag600` | Transitive closure (`tc`) | `web-Stanford` hub-BFS-600 DAG (600 V → 50,810 tuples) |
| `snap_sg_ca_grqc_200` | Same-generation (`sg`) | `ca-GrQc` hub-BFS-200 DAG (200 V → 38,408 tuples) |
| `snap_sg_epinions_150` | Same-generation (`sg`) | `soc-Epinions1` hub-BFS-150 DAG (150 V → 22,195 tuples) |
| `snap_sg_stanford_250` | Same-generation (`sg`) | `web-Stanford` hub-BFS-250 DAG (250 V → 53,648 tuples) |
| `souffle_pointsto` | Soufflé `pointsto.dl` | Call-insensitive field-sensitive Andersen points-to analysis (mutual recursion + 3-way `store`/`alias`/`load` join) |
| `souffle_orbits` | Soufflé `orbits.dl` | Transitive closure + stratified negation (`satellite :- orbits, \+ intermediate`) |
| `souffle_family` | Soufflé `family.dl` | Multi-stratum `parent`/`ancestor`/`sibling`/`cousin` with `X \= Y` and stratified negation |

Soufflé benchmarks requiring arithmetic in rule heads/bodies (`cprog1`–`cprog5`, `topological_ordering`,
`cellular_automata`, `tak`, `sequences`), aggregation, or components are outside LogicAL's pure stratified Datalog
subset and are excluded.

### 5. Constraints (CSP) — 25 MiniZinc Challenge (2022–2025) instances across 19 families

Competitors: Gecode (`fzn-gecode -p 1`), Chuffed (`fzn-chuffed`), and OR-Tools CP-SAT (`fzn-cp-sat --threads=1`),
all three without `-f`, and LogicAL with `csp_runner -f` (free search: the variables of the model's search annotations
first, under its own heuristics, as its figures have always been measured), bundled with MiniZinc 2.11 (`~/.local/opt/minizinc/bin/minizinc` or on `PATH`). Flattening (`minizinc -c`) is excluded
for every solver alike: each model is flattened once per solver library (`share/minizinc/logical/`, `gecode`, `chuffed`,
`cp-sat`) with `--output-mode dzn --output-objective`, and each FlatZinc executable is timed directly on its `.fzn`.
Optimisation solvers run with intermediate solution output so both time to proof of optimality and the best objective
found before timeout (`T/O (<obj>)`) are recorded; cross-solver agreement verifies `UNSAT` vs `SAT`, exact equality of
proven optimal objectives, and that no timeout incumbent beats a proven optimum.

Pinned upstream archives: official MiniZinc Challenge 2022, 2023, 2024 and 2025 problem archives (`mznc2022_probs.tar.gz`
through `mznc2025_probs.tar.gz`, SHA-256 verified in [`fetch.sh`](fetch.sh)). The 25 instances span 19 distinct families
(`rotating-workforce-scheduling`, `chessboard`, `kidney-exchange`, `mrcpsp`, `pennies-opt`, `roster`,
`speck-optimisation`, `sudoku_fixed`, `table-layout`, `compression`, `neighbours`, `peacable_queens`, `portal`,
`word-equations`, `atsp`, `fbd1`, `hitori`, `is`, `mondoku`), selected from the 58/79 families compatible with LogicAL's
FlatZinc front-end and finite-domain limits (`bitset threshold = 2^24`, `value_limit = 2^52`) that Gecode solves well
under 60 s.

End-to-end MiniZinc integration works via `share/minizinc/solvers/logical.msc` and `share/minizinc/logical/` (tested
with MiniZinc 2.9.7, the Challenge image's, and 2.11; `tools/diff_flatzinc.py` compares it with Gecode):

```sh
MZN_SOLVER_PATH="$PWD/share/minizinc/solvers" minizinc --solver logical model.mzn data.dzn
```

The MiniZinc Challenge entry is a Docker image: `tools/mznc/build.sh [tag]` builds `tools/mznc/Dockerfile` from the
committed tree (the runner compiled statically in `gcc:14`, since the Challenge image has no compiler, then copied
into `minizinc/mznc2026:latest` with LogicAL as MiniZinc's default solver) and runs the Challenge's checks
(`/minizinc/fd.mpc`, `free.mpc` and `par.mpc` on its test model) and an optimisation with `-i --output-mode dzn
--output-objective`, as the Challenge calls solvers (no `-t`: the Challenge stops the process at 20 minutes and keeps
the last solution printed; the runner flushes each one). The runner's three modes match the Challenge's classes. FD
(no `-f`) follows the search annotations as written, as the FD class requires: their variable and value orders, then
its own search on the variables they leave, with learning and restarts (which only cut subtrees without a solution,
so it finds the solutions a plain search in that order finds, in the same order) but without neighbourhood dives.
FREE (`-f`) puts the annotations' variables first under its own heuristics. The parallel classes pass `-p <n>` (in
`stdFlags`): the runner then solves with `logical::csp::portfolio`, n searches sharing the best objective, one of
them following the annotations as written and the others searching freely. `MZNC_IMAGE` selects next year's image
once published.

---

## Known limitations

- **CSP search and domain limits:** LogicAL's `logical::csp` engine is a finite-domain CP solver with lazy clause
  generation (1-UIP learning, as Chuffed), `dom/wdeg` with Luby restarts, large neighbourhood search (on by default
  in the runner) and Régin/compact-table/bounds propagation, but no LP relaxation or presolve (CP-SAT) and one thread.
  FlatZinc search annotations (`int_search`, `bool_search`, `seq_search`) are followed unless `-f`, which only puts
  their variables first (`--ignore-search` ignores them); floating-point
  and set variables and unbounded integer variables are outside LogicAL's scope. Wide
  integer domains use bounds plus optional holes (instead of a bitset) once they exceed the `2^24` bitset threshold.
- **SAT inprocessing:** LogicAL's `constexpr` CDCL solver implements watched literals, 1-UIP conflict analysis,
  recursive clause minimisation, EVSIDS with phase saving, LBD database reduction, and Glucose/Luby restarts, but has no
  inprocessing (bounded variable elimination, vivification, subsumption, XOR Gaussian elimination). On large industrial
  or hard-UNSAT formulas, Kissat and CaDiCaL are expected to outperform it substantially; the report quantifies that gap
  honestly.
- **Prolog memory management:** `logical::logic::sld_engine` is `constexpr` and has no garbage collector; heap cells
  are reclaimed only on backtracking to a choicepoint. The benchmark harness uses a failure-driven repeat loop so
  repeated iterations stay in bounded memory.

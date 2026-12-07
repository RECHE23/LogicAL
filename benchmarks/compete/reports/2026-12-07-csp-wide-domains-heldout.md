# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-07 12:06 UTC
- **Host:** Linux-7.0.14-32-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 60 s, repetitions = 1 (median), smoke = False, sat-group = main, graph-group = main
- **Detected tools:**
  - `boost`: Boost.Graph (graph_boost_runner)
  - `cadical`: 2.1.3
  - `chuffed`: /opt/minizinc/bin/fzn-chuffed
  - `cp-sat`: /opt/minizinc/bin/fzn-cp-sat (1 thread)
  - `gecode`: /opt/minizinc/bin/fzn-gecode (1 thread)
  - `igraph`: 1.0.0 (/opt/oracles/bin/python)
  - `kissat`: 4.0.3-2
  - `lemon`: LEMON (graph_lemon_runner)
  - `logical`: runners in build/compete/compete
  - `minisat`: WARNING: for repeatability, setting FPU to use double precision
  - `minizinc`: MiniZinc to FlatZinc converter, version 2.11.0, build 44217507450
  - `networkit`: 11.3 (/opt/oracles/bin/python)
  - `networkx`: 3.7 (/opt/oracles/bin/python)
  - `souffle`: ----------------------------------------------------------------------------
  - `swipl`: SWI-Prolog version 9.2.9 for x86_64-linux

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| csp | 16 | 6/16 | gecode, chuffed, cp-sat | 0.51x | 0 | 42 |

## Constraints (MiniZinc Challenge 2022–2025)

Flattening (`minizinc -c`) is excluded for every solver alike: each model is flattened once per solver library, then each FlatZinc executable is timed on its `.fzn`. `gecode` (`-p 1`) and `cp-sat` (`--threads=1`) run single-threaded. `T/O (<obj>)` records the best incumbent objective found before the timeout.

| Instance | Answer | logical | gecode | chuffed | cp-sat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `2022/accap/accap_a12_f100_t60` | `SAT(130)` | T/O (130) | T/O (379) | T/O (195) | T/O (237) | — | 50.9 MiB | ok |
| `2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9` | `OPTIMAL(7)` | 11.497 s | T/O (40362) | 22.736 s | T/O (505) | 0.51x | 32.4 MiB | ok |
| `2022/blocks-world/16-4-13` | `SAT(50)` | T/O (50) | TIMEOUT | TIMEOUT | TIMEOUT | — | 69.2 MiB | ok |
| `2022/diameterc-mst/c_v15_a105_d6` | `OPTIMAL(314)` | T/O (316) | 35.896 s | 22.431 s | 5.445 s | — | 68.8 MiB | ok |
| `2023/code-generator/mips_gcc.flow.find_regno_partial` | `SAT` | 479.87 ms | 269.86 ms | 1.592 s | 12.637 s | 1.78x | 248.3 MiB | ok |
| `2023/elitserien/handball10` | `OPTIMAL(4)` | T/O (4) | 17.663 s | 7.701 s | 9.877 s | — | 79.1 MiB | ok |
| `2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input` | `OPTIMAL(33)` | 27.038 s | TIMEOUT | TIMEOUT | TIMEOUT | — | 53.1 MiB | ok |
| `2023/gametes/gamete_nl20_m30_12983649` | `SAT(6)` | T/O (6) | TIMEOUT | TIMEOUT | TIMEOUT | — | 93.0 MiB | ok |
| `2024/accap/accap_a10_f80_t50` | `SAT(109)` | T/O (109) | T/O (264) | T/O (169) | T/O (174) | — | 46.1 MiB | ok |
| `2024/aircraft-disassembly/B737NG-600-01-Anon.json` | `SAT(3315000)` | T/O (3315000) | T/O (5447750) | T/O (5447500) | T/O (5447500) | — | 150.9 MiB | ok |
| `2024/cable-tree-wiring/A022` | `SAT(5692758)` | T/O (5692758) | TIMEOUT | T/O (11401783) | T/O (12407304) | — | 47.5 MiB | ok |
| `2024/community-detection/Polblogs.s2480.k2` | `OPTIMAL(80137090)` | 220.36 ms | 23.056 s | 4.598 s | 855.93 ms | 0.26x | 38.4 MiB | ok |
| `2025/EchoSched/12-12-0-1_7` | `OPTIMAL(12135)` | 233.21 ms | T/O (12255) | 33.751 s | 11.141 s | 0.02x | 10.3 MiB | ok |
| `2025/black-hole/layout_14` | `SAT` | 32.858 s | TIMEOUT | TIMEOUT | 4.641 s | 7.08x | 74.0 MiB | ok |
| `2025/carpet-cutting/cc_rnd_12_3` | `SAT(1450)` | T/O (1450) | T/O (1730) | T/O (1530) | T/O (1530) | — | 96.2 MiB | ok |
| `2025/cgt/cgt_12_h27_r0.05_s0.5_3` | `SAT(-147768)` | T/O (-147768) | T/O (21026) | T/O (20010) | T/O (15428) | — | 105.5 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [csp] 2022/accap/accap_a12_f100_t60 / logical: SAT(130)
- [csp] 2022/accap/accap_a12_f100_t60 / gecode: SAT(379)
- [csp] 2022/accap/accap_a12_f100_t60 / chuffed: SAT(195)
- [csp] 2022/accap/accap_a12_f100_t60 / cp-sat: SAT(237)
- [csp] 2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9 / gecode: SAT(40362)
- [csp] 2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9 / cp-sat: SAT(505)
- [csp] 2022/blocks-world/16-4-13 / logical: SAT(50)
- [csp] 2022/blocks-world/16-4-13 / gecode: TIMEOUT
- [csp] 2022/blocks-world/16-4-13 / chuffed: TIMEOUT
- [csp] 2022/blocks-world/16-4-13 / cp-sat: TIMEOUT
- [csp] 2022/diameterc-mst/c_v15_a105_d6 / logical: SAT(316)
- [csp] 2023/elitserien/handball10 / logical: SAT(4)
- [csp] 2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input / gecode: TIMEOUT
- [csp] 2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input / chuffed: TIMEOUT
- [csp] 2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input / cp-sat: TIMEOUT
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / logical: SAT(6)
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / gecode: TIMEOUT
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / chuffed: TIMEOUT
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / cp-sat: TIMEOUT
- [csp] 2024/accap/accap_a10_f80_t50 / logical: SAT(109)
- [csp] 2024/accap/accap_a10_f80_t50 / gecode: SAT(264)
- [csp] 2024/accap/accap_a10_f80_t50 / chuffed: SAT(169)
- [csp] 2024/accap/accap_a10_f80_t50 / cp-sat: SAT(174)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / logical: SAT(3315000)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / gecode: SAT(5447750)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / chuffed: SAT(5447500)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / cp-sat: SAT(5447500)
- [csp] 2024/cable-tree-wiring/A022 / logical: SAT(5692758)
- [csp] 2024/cable-tree-wiring/A022 / gecode: TIMEOUT
- [csp] 2024/cable-tree-wiring/A022 / chuffed: SAT(11401783)
- [csp] 2024/cable-tree-wiring/A022 / cp-sat: SAT(12407304)
- [csp] 2025/EchoSched/12-12-0-1_7 / gecode: SAT(12255)
- [csp] 2025/black-hole/layout_14 / gecode: TIMEOUT
- [csp] 2025/black-hole/layout_14 / chuffed: TIMEOUT
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / logical: SAT(1450)
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / gecode: SAT(1730)
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / chuffed: SAT(1530)
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / cp-sat: SAT(1530)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / logical: SAT(-147768)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / gecode: SAT(21026)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / chuffed: SAT(20010)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / cp-sat: SAT(15428)

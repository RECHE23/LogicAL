# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-29 02:37 UTC
- **Host:** Linux-7.0.14-33-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 60 s, repetitions = 1 (median), smoke = False, sat-group = main, graph-group = main
- **Tools:** `logical` (`csp_runner -f`: free search with the annotations' variables first; large neighbourhood search, seed 0; the MiniZinc library of 6349278 and its follow-up), `gecode` (`fzn-gecode -p 1`), `chuffed` (`fzn-chuffed`), `cp-sat` (`fzn-cp-sat --threads=1`), the three without `-f`; MiniZinc 2.11.0 for flattening

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| csp | 16 | 6/16 | gecode, chuffed, cp-sat | 0.34x | 0 | 42 |

## Constraints (MiniZinc Challenge 2022–2025)

Flattening (`minizinc -c`) is excluded for every solver alike: each model is flattened once per solver library, then each FlatZinc executable is timed on its `.fzn`. `gecode` (`-p 1`) and `cp-sat` (`--threads=1`) run single-threaded. `T/O (<obj>)` records the best incumbent objective found before the timeout.

| Instance | Answer | logical | gecode | chuffed | cp-sat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `2022/accap/accap_a12_f100_t60` | `SAT(129)` | T/O (129) | T/O (379) | T/O (195) | T/O (237) | — | 41.8 MiB | ok |
| `2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9` | `OPTIMAL(7)` | 8.333 s | T/O (40362) | 23.296 s | T/O (505) | 0.36x | 31.5 MiB | ok |
| `2022/blocks-world/16-4-13` | `TIMEOUT` | TIMEOUT | TIMEOUT | TIMEOUT | TIMEOUT | — | 73.4 MiB | ok |
| `2022/diameterc-mst/c_v15_a105_d6` | `OPTIMAL(314)` | T/O (314) | 35.911 s | 22.525 s | 5.324 s | — | 67.6 MiB | ok |
| `2023/code-generator/mips_gcc.flow.find_regno_partial` | `SAT` | 503.57 ms | 268.88 ms | 1.619 s | 12.581 s | 1.87x | 248.4 MiB | ok |
| `2023/elitserien/handball10` | `OPTIMAL(4)` | T/O (4) | 17.779 s | 7.699 s | 9.870 s | — | 145.3 MiB | ok |
| `2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input` | `OPTIMAL(33)` | 19.768 s | TIMEOUT | TIMEOUT | TIMEOUT | — | 49.8 MiB | ok |
| `2023/gametes/gamete_nl20_m30_12983649` | `SAT(6)` | T/O (6) | TIMEOUT | TIMEOUT | TIMEOUT | — | 87.9 MiB | ok |
| `2024/accap/accap_a10_f80_t50` | `SAT(110)` | T/O (110) | T/O (264) | T/O (169) | T/O (174) | — | 47.7 MiB | ok |
| `2024/aircraft-disassembly/B737NG-600-01-Anon.json` | `SAT(3323750)` | T/O (3323750) | T/O (5447750) | T/O (5447500) | T/O (5447500) | — | 149.6 MiB | ok |
| `2024/cable-tree-wiring/A022` | `SAT(5153956)` | T/O (5153956) | TIMEOUT | T/O (11401783) | T/O (12407304) | — | 48.4 MiB | ok |
| `2024/community-detection/Polblogs.s2480.k2` | `OPTIMAL(80137090)` | 219.43 ms | 23.300 s | 4.554 s | 897.14 ms | 0.24x | 38.8 MiB | ok |
| `2025/EchoSched/12-12-0-1_7` | `OPTIMAL(12135)` | 338.44 ms | T/O (12255) | 33.664 s | 11.227 s | 0.03x | 10.4 MiB | ok |
| `2025/black-hole/layout_14` | `SAT` | 4.211 s | TIMEOUT | TIMEOUT | 4.832 s | 0.87x | 38.5 MiB | ok |
| `2025/carpet-cutting/cc_rnd_12_3` | `SAT(1270)` | T/O (1270) | T/O (1730) | T/O (1530) | T/O (1530) | — | 93.7 MiB | ok |
| `2025/cgt/cgt_12_h27_r0.05_s0.5_3` | `SAT(-181834)` | T/O (-181834) | T/O (21026) | T/O (20010) | T/O (15428) | — | 103.9 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [csp] 2022/accap/accap_a12_f100_t60 / logical: SAT(129)
- [csp] 2022/accap/accap_a12_f100_t60 / gecode: SAT(379)
- [csp] 2022/accap/accap_a12_f100_t60 / chuffed: SAT(195)
- [csp] 2022/accap/accap_a12_f100_t60 / cp-sat: SAT(237)
- [csp] 2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9 / gecode: SAT(40362)
- [csp] 2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9 / cp-sat: SAT(505)
- [csp] 2022/blocks-world/16-4-13 / logical: TIMEOUT
- [csp] 2022/blocks-world/16-4-13 / gecode: TIMEOUT
- [csp] 2022/blocks-world/16-4-13 / chuffed: TIMEOUT
- [csp] 2022/blocks-world/16-4-13 / cp-sat: TIMEOUT
- [csp] 2022/diameterc-mst/c_v15_a105_d6 / logical: SAT(314)
- [csp] 2023/elitserien/handball10 / logical: SAT(4)
- [csp] 2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input / gecode: TIMEOUT
- [csp] 2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input / chuffed: TIMEOUT
- [csp] 2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input / cp-sat: TIMEOUT
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / logical: SAT(6)
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / gecode: TIMEOUT
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / chuffed: TIMEOUT
- [csp] 2023/gametes/gamete_nl20_m30_12983649 / cp-sat: TIMEOUT
- [csp] 2024/accap/accap_a10_f80_t50 / logical: SAT(110)
- [csp] 2024/accap/accap_a10_f80_t50 / gecode: SAT(264)
- [csp] 2024/accap/accap_a10_f80_t50 / chuffed: SAT(169)
- [csp] 2024/accap/accap_a10_f80_t50 / cp-sat: SAT(174)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / logical: SAT(3323750)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / gecode: SAT(5447750)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / chuffed: SAT(5447500)
- [csp] 2024/aircraft-disassembly/B737NG-600-01-Anon.json / cp-sat: SAT(5447500)
- [csp] 2024/cable-tree-wiring/A022 / logical: SAT(5153956)
- [csp] 2024/cable-tree-wiring/A022 / gecode: TIMEOUT
- [csp] 2024/cable-tree-wiring/A022 / chuffed: SAT(11401783)
- [csp] 2024/cable-tree-wiring/A022 / cp-sat: SAT(12407304)
- [csp] 2025/EchoSched/12-12-0-1_7 / gecode: SAT(12255)
- [csp] 2025/black-hole/layout_14 / gecode: TIMEOUT
- [csp] 2025/black-hole/layout_14 / chuffed: TIMEOUT
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / logical: SAT(1270)
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / gecode: SAT(1730)
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / chuffed: SAT(1530)
- [csp] 2025/carpet-cutting/cc_rnd_12_3 / cp-sat: SAT(1530)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / logical: SAT(-181834)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / gecode: SAT(21026)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / chuffed: SAT(20010)
- [csp] 2025/cgt/cgt_12_h27_r0.05_s0.5_3 / cp-sat: SAT(15428)

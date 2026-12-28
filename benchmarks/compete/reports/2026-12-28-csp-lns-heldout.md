# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-28 (LogicAL at be40a10: large neighbourhood search on by default in `csp_runner`); competitors from the run of 2026-12-07 on the same machine, with the same versions
- **Host:** LXC container on an Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB
- **Settings:** timeout = 60 s, repetitions = 1 (median)
- **Tools:** `logical` (csp_runner, default options: LNS with seed 0), `gecode` 6.6 (`-p 1`), `chuffed` 0.14, `cp-sat` 9.15 (`--threads=1`); MiniZinc 2.11 for flattening

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements |
| --- | ---: | ---: | --- | ---: | ---: |
| csp | 16 | 6/16 | gecode, chuffed, cp-sat | 0.29x | 0 |

## Constraints: 16 held-out MiniZinc Challenge instances

Flattening is excluded for every solver alike: each model is flattened once per solver library, then each FlatZinc executable is timed on its `.fzn`. `T/O (<obj>)` records the best incumbent objective found before the timeout.

| Instance | Answer | logical | gecode | chuffed | cp-sat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `2022/accap/accap_a12_f100_t60` | `SAT(129)` | T/O (129) | T/O (379) | T/O (195) | T/O (237) | — | 41.9 MiB | ok |
| `2022/arithmetic-target/4108_with_1_2_2_3_3_5_6_6_7_8_9` | `OPTIMAL(7)` | 3.824 s | T/O (40362) | 22.736 s | T/O (505) | 0.17x | 31.5 MiB | ok |
| `2022/blocks-world/16-4-13` | `TIMEOUT` | TIMEOUT | TIMEOUT | TIMEOUT | TIMEOUT | — | 73.4 MiB | ok |
| `2022/diameterc-mst/c_v15_a105_d6` | `OPTIMAL(314)` | T/O (314) | 35.896 s | 22.431 s | 5.445 s | — | 67.5 MiB | ok |
| `2023/code-generator/mips_gcc.flow.find_regno_partial` | `SAT` | 493.07 ms | 269.86 ms | 1.592 s | 12.637 s | 1.83x | 248.4 MiB | ok |
| `2023/elitserien/handball10` | `OPTIMAL(4)` | T/O (4) | 17.663 s | 7.701 s | 9.877 s | — | 78.9 MiB | ok |
| `2023/evm-super-compilation/BDARUMA_run_code_of_0_block_108_233_1_extended_input` | `OPTIMAL(33)` | 33.014 s | TIMEOUT | TIMEOUT | TIMEOUT | — | 53.8 MiB | ok |
| `2023/gametes/gamete_nl20_m30_12983649` | `SAT(6)` | T/O (6) | TIMEOUT | TIMEOUT | TIMEOUT | — | 84.5 MiB | ok |
| `2024/accap/accap_a10_f80_t50` | `SAT(110)` | T/O (110) | T/O (264) | T/O (169) | T/O (174) | — | 47.5 MiB | ok |
| `2024/aircraft-disassembly/B737NG-600-01-Anon.json` | `SAT(3323750)` | T/O (3323750) | T/O (5447750) | T/O (5447500) | T/O (5447500) | — | 149.6 MiB | ok |
| `2024/cable-tree-wiring/A022` | `SAT(5153956)` | T/O (5153956) | TIMEOUT | T/O (11401783) | T/O (12407304) | — | 48.4 MiB | ok |
| `2024/community-detection/Polblogs.s2480.k2` | `OPTIMAL(80137090)` | 228.93 ms | 23.056 s | 4.598 s | 855.93 ms | 0.27x | 38.7 MiB | ok |
| `2025/EchoSched/12-12-0-1_7` | `OPTIMAL(12135)` | 340.36 ms | T/O (12255) | 33.751 s | 11.141 s | 0.03x | 10.3 MiB | ok |
| `2025/black-hole/layout_14` | `SAT` | 4.115 s | TIMEOUT | TIMEOUT | 4.641 s | 0.89x | 38.6 MiB | ok |
| `2025/carpet-cutting/cc_rnd_12_3` | `SAT(1270)` | T/O (1270) | T/O (1730) | T/O (1530) | T/O (1530) | — | 93.5 MiB | ok |
| `2025/cgt/cgt_12_h27_r0.05_s0.5_3` | `SAT(-181834)` | T/O (-181834) | T/O (21026) | T/O (20010) | T/O (15428) | — | 103.9 MiB | ok |

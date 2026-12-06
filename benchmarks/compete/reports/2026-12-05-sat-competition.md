# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-05 22:50 UTC
- **Host:** Linux-7.0.14-32-pve-x86_64-with-glibc2.43 (Intel(R) Core(TM) i7-9700T CPU @ 2.00GHz, 4 CPUs, 8.0 GiB)
- **Settings:** timeout = 120 s, repetitions = 1 (median), smoke = False, sat-group = competition, graph-group = main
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
| sat | 30 | 13/30 | kissat, cadical, minisat | 1.03x | 0 | 54 |

## Satisfiability (SAT)

| Instance | Answer | logical | kissat | cadical | minisat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2` | `TIMEOUT` | TIMEOUT | TIMEOUT | TIMEOUT | TIMEOUT | — | 31.1 MiB | ok |
| `2d-strip-packing/E00N15` | `UNSAT` | 765.45 ms | 1.832 s | 1.890 s | 692.34 ms | 1.11x | 13.7 MiB | ok |
| `brent-equations/brent_51_0.07` | `TIMEOUT` | TIMEOUT | 27.657 s | 1.612 s | TIMEOUT | — | 97.6 MiB | ok |
| `clique-formulas/clique_n2_k10.sanitized` | `TIMEOUT` | TIMEOUT | 34.842 s | TIMEOUT | TIMEOUT | — | 83.6 MiB | ok |
| `cryptography/mp1-21.7` | `TIMEOUT` | TIMEOUT | 37.627 s | TIMEOUT | TIMEOUT | — | 83.6 MiB | ok |
| `2d-strip-packing/E02F17` | `UNSAT` | 15.372 s | 16.299 s | 20.079 s | 35.274 s | 0.94x | 40.4 MiB | ok |
| `brent-equations/brent_51_0.17` | `TIMEOUT` | TIMEOUT | 19.507 s | 46.997 s | TIMEOUT | — | 83.6 MiB | ok |
| `equivalence-chain-principle/FmlaEquivChain_4_6_6.sanitized` | `TIMEOUT` | TIMEOUT | 31.077 s | 17.891 s | 78.631 s | — | 122.7 MiB | ok |
| `cryptography/satcoin-genesis-SAT-4` | `TIMEOUT` | TIMEOUT | 2.487 s | 562.07 ms | TIMEOUT | — | 173.9 MiB | ok |
| `2d-strip-packing/E03N17` | `UNSAT` | 434.64 ms | 2.452 s | 1.064 s | 510.24 ms | 0.85x | 24.8 MiB | ok |
| `brent-equations/brent_51_0.28` | `TIMEOUT` | TIMEOUT | 38.968 s | TIMEOUT | TIMEOUT | — | 165.0 MiB | ok |
| `hardware-miter/hwmcc12miters-xits-iso-6s111.sanitized` | `TIMEOUT` | TIMEOUT | 12.959 s | TIMEOUT | TIMEOUT | — | 476.1 MiB | ok |
| `graph-isomorphism/cfi-rigid-r2-0072-01-or_3` | `SAT` | 8.959 s | 85.483 s | TIMEOUT | TIMEOUT | 0.10x | 2180.9 MiB | ok |
| `alloy-vpn-models/narain-vpn-clauses-10` | `UNSAT` | 28.403 s | TIMEOUT | 68.124 s | 12.390 s | 2.29x | 1553.8 MiB | ok |
| `cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c` | `SAT` | 58.558 s | TIMEOUT | TIMEOUT | 49.370 s | 1.19x | 135.1 MiB | ok |
| `hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized` | `TIMEOUT` | TIMEOUT | 28.004 s | TIMEOUT | TIMEOUT | — | 2574.7 MiB | ok |
| `graph-isomorphism/cfi-rigid-t2-0048-01-or_3` | `SAT` | 20.443 s | TIMEOUT | 6.679 s | TIMEOUT | 3.06x | 1669.8 MiB | ok |
| `argumentation/ER_500_40_2.apx_0` | `TIMEOUT` | TIMEOUT | TIMEOUT | 31.109 s | TIMEOUT | — | 2574.7 MiB | ok |
| `hgen/170223547` | `TIMEOUT` | TIMEOUT | 3.558 s | 13.796 s | TIMEOUT | — | 2574.7 MiB | ok |
| `hardware-miter/hwmcc17miters-xits-iso-oski15a08b00s.sanitized` | `TIMEOUT` | TIMEOUT | 37.736 s | TIMEOUT | TIMEOUT | — | 2574.7 MiB | ok |
| `graph-isomorphism/cfi-rigid-t2-0048-01-or_3_shuffle_all` | `SAT` | 48.643 s | TIMEOUT | 51.710 s | TIMEOUT | 0.94x | 1884.7 MiB | ok |
| `argumentation/WS_300_24_90_10.apx_0` | `UNSAT` | 75.706 s | 91.143 s | 32.913 s | TIMEOUT | 2.30x | 23.0 MiB | ok |
| `profitable-robust-production/PRP_20_40` | `TIMEOUT` | TIMEOUT | 11.959 s | 3.399 s | 31.323 s | — | 2574.7 MiB | ok |
| `knights-tour/x9-08014.sat.sanitized` | `UNSAT` | 43.653 s | 31.434 s | 31.262 s | 97.136 s | 1.40x | 14.4 MiB | ok |
| `hardware-model-checking/intel046_Iter124` | `TIMEOUT` | TIMEOUT | 59.608 s | 27.930 s | TIMEOUT | — | 2574.7 MiB | ok |
| `argumentation/n320p5q2_n.apx_17` | `TIMEOUT` | TIMEOUT | TIMEOUT | 34.759 s | TIMEOUT | — | 2574.7 MiB | ok |
| `profitable-robust-production/PRP_20_50` | `TIMEOUT` | TIMEOUT | 29.065 s | 18.811 s | TIMEOUT | — | 2574.7 MiB | ok |
| `knights-tour/x9-08075.sat.sanitized` | `UNSAT` | 19.103 s | 34.245 s | 31.011 s | 63.801 s | 0.62x | 13.0 MiB | ok |
| `hardware-verification/velev-vliw-sat-4.0-b8` | `SAT` | 34.249 s | TIMEOUT | TIMEOUT | 39.486 s | 0.87x | 2100.0 MiB | ok |
| `automata-synchronization/crn_11_99_u` | `UNSAT` | 982.47 ms | 2.713 s | 846.41 ms | 90.528 s | 1.16x | 8.0 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / logical: TIMEOUT
- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / kissat: TIMEOUT
- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / cadical: TIMEOUT
- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / minisat: TIMEOUT
- [sat] brent-equations/brent_51_0.07 / logical: TIMEOUT
- [sat] brent-equations/brent_51_0.07 / minisat: TIMEOUT
- [sat] clique-formulas/clique_n2_k10.sanitized / logical: TIMEOUT
- [sat] clique-formulas/clique_n2_k10.sanitized / cadical: TIMEOUT
- [sat] clique-formulas/clique_n2_k10.sanitized / minisat: TIMEOUT
- [sat] cryptography/mp1-21.7 / logical: TIMEOUT
- [sat] cryptography/mp1-21.7 / cadical: TIMEOUT
- [sat] cryptography/mp1-21.7 / minisat: TIMEOUT
- [sat] brent-equations/brent_51_0.17 / logical: TIMEOUT
- [sat] brent-equations/brent_51_0.17 / minisat: TIMEOUT
- [sat] equivalence-chain-principle/FmlaEquivChain_4_6_6.sanitized / logical: TIMEOUT
- [sat] cryptography/satcoin-genesis-SAT-4 / logical: TIMEOUT
- [sat] cryptography/satcoin-genesis-SAT-4 / minisat: TIMEOUT
- [sat] brent-equations/brent_51_0.28 / logical: TIMEOUT
- [sat] brent-equations/brent_51_0.28 / cadical: TIMEOUT
- [sat] brent-equations/brent_51_0.28 / minisat: TIMEOUT
- [sat] hardware-miter/hwmcc12miters-xits-iso-6s111.sanitized / logical: TIMEOUT
- [sat] hardware-miter/hwmcc12miters-xits-iso-6s111.sanitized / cadical: TIMEOUT
- [sat] hardware-miter/hwmcc12miters-xits-iso-6s111.sanitized / minisat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-r2-0072-01-or_3 / cadical: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-r2-0072-01-or_3 / minisat: TIMEOUT
- [sat] alloy-vpn-models/narain-vpn-clauses-10 / kissat: TIMEOUT
- [sat] cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c / kissat: TIMEOUT
- [sat] cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c / cadical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized / logical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized / cadical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized / minisat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-t2-0048-01-or_3 / kissat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-t2-0048-01-or_3 / minisat: TIMEOUT
- [sat] argumentation/ER_500_40_2.apx_0 / logical: TIMEOUT
- [sat] argumentation/ER_500_40_2.apx_0 / kissat: TIMEOUT
- [sat] argumentation/ER_500_40_2.apx_0 / minisat: TIMEOUT
- [sat] hgen/170223547 / logical: TIMEOUT
- [sat] hgen/170223547 / minisat: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-oski15a08b00s.sanitized / logical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-oski15a08b00s.sanitized / cadical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-oski15a08b00s.sanitized / minisat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-t2-0048-01-or_3_shuffle_all / kissat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-t2-0048-01-or_3_shuffle_all / minisat: TIMEOUT
- [sat] argumentation/WS_300_24_90_10.apx_0 / minisat: TIMEOUT
- [sat] profitable-robust-production/PRP_20_40 / logical: TIMEOUT
- [sat] hardware-model-checking/intel046_Iter124 / logical: TIMEOUT
- [sat] hardware-model-checking/intel046_Iter124 / minisat: TIMEOUT
- [sat] argumentation/n320p5q2_n.apx_17 / logical: TIMEOUT
- [sat] argumentation/n320p5q2_n.apx_17 / kissat: TIMEOUT
- [sat] argumentation/n320p5q2_n.apx_17 / minisat: TIMEOUT
- [sat] profitable-robust-production/PRP_20_50 / logical: TIMEOUT
- [sat] profitable-robust-production/PRP_20_50 / minisat: TIMEOUT
- [sat] hardware-verification/velev-vliw-sat-4.0-b8 / kissat: TIMEOUT
- [sat] hardware-verification/velev-vliw-sat-4.0-b8 / cadical: TIMEOUT

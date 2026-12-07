# LogicAL Head-to-Head Benchmark Report

- **Date:** 2026-12-07 04:21 UTC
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
  - `logical`: runners in /root/satab2/new/build/compete/compete
  - `minisat`: WARNING: for repeatability, setting FPU to use double precision
  - `minizinc`: MiniZinc to FlatZinc converter, version 2.11.0, build 44217507450
  - `networkit`: 11.3 (/opt/oracles/bin/python)
  - `networkx`: 3.7 (/opt/oracles/bin/python)
  - `souffle`: ----------------------------------------------------------------------------
  - `swipl`: SWI-Prolog version 9.2.9 for x86_64-linux

## Summary

| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| sat | 30 | 17/30 | kissat, cadical, minisat | 0.56x | 0 | 50 |

## Satisfiability (SAT)

| Instance | Answer | logical | kissat | cadical | minisat | LogicAL / best | Peak RSS (LogicAL) | Check |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2` | `TIMEOUT` | TIMEOUT | TIMEOUT | TIMEOUT | TIMEOUT | — | 37.0 MiB | ok |
| `2d-strip-packing/E00N15` | `UNSAT` | 680.41 ms | 1.849 s | 1.943 s | 688.98 ms | 0.99x | 14.4 MiB | ok |
| `brent-equations/brent_51_0.07` | `TIMEOUT` | TIMEOUT | 27.360 s | 1.698 s | TIMEOUT | — | 168.6 MiB | ok |
| `clique-formulas/clique_n2_k10.sanitized` | `UNSAT` | 2.225 s | 39.806 s | TIMEOUT | TIMEOUT | 0.06x | 16.0 MiB | ok |
| `cryptography/mp1-21.7` | `SAT` | 4.688 s | 35.778 s | TIMEOUT | TIMEOUT | 0.13x | 38.0 MiB | ok |
| `2d-strip-packing/E02F17` | `UNSAT` | 15.184 s | 16.189 s | 20.240 s | 35.591 s | 0.94x | 40.5 MiB | ok |
| `brent-equations/brent_51_0.17` | `TIMEOUT` | TIMEOUT | 19.776 s | 47.298 s | TIMEOUT | — | 143.6 MiB | ok |
| `equivalence-chain-principle/FmlaEquivChain_4_6_6.sanitized` | `UNSAT` | 54.296 s | 31.283 s | 17.994 s | 78.865 s | 3.02x | 138.9 MiB | ok |
| `cryptography/satcoin-genesis-SAT-4` | `TIMEOUT` | TIMEOUT | 2.488 s | 560.11 ms | TIMEOUT | — | 174.4 MiB | ok |
| `2d-strip-packing/E03N17` | `UNSAT` | 321.98 ms | 2.485 s | 1.003 s | 525.55 ms | 0.61x | 24.8 MiB | ok |
| `brent-equations/brent_51_0.28` | `TIMEOUT` | TIMEOUT | 39.205 s | TIMEOUT | TIMEOUT | — | 167.9 MiB | ok |
| `hardware-miter/hwmcc12miters-xits-iso-6s111.sanitized` | `TIMEOUT` | TIMEOUT | 13.016 s | TIMEOUT | TIMEOUT | — | 527.9 MiB | ok |
| `graph-isomorphism/cfi-rigid-r2-0072-01-or_3` | `SAT` | 8.337 s | 78.359 s | TIMEOUT | TIMEOUT | 0.11x | 2181.1 MiB | ok |
| `alloy-vpn-models/narain-vpn-clauses-10` | `UNSAT` | 24.986 s | TIMEOUT | 68.087 s | 12.414 s | 2.01x | 1481.4 MiB | ok |
| `cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c` | `TIMEOUT` | TIMEOUT | TIMEOUT | TIMEOUT | 48.918 s | — | 2575.1 MiB | ok |
| `hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized` | `TIMEOUT` | TIMEOUT | 27.926 s | TIMEOUT | TIMEOUT | — | 2575.1 MiB | ok |
| `graph-isomorphism/cfi-rigid-t2-0048-01-or_3` | `SAT` | 7.044 s | TIMEOUT | 6.642 s | TIMEOUT | 1.06x | 1523.5 MiB | ok |
| `argumentation/ER_500_40_2.apx_0` | `UNSAT` | 72.427 s | TIMEOUT | 31.190 s | TIMEOUT | 2.32x | 56.3 MiB | ok |
| `hgen/170223547` | `TIMEOUT` | TIMEOUT | 3.550 s | 13.691 s | TIMEOUT | — | 2575.1 MiB | ok |
| `hardware-miter/hwmcc17miters-xits-iso-oski15a08b00s.sanitized` | `TIMEOUT` | TIMEOUT | 37.844 s | TIMEOUT | TIMEOUT | — | 2575.1 MiB | ok |
| `graph-isomorphism/cfi-rigid-t2-0048-01-or_3_shuffle_all` | `SAT` | 3.572 s | TIMEOUT | 51.550 s | TIMEOUT | 0.07x | 1243.8 MiB | ok |
| `argumentation/WS_300_24_90_10.apx_0` | `UNSAT` | 26.113 s | 90.455 s | 33.009 s | TIMEOUT | 0.79x | 16.8 MiB | ok |
| `profitable-robust-production/PRP_20_40` | `TIMEOUT` | TIMEOUT | 11.964 s | 3.373 s | 29.893 s | — | 2575.1 MiB | ok |
| `knights-tour/x9-08014.sat.sanitized` | `UNSAT` | 17.284 s | 31.455 s | 31.239 s | 97.198 s | 0.55x | 13.8 MiB | ok |
| `hardware-model-checking/intel046_Iter124` | `TIMEOUT` | TIMEOUT | 60.478 s | 27.867 s | TIMEOUT | — | 2575.1 MiB | ok |
| `argumentation/n320p5q2_n.apx_17` | `UNSAT` | 97.824 s | TIMEOUT | 34.844 s | TIMEOUT | 2.81x | 72.4 MiB | ok |
| `profitable-robust-production/PRP_20_50` | `TIMEOUT` | TIMEOUT | 29.097 s | 18.829 s | TIMEOUT | — | 2575.1 MiB | ok |
| `knights-tour/x9-08075.sat.sanitized` | `UNSAT` | 11.132 s | 34.611 s | 31.382 s | 64.267 s | 0.35x | 13.1 MiB | ok |
| `hardware-verification/velev-vliw-sat-4.0-b8` | `SAT` | 9.064 s | TIMEOUT | TIMEOUT | 39.590 s | 0.23x | 1790.2 MiB | ok |
| `automata-synchronization/crn_11_99_u` | `UNSAT` | 959.32 ms | 2.774 s | 851.80 ms | 90.104 s | 1.13x | 9.3 MiB | ok |

## Failures, Timeouts, and Disagreements

### Timeouts and Errors

- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / logical: TIMEOUT
- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / kissat: TIMEOUT
- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / cadical: TIMEOUT
- [sat] cryptography/combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2 / minisat: TIMEOUT
- [sat] brent-equations/brent_51_0.07 / logical: TIMEOUT
- [sat] brent-equations/brent_51_0.07 / minisat: TIMEOUT
- [sat] clique-formulas/clique_n2_k10.sanitized / cadical: TIMEOUT
- [sat] clique-formulas/clique_n2_k10.sanitized / minisat: TIMEOUT
- [sat] cryptography/mp1-21.7 / cadical: TIMEOUT
- [sat] cryptography/mp1-21.7 / minisat: TIMEOUT
- [sat] brent-equations/brent_51_0.17 / logical: TIMEOUT
- [sat] brent-equations/brent_51_0.17 / minisat: TIMEOUT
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
- [sat] cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c / logical: TIMEOUT
- [sat] cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c / kissat: TIMEOUT
- [sat] cryptography-ascon/asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c / cadical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized / logical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized / cadical: TIMEOUT
- [sat] hardware-miter/hwmcc17miters-xits-iso-6s281b35.sanitized / minisat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-t2-0048-01-or_3 / kissat: TIMEOUT
- [sat] graph-isomorphism/cfi-rigid-t2-0048-01-or_3 / minisat: TIMEOUT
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
- [sat] argumentation/n320p5q2_n.apx_17 / kissat: TIMEOUT
- [sat] argumentation/n320p5q2_n.apx_17 / minisat: TIMEOUT
- [sat] profitable-robust-production/PRP_20_50 / logical: TIMEOUT
- [sat] profitable-robust-production/PRP_20_50 / minisat: TIMEOUT
- [sat] hardware-verification/velev-vliw-sat-4.0-b8 / kissat: TIMEOUT
- [sat] hardware-verification/velev-vliw-sat-4.0-b8 / cadical: TIMEOUT

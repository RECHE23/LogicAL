#!/usr/bin/env python3
"""Prepares unpacked standard benchmark datasets under benchmarks/compete/data/.

Invoked by fetch.sh after every upstream archive has been downloaded and verified against its pinned SHA-256 checksum.
Also supports `--smoke` to generate tiny, self-contained synthetic instances (zero network required) for local smoke
testing of the runners, competitor wrappers, certificate checkers, and report generator.
"""
from __future__ import annotations

import argparse
from collections import deque
import gzip
import json
import lzma
import os
from pathlib import Path
import re
import tarfile
from typing import Dict, Iterable, List, Optional, Sequence, Tuple


# ---------------------------------------------------------------------------
# Deterministic SplitMix64 PRNG (mirrors logical::splitmix64) for reproducible
# fact generation in the Souffle benchmark programs.
# ---------------------------------------------------------------------------
class SplitMix64:
    def __init__(self, seed: int) -> None:
        self.state = seed & 0xFFFFFFFFFFFFFFFF

    def next_u64(self) -> int:
        self.state = (self.state + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        return (z ^ (z >> 31)) & 0xFFFFFFFFFFFFFFFF

    def below(self, bound: int) -> int:
        return self.next_u64() % bound


# ---------------------------------------------------------------------------
# SAT extraction (byte-exact DIMACS CNF files from verified archives)
# ---------------------------------------------------------------------------
SAT_TAR_SELECTIONS: List[Tuple[str, str, Sequence[str]]] = [
    ("uf250-1065.tar.gz", "uf250", [f"uf250-0{i}.cnf" for i in range(1, 21)]),
    ("flat200-479.tar.gz", "flat200", [f"flat200-{i}.cnf" for i in range(1, 11)]),
    ("logistics.tar.gz", "logistics", ["logistics.a.cnf", "logistics.b.cnf", "logistics.c.cnf", "logistics.d.cnf"]),
    (
        "bmc.tar.gz",
        "bmc",
        ["bmc-ibm-1.cnf", "bmc-ibm-3.cnf", "bmc-ibm-4.cnf", "bmc-ibm-6.cnf", "bmc-ibm-11.cnf", "bmc-ibm-13.cnf"],
    ),
    ("pigeon-hole.tar.gz", "pigeonhole", ["hole6.cnf", "hole7.cnf", "hole8.cnf", "hole9.cnf", "hole10.cnf"]),
    (
        "parity.tar.gz",
        "parity",
        ["par16-1-c.cnf", "par16-2-c.cnf", "par16-3-c.cnf", "par16-4-c.cnf", "par16-5-c.cnf"],
    ),
]

SAT_XZ_SELECTIONS: List[Tuple[str, str, str]] = [
    ("s57-100.cnf.xz", "sgen", "s57-100.cnf"),
    ("s61-100.cnf.xz", "sgen", "s61-100.cnf"),
    ("sgen1-sat-100-100.cnf.xz", "sgen", "sgen1-sat-100-100.cnf"),
    ("sgen1-sat-120-100.cnf.xz", "sgen", "sgen1-sat-120-100.cnf"),
    ("sgen1-unsat-73-100.cnf.xz", "sgen", "sgen1-unsat-73-100.cnf"),
]

SAT_HOLDOUT_TAR_SELECTIONS: List[Tuple[str, str, Sequence[str]]] = [
    ("uf200-860.tar.gz", "uf200", [f"uf200-0{i}.cnf" for i in range(1, 5)]),
    ("uuf200-860.tar.gz", "uuf200", [f"uuf200-0{i}.cnf" for i in range(1, 5)]),
    ("flat150-360.tar.gz", "flat150", [f"flat150-{i}.cnf" for i in range(1, 4)]),
    ("ais.tar.gz", "ais", ["ais6.cnf", "ais8.cnf", "ais10.cnf", "ais12.cnf"]),
    ("blocksworld.tar.gz", "bw_large", ["bw_large.a.cnf", "bw_large.b.cnf", "bw_large.c.cnf", "bw_large.d.cnf"]),
    ("QG.tar.gz", "qg", ["qg1-07.cnf", "qg1-08.cnf", "qg2-07.cnf", "qg2-08.cnf"]),
    ("hanoi.tar.gz", "hanoi", ["hanoi4.cnf", "hanoi5.cnf"]),
    ("inductive-inference.tar.gz", "ii", ["ii16a1.cnf", "ii16b1.cnf", "ii16c1.cnf"]),
    ("jnh.tar.gz", "jnh", ["jnh1.cnf", "jnh2.cnf", "jnh3.cnf"]),
    ("ssa.tar.gz", "ssa", ["ssa0432-003.cnf", "ssa2670-130.cnf"]),
    ("bf.tar.gz", "bf", ["bf0432-007.cnf", "bf1355-075.cnf"]),
    ("dubois.tar.gz", "dubois", ["dubois20.cnf", "dubois21.cnf"]),
]


def prepare_sat(archives: Path, data_dir: Path) -> None:
    sat_dir = data_dir / "sat"
    sat_dir.mkdir(parents=True, exist_ok=True)
    main_manifest: List[Dict[str, str]] = []
    holdout_manifest: List[Dict[str, str]] = []

    for archive_name, family, wanted in SAT_TAR_SELECTIONS:
        fam_dir = sat_dir / family
        fam_dir.mkdir(parents=True, exist_ok=True)
        wanted_set = set(wanted)
        extracted: Dict[str, Path] = {}
        with tarfile.open(archives / archive_name, "r:gz") as tf:
            for member in tf.getmembers():
                if not member.isfile():
                    continue
                base = os.path.basename(member.name)
                if base in wanted_set:
                    src = tf.extractfile(member)
                    assert src is not None
                    dst = fam_dir / base
                    # SATLIB files end with a non-DIMACS "%" line then "0"; strict parsers (kissat, cadical,
                    # minisat) reject it, so the file is cut at that line for every tool alike.
                    data = src.read()
                    cut = data.find(b"\n%")
                    dst.write_bytes(data[: cut + 1] if cut >= 0 else data)
                    extracted[base] = dst
        for base in wanted:
            if base not in extracted:
                raise RuntimeError(f"Expected {base} in {archive_name}, not found")
            main_manifest.append(
                {
                    "id": f"{family}/{base[:-4]}",
                    "family": family,
                    "path": str(extracted[base].relative_to(data_dir)),
                    "group": "main",
                }
            )

    for xz_name, family, out_name in SAT_XZ_SELECTIONS:
        fam_dir = sat_dir / family
        fam_dir.mkdir(parents=True, exist_ok=True)
        dst = fam_dir / out_name
        with lzma.open(archives / xz_name, "rb") as src:
            dst.write_bytes(src.read())
        main_manifest.append(
            {
                "id": f"{family}/{out_name[:-4]}",
                "family": family,
                "path": str(dst.relative_to(data_dir)),
                "group": "main",
            }
        )
    for archive_name, family, wanted in SAT_HOLDOUT_TAR_SELECTIONS:
        fam_dir = sat_dir / family
        fam_dir.mkdir(parents=True, exist_ok=True)
        wanted_set = set(wanted)
        extracted: Dict[str, Path] = {}
        with tarfile.open(archives / archive_name, "r:gz") as tf:
            for member in tf.getmembers():
                if not member.isfile():
                    continue
                base = os.path.basename(member.name)
                if base in wanted_set:
                    src = tf.extractfile(member)
                    assert src is not None
                    dst = fam_dir / base
                    data = src.read()
                    cut = data.find(b"\n%")
                    dst.write_bytes(data[: cut + 1] if cut >= 0 else data)
                    extracted[base] = dst
        for base in wanted:
            if base not in extracted:
                raise RuntimeError(f"Expected {base} in {archive_name}, not found")
            holdout_manifest.append(
                {
                    "id": f"{family}/{base[:-4]}",
                    "family": family,
                    "path": str(extracted[base].relative_to(data_dir)),
                    "group": "holdout",
                }
            )

    (sat_dir / "manifest_holdout.json").write_text(json.dumps(holdout_manifest, indent=2) + "\n", encoding="utf-8")
    (sat_dir / "manifest.json").write_text(json.dumps(main_manifest, indent=2) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Graphs (SNAP datasets)
# ---------------------------------------------------------------------------
SNAP_GRAPHS: List[Tuple[str, str, List[str]]] = [
    (
        "ca-GrQc.txt.gz",
        "ca-GrQc",
        ["bfs", "scc", "wcc", "cc", "dijkstra", "mst", "bridges", "maxflow", "matching", "bipartite_matching"],
    ),
    (
        "soc-Epinions1.txt.gz",
        "soc-Epinions1",
        ["bfs", "scc", "wcc", "cc", "dijkstra", "mst", "bridges", "maxflow", "bipartite_matching"],
    ),
    (
        "web-Stanford.txt.gz",
        "web-Stanford",
        ["bfs", "scc", "wcc", "cc", "dijkstra", "mst", "bridges", "maxflow", "bipartite_matching"],
    ),
]


def prepare_graphs(archives: Path, data_dir: Path) -> None:
    graph_dir = data_dir / "graphs"
    graph_dir.mkdir(parents=True, exist_ok=True)
    manifest: List[Dict[str, object]] = []
    for gz_name, name, algos in SNAP_GRAPHS:
        dst = graph_dir / f"{name}.txt"
        with gzip.open(archives / gz_name, "rb") as src:
            dst.write_bytes(src.read())
        manifest.append(
            {
                "id": name,
                "path": str(dst.relative_to(data_dir)),
                "algos": algos,
            }
        )
    (graph_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


# Opt-in SAT Competition 2022-2024 group. The selection rule is documented in README.md and was fixed before any
# LogicAL run. Order is the rule's output order. kissat_seconds is the published solver time used by that rule.
SAT_COMPETITION_XZ: List[Tuple[str, str, str, int, str, str, float]] = [
    ("sc202x-ba8621490e4e7212fffdb55fb6bd282d.cnf.xz", "cryptography", "combined-crypto1-wff-seed-108-wffvars-500-cryptocplx-31-overlap-2.cnf", 2022, "main", "sat", 52.4213),
    ("sc202x-6868da81c362fe7edb0c8c9c3734f3b1.cnf.xz", "2d-strip-packing", "E00N15.cnf", 2022, "anniversary", "unsat", 2.79069),
    ("sc202x-82fe0a5b2467d6e5299c315da8b16ec5.cnf.xz", "brent-equations", "brent_51_0.07.cnf", 2023, "main", "sat", 1.41242),
    ("sc202x-cb2e8b7fada420c5046f587ea754d052.cnf.xz", "clique-formulas", "clique_n2_k10.sanitized.cnf", 2024, "main", "unsat", 18.1429),
    ("sc202x-cd72a64e1b857fd30b9ec831cf462bf1.cnf.xz", "cryptography", "mp1-21.7.cnf", 2022, "main", "sat", 37.0319),
    ("sc202x-d32d87afa368dcdcc2dfef18573e39f4.cnf.xz", "2d-strip-packing", "E02F17.cnf", 2022, "anniversary", "unsat", 22.2215),
    ("sc202x-c9f7ca549a6773bea4628e2c66f597c6.cnf.xz", "brent-equations", "brent_51_0.17.cnf", 2023, "main", "sat", 17.6697),
    ("sc202x-9cd3acdb765c15163bc239ae3a57f880.cnf.xz", "equivalence-chain-principle", "FmlaEquivChain_4_6_6.sanitized.cnf", 2024, "main", "unsat", 34.8271),
    ("sc202x-0616ca6b1e0ae639d12e19ed310963a9.cnf.xz", "cryptography", "satcoin-genesis-SAT-4.cnf", 2022, "main", "sat", 19.8417),
    ("sc202x-09fb57fff97fc30b723f91d1c80965a6.cnf.xz", "2d-strip-packing", "E03N17.cnf", 2022, "anniversary", "unsat", 2.75594),
    ("sc202x-6e9cae5108bd423666c73aaace197769.cnf.xz", "brent-equations", "brent_51_0.28.cnf", 2023, "main", "sat", 32.1843),
    ("sc202x-f0426369f61595aee97055965ee7e6a3.cnf.xz", "hardware-miter", "hwmcc12miters-xits-iso-6s111.sanitized.cnf", 2024, "main", "unsat", 3.17066),
    ("sc202x-fb5cf4ad3c46dd294eb8253218524ba6.cnf.xz", "graph-isomorphism", "cfi-rigid-r2-0072-01-or_3.cnf", 2022, "main", "sat", 43.4276),
    ("sc202x-2ad7bdd61a586efb518cc1a175102598.cnf.xz", "alloy-vpn-models", "narain-vpn-clauses-10.cnf", 2022, "anniversary", "unsat", 51.2962),
    ("sc202x-1b02025658c2a23e1fd3ce0a9c3633cb.cnf.xz", "cryptography-ascon", "asconhashv12_opt64_H8_M2-I61h2mH5_m2_6.c.cnf", 2023, "main", "sat", 34.1923),
    ("sc202x-8d4b50ec0cf99097e9ab0835937afee5.cnf.xz", "hardware-miter", "hwmcc17miters-xits-iso-6s281b35.sanitized.cnf", 2024, "main", "unsat", 15.1189),
    ("sc202x-2748e075d4b636ef260271a35302049b.cnf.xz", "graph-isomorphism", "cfi-rigid-t2-0048-01-or_3.cnf", 2022, "main", "sat", 6.06327),
    ("sc202x-1c35c510ad106bfcdbc76ff49e710ce6.cnf.xz", "argumentation", "ER_500_40_2.apx_0.cnf", 2022, "anniversary", "unsat", 45.2539),
    ("sc202x-2d0c041c0fe72dc32527bfbf34f63e61.cnf.xz", "hgen", "170223547.cnf", 2023, "main", "sat", 28.7347),
    ("sc202x-7b48f9354d25521bd542d859c0ecdde9.cnf.xz", "hardware-miter", "hwmcc17miters-xits-iso-oski15a08b00s.sanitized.cnf", 2024, "main", "unsat", 9.13099),
    ("sc202x-d32a1553afeebf44835370c9567b3598.cnf.xz", "graph-isomorphism", "cfi-rigid-t2-0048-01-or_3_shuffle_all.cnf", 2022, "main", "sat", 50.5327),
    ("sc202x-e7736f693835ebec4ced74ad3c146e81.cnf.xz", "argumentation", "WS_300_24_90_10.apx_0.cnf", 2022, "anniversary", "unsat", 49.2276),
    ("sc202x-ddd3b43476c18cf483aac233d4dc1c68.cnf.xz", "profitable-robust-production", "PRP_20_40.cnf", 2023, "main", "sat", 35.4884),
    ("sc202x-f296fe701a562022c0de0cf565fbca7d.cnf.xz", "knights-tour", "x9-08014.sat.sanitized.cnf", 2024, "main", "unsat", 24.5139),
    ("sc202x-e28cf003c086c99f3a3d9a90aebf8ed1.cnf.xz", "hardware-model-checking", "intel046_Iter124.cnf", 2022, "main", "sat", 33.7758),
    ("sc202x-ddb3decfe4a53709806d60535bbb3de8.cnf.xz", "argumentation", "n320p5q2_n.apx_17.cnf", 2022, "anniversary", "unsat", 50.8766),
    ("sc202x-d3529338d35aa27e8024932d3b5f64b5.cnf.xz", "profitable-robust-production", "PRP_20_50.cnf", 2023, "main", "sat", 19.1429),
    ("sc202x-ad4e151d80c7012d88dd79bcfceaade5.cnf.xz", "knights-tour", "x9-08075.sat.sanitized.cnf", 2024, "main", "unsat", 26.8637),
    ("sc202x-cfa14a7015b0f7fecd98e898f3c95896.cnf.xz", "hardware-verification", "velev-vliw-sat-4.0-b8.cnf", 2022, "main", "sat", 26.0995),
    ("sc202x-ef330d1b144055436a2d576601191ea5.cnf.xz", "automata-synchronization", "crn_11_99_u.cnf", 2022, "anniversary", "unsat", 1.61902),
]

LARGE_GRAPH_ALGOS: List[str] = [
    "bfs", "scc", "wcc", "cc", "dijkstra", "mst", "bridges", "maxflow", "bipartite_matching",
]

# Output name differs from the archive for com-Youtube: SNAP publishes com-youtube.ungraph.txt.gz.
SNAP_LARGE: List[Tuple[str, str, List[str]]] = [
    ("roadNet-CA.txt.gz", "roadNet-CA", LARGE_GRAPH_ALGOS),
    ("web-Google.txt.gz", "web-Google", LARGE_GRAPH_ALGOS),
    ("com-youtube.ungraph.txt.gz", "com-Youtube", LARGE_GRAPH_ALGOS),
]


def prepare_sat_competition(archives: Path, data_dir: Path) -> None:
    """Unpack the opt-in competition group. Does not rewrite manifest.json or manifest_holdout.json."""
    sat_dir = data_dir / "sat"
    comp_dir = sat_dir / "competition"
    comp_dir.mkdir(parents=True, exist_ok=True)
    manifest: List[Dict[str, object]] = []
    for archive_name, family, out_name, year, track, result, seconds in SAT_COMPETITION_XZ:
        fam_dir = comp_dir / family
        fam_dir.mkdir(parents=True, exist_ok=True)
        dst = fam_dir / out_name
        with lzma.open(archives / archive_name, "rb") as src:
            dst.write_bytes(src.read())
        stem = out_name[:-4] if out_name.endswith(".cnf") else out_name
        manifest.append(
            {
                "id": f"{family}/{stem}",
                "family": family,
                "path": str(dst.relative_to(data_dir)),
                "group": "competition",
                "year": year,
                "track": track,
                "result": result,
                "kissat_seconds": seconds,
            }
        )
    (sat_dir / "manifest_competition.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


def prepare_graphs_large(archives: Path, data_dir: Path) -> None:
    """Unpack the opt-in large SNAP graphs. Does not rewrite graphs/manifest.json."""
    graph_dir = data_dir / "graphs"
    graph_dir.mkdir(parents=True, exist_ok=True)
    manifest: List[Dict[str, object]] = []
    for gz_name, name, algos in SNAP_LARGE:
        dst = graph_dir / f"{name}.txt"
        with gzip.open(archives / gz_name, "rb") as src:
            dst.write_bytes(src.read())
        manifest.append(
            {
                "id": name,
                "path": str(dst.relative_to(data_dir)),
                "algos": algos,
            }
        )
    (graph_dir / "manifest_large.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Prolog (classic van Roy / SWI-Prolog bench suite, SLD-compatible subset)
# ---------------------------------------------------------------------------
BENCH_HARNESS = """
% Failure-driven repetition harness (constant choicepoint depth; reclaims heap between iterations).
% bench_once/0 matches SWI-Prolog's bench harness: each iteration runs top/0 to its first success
% (benchmarks that enumerate all solutions, such as queens_8, query, sendmore and prover, do so inside top/0).
bench_once :- top, !.
bench_repeat(N) :- N > 0, (true ; N1 is N - 1, bench_repeat(N1)).
bench_run(N) :- bench_repeat(N), bench_once, fail.
bench_run(_).
"""

# Classic Clocksin & Mellish / van Roy pure-SLD Sieve of Eratosthenes on lists.
# Included because SWI-Prolog's sieve.pl relies on dynamic assertz/retractall (unsupported by LogicAL SLD).
PURE_PRIMES_PL = """% Pure-SLD Sieve of Eratosthenes (classic Clocksin & Mellish / van Roy primes benchmark).
top :- primes(500, _).

primes(Limit, Ps) :-
    integers(2, Limit, Is),
    sift(Is, Ps).

integers(Low, High, [Low|Rest]) :-
    Low =< High, !,
    M is Low + 1,
    integers(M, High, Rest).
integers(_, _, []).

sift([], []).
sift([I|Is], [I|Ps]) :-
    remove(I, Is, New),
    sift(New, Ps).

remove(_, [], []).
remove(P, [I|Is], Nis) :-
    0 =:= I mod P, !,
    remove(P, Is, Nis).
remove(P, [I|Is], [I|Nis]) :-
    remove(P, Is, Nis).
"""


def adapt_prolog_source(name: str, text: str) -> Tuple[str, str]:
    """Applies minimal, syntax-only adaptations for LogicAL's parser/SLD engine.

    Returns (adapted_text, note). Unadapted programs are returned verbatim.
    """
    if name in ("log10", "mu", "eval"):
        adapted = re.sub(r"^:-\s*mode\([^\n]*\)\.\s*\n?", "", text, flags=re.M)
        return adapted, "removed non-ISO :- mode(...) declaration directive"

    if name == "meta_qsort":
        adapted = text.replace("number(G)", "integer(G)")
        return adapted, "replaced number/1 with integer/1 (all values are integers)"

    if name == "serialise":
        codes = [ord(c) for c in "ABLE WAS I ERE I SAW ELBA"]
        adapted = text.replace(
            "atom_codes('ABLE WAS I ERE I SAW ELBA', Codes),",
            f"Codes = {codes},",
        )
        return adapted, "inlined ASCII code list in place of atom_codes/2 (as in original 1989 benchmark)"

    if name == "fast_mu":
        old = (
            "\tP is Diff/\\1,             % use and to do even test\n"
            "        (P =:= 0 ->\n"
            "                B is Diff >> 1;   % use shifts to divide by 2\n"
            "                B is ((Diff + 1) >> 1) + 1)."
        )
        new = (
            "\tP is Diff mod 2,          % arithmetic equivalent of Diff /\\ 1 (Diff > 0)\n"
            "        (P =:= 0 ->\n"
            "                B is Diff // 2;\n"
            "                B is ((Diff + 1) // 2) + 1)."
        )
        if old not in text:
            raise RuntimeError("fast_mu.pl upstream text changed unexpectedly")
        return text.replace(old, new), "replaced bitwise /\\ and >> with mod 2 and // 2 on positive Diff"

    if name == "poly_10":
        adapted = text.replace(":-op(700,xfx,less_than).\n", "")
        adapted = re.sub(r"\b([A-Za-z0-9_]+)\s+less_than\s+([A-Za-z0-9_]+)\b", r"less_than(\1, \2)", adapted)
        old_exp = "    M is N>>1,\n    N is M<<1, !,"
        new_exp = "    M is N // 2,\n    N =:= M * 2, !,"
        if old_exp not in adapted:
            raise RuntimeError("poly_10.pl upstream text changed unexpectedly")
        adapted = adapted.replace(old_exp, new_exp)
        return adapted, "replaced custom op(700,xfx,less_than) with prefix less_than/2 and shifts >>1/<<1 with //2 and *2"

    if name == "prover":
        # Replace custom operator declarations for #, &, +, - with canonical compound terms (same functors).
        adapted = re.sub(r"^:-\s*op\([^\n]+\n", "", text, flags=re.M)
        # Rewrite infix # and & in problem/3 and clauses into canonical or/2 and and/2 (pure syntax transform;
        # prefix +Atom and -Atom already parse in LogicAL's operator table with priority 200).
        replacements = [
            ("problem( 2, +a, -a & -a).", "problem( 2, +a, and(-a, -a))."),
            ("problem( 3, -a, +to_be # -to_be).", "problem( 3, -a, or(+to_be, -to_be))."),
            ("problem( 4, -a & -a, -a).", "problem( 4, and(-a, -a), -a)."),
            ("problem( 5, -a, +b # -a).", "problem( 5, -a, or(+b, -a))."),
            ("problem( 6, -a & -b, -b & -a).", "problem( 6, and(-a, -b), and(-b, -a))."),
            ("problem( 7, -a, -b # (+b & -a)).", "problem( 7, -a, or(-b, and(+b, -a)))."),
            ("problem( 8, -a # (-b # +c), -b # (-a # +c)).", "problem( 8, or(-a, or(-b, +c)), or(-b, or(-a, +c)))."),
            (
                "problem( 9, -a # +b, (+b & -c) # (-a # +c)).",
                "problem( 9, or(-a, +b), or(and(+b, -c), or(-a, +c))).",
            ),
            (
                "problem( 10, (-a # +c) & (-b # +c), (-a & -b) # +c).",
                "problem( 10, and(or(-a, +c), or(-b, +c)), or(and(-a, -b), +c)).",
            ),
            ("opposite(F0 & G0, F1 # G1)", "opposite(and(F0, G0), or(F1, G1))"),
            ("opposite(F1 # G1, F0 & G0)", "opposite(or(F1, G1), and(F0, G0))"),
            ("expand(F & G, fs(D,_,_,_), refuted) :-\n\tincludes(D, F & G), !.",
             "expand(and(F, G), fs(D,_,_,_), refuted) :-\n\tincludes(D, and(F, G)), !."),
            ("expand(F & G, fs(D,C,P,N), fs(D,C,P,N)) :-\n\tincludes(C, F & G), !.",
             "expand(and(F, G), fs(D,C,P,N), fs(D,C,P,N)) :-\n\tincludes(C, and(F, G)), !."),
            ("expand(F & G, fs(D,C,P,N), New) :- !,\n\texpand(F, fs(D,[F & G|C],P,N), Mid),",
             "expand(and(F, G), fs(D,C,P,N), New) :- !,\n\texpand(F, fs(D,[and(F, G)|C],P,N), Mid),"),
            ("expand(F # G, fs(D,C,P,N), Set) :- !,\n\topposite(F # G, Conj),",
             "expand(or(F, G), fs(D,C,P,N), Set) :- !,\n\topposite(or(F, G), Conj),"),
            ("refute(fs([F1 & G1|D], C, P, N)) :-", "refute(fs([and(F1, G1)|D], C, P, N)) :-"),
        ]
        for old_s, new_s in replacements:
            if old_s not in adapted:
                raise RuntimeError(f"prover.pl pattern not found: {old_s!r}")
            adapted = adapted.replace(old_s, new_s)
        return adapted, "replaced custom op/3 infix # and & with canonical or/2 and and/2"

    return text, "unmodified upstream"


# (program_name, timed_goal, verify_goal, description)
# Iteration counts for fast micro-benchmarks are chosen so LogicAL finishes in ~0.05-1.5 s and swipl takes
# measurable time well above clock resolution while staying far below the 60 s timeout.
PROLOG_SPECS: List[Tuple[str, str, str, str]] = [
    ("nreverse", "bench_run(500)", "nreverse([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30], R)", "Warren naive reverse of 30 elements (x500)"),
    ("qsort", "bench_run(200)", "qsort([27,74,17,33,94,18,46,83,65,2,32,53,28,85,99,47,28,82,6,11], R, [])", "Warren quicksort of 50 integers (x200)"),
    ("queens_8", "bench_run(10)", "queens(8, Qs)", "Sterling & Shapiro 8-queens, all 92 solutions (x10)"),
    ("crypt", "bench_run(50)", "top", "van Roy cryptomultiplication puzzle (x50)"),
    ("derive", "bench_run(1000)", "d((x+1)*((^(x,2)+2)*(^(x,3)+3)), x, R)", "Warren symbolic differentiation ops8+log10+divide10 (x1000)"),
    ("times10", "bench_run(2000)", "top", "Warren symbolic differentiation times10 (x2000)"),
    ("poly_10", "bench_run(5)", "top", "Haygood/Gabriel symbolic polynomial (1+x+y+z)^10 (x5)"),
    ("primes", "bench_run(5)", "primes(100, Ps)", "Clocksin & Mellish pure-SLD Sieve of Eratosthenes up to 500 (x5)"),
    ("tak", "bench_run(5)", "tak(18, 12, 6, A)", "Takeuchi recursive arithmetic tak(18,12,6) (x5)"),
    ("query", "bench_run(50)", "query(X)", "Warren country population density query (x50)"),
    ("zebra", "bench_run(10)", "zebra(H)", "Sammut 5-house zebra constraint puzzle (x10)"),
    ("sendmore", "bench_run(5)", "top", "SEND+MORE=MONEY cryptarithmetic search (x5)"),
    ("mu", "bench_run(200)", "top", "Hofstadter MU-puzzle derivation (x200)"),
    ("fast_mu", "bench_run(200)", "bench_once", "Holmer iterative-deepening MU-puzzle (x200)"),
    ("prover", "bench_run(200)", "top", "O'Keefe propositional theorem prover (x200)"),
    ("meta_qsort", "bench_run(20)", "bench_once", "Haygood meta-interpreter running Warren qsort (x20)"),
    ("serialise", "bench_run(500)", "top", "Warren tree-based list serialisation (x500)"),
    ("eval", "bench_run(20)", "top", "Wielemaker 1000-term arithmetic expression evaluation (x20)"),
]


def prepare_prolog(archives: Path, data_dir: Path) -> None:
    pl_dir = data_dir / "prolog"
    pl_dir.mkdir(parents=True, exist_ok=True)
    upstream: Dict[str, str] = {}
    with tarfile.open(archives / "swi-bench-d7109d77.tar.gz", "r:gz") as tf:
        for member in tf.getmembers():
            if member.isfile() and "/programs/" in member.name and member.name.endswith(".pl"):
                src = tf.extractfile(member)
                assert src is not None
                upstream[os.path.basename(member.name)[:-3]] = src.read().decode("utf-8")

    manifest: List[Dict[str, str]] = []
    for name, timed_goal, verify_goal, desc in PROLOG_SPECS:
        if name == "primes":
            adapted = PURE_PRIMES_PL
            note = "pure-SLD list sieve (SWI sieve.pl uses unsupported assertz/retractall)"
        else:
            if name not in upstream:
                raise RuntimeError(f"Expected {name}.pl in SWI-Prolog/bench archive")
            adapted, note = adapt_prolog_source(name, upstream[name])
        full_text = adapted.rstrip() + "\n" + BENCH_HARNESS
        dst = pl_dir / f"{name}.pl"
        dst.write_text(full_text, encoding="utf-8")
        manifest.append(
            {
                "id": name,
                "path": str(dst.relative_to(data_dir)),
                "goal": timed_goal,
                "verify_goal": verify_goal,
                "description": desc,
                "adaptation": note,
            }
        )

    (pl_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Datalog (SNAP TC + SG, plus Souffle benchmark programs: pointsto, orbits, family)
# ---------------------------------------------------------------------------
def load_snap_canonical(path: Path) -> Tuple[int, List[Tuple[int, int]]]:
    nodes = set()
    edge_set = set()
    with path.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            u, v = int(parts[0]), int(parts[1])
            nodes.add(u)
            nodes.add(v)
            if u != v:
                edge_set.add((u, v))
    idmap = {old: i for i, old in enumerate(sorted(nodes))}
    return len(idmap), sorted((idmap[u], idmap[v]) for u, v in edge_set)


def induced_hub_bfs(n: int, edges: Sequence[Tuple[int, int]], limit: int) -> Tuple[int, List[Tuple[int, int]]]:
    adj: List[List[int]] = [[] for _ in range(n)]
    in_deg = [0] * n
    for u, v in edges:
        adj[u].append(v)
        in_deg[v] += 1
    start = max(range(n), key=lambda u: (len(adj[u]) * in_deg[u], len(adj[u]), -u))
    seen = {start}
    order = [start]
    q = deque([start])
    while q and len(order) < limit:
        u = q.popleft()
        for w in adj[u]:
            if w not in seen:
                seen.add(w)
                order.append(w)
                q.append(w)
                if len(order) >= limit:
                    break
    remap = {old: i for i, old in enumerate(order)}
    sub = sorted((remap[u], remap[v]) for u, v in edges if u in remap and v in remap)
    return len(order), sub


def orient_dag(edges: Iterable[Tuple[int, int]]) -> List[Tuple[int, int]]:
    return sorted({(u, v) if u < v else (v, u) for u, v in edges if u != v})


def write_datalog_case(
    dl_dir: Path,
    data_dir: Path,
    case_id: str,
    kind: str,
    target_rel: str,
    target_arity: int,
    logical_rules: str,
    souffle_rules: str,
    fact_tables: Dict[str, List[Tuple[int, ...]]],
    description: str,
) -> Dict[str, object]:
    # 1. LogicAL .dl (Prolog-style facts + rules + query)
    dl_path = dl_dir / f"{case_id}.dl"
    lines: List[str] = []
    for rel, rows in fact_tables.items():
        for row in rows:
            args = ", ".join(str(x) for x in row)
            lines.append(f"{rel}({args}).")
    lines.append("")
    lines.append(logical_rules.strip())
    q_vars = ", ".join(f"X{i}" for i in range(target_arity))
    lines.append(f"?- {target_rel}({q_vars}).")
    dl_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    # 2. Souffle .souffle.dl + TSV .facts/ directory
    souffle_path = dl_dir / f"{case_id}.souffle.dl"
    facts_dir = dl_dir / f"{case_id}_facts"
    facts_dir.mkdir(parents=True, exist_ok=True)
    souffle_path.write_text(souffle_rules.strip() + "\n", encoding="utf-8")
    for rel, rows in fact_tables.items():
        tsv = facts_dir / f"{rel}.facts"
        tsv.write_text("".join("\t".join(str(x) for x in row) + "\n" for row in rows), encoding="utf-8")

    return {
        "id": case_id,
        "kind": kind,
        "dl_path": str(dl_path.relative_to(data_dir)),
        "souffle_path": str(souffle_path.relative_to(data_dir)),
        "facts_dir": str(facts_dir.relative_to(data_dir)),
        "target_relation": target_rel,
        "target_arity": target_arity,
        "input_facts": sum(len(rows) for rows in fact_tables.values()),
        "description": description,
    }


TC_LOGICAL = """
tc(X, Y) :- edge(X, Y).
tc(X, Y) :- edge(X, Z), tc(Z, Y).
"""

TC_SOUFFLE = """
.decl edge(x:number, y:number)
.input edge
.decl tc(x:number, y:number)
.printsize tc
tc(x, y) :- edge(x, y).
tc(x, y) :- edge(x, z), tc(z, y).
"""

SG_LOGICAL = """
sg(X, Y) :- edge(P, X), edge(P, Y), X \\= Y.
sg(X, Y) :- edge(A, X), sg(A, B), edge(B, Y).
"""

SG_SOUFFLE = """
.decl edge(x:number, y:number)
.input edge
.decl sg(x:number, y:number)
.printsize sg
sg(x, y) :- edge(p, x), edge(p, y), x != y.
sg(x, y) :- edge(a, x), sg(a, b), edge(b, y).
"""

# Adapted verbatim in semantics from souffle-lang/benchmarks/benchmarks/pointsto/pointsto.dl
POINTSTO_LOGICAL = """
assign(V1, V2) :- primitive_assign(V1, V2).
alias(V1, V2) :- var_points_to(V1, H), var_points_to(V2, H).
var_points_to(V, H) :- assign_alloc(V, H).
var_points_to(V1, H) :- assign(V2, V1), var_points_to(V2, H).
assign(V1, V2) :- store(V1, IV2, F), alias(IV2, IV1), load(IV1, V2, F).
"""

POINTSTO_SOUFFLE = """
.decl assign_alloc(v:number, h:number)
.input assign_alloc
.decl primitive_assign(s:number, d:number)
.input primitive_assign
.decl load(b:number, d:number, f:number)
.input load
.decl store(s:number, b:number, f:number)
.input store
.decl assign(s:number, d:number)
.decl var_points_to(v:number, h:number)
.decl alias(x:number, y:number)
.printsize var_points_to
assign(v1, v2) :- primitive_assign(v1, v2).
alias(v1, v2) :- var_points_to(v1, h), var_points_to(v2, h).
var_points_to(v, h) :- assign_alloc(v, h).
var_points_to(v1, h) :- assign(v2, v1), var_points_to(v2, h).
assign(v1, v2) :- store(v1, iv2, f), alias(iv2, iv1), load(iv1, v2, f).
"""

# Adapted verbatim in semantics from souffle-lang/benchmarks/benchmarks/orbits/orbits.dl
ORBITS_LOGICAL = """
orbits(X, Y) :- base_orbits(X, Y).
orbits(X, Y) :- orbits(X, Z), orbits(Z, Y).
intermediate(X, Y) :- orbits(X, Z), orbits(Z, Y).
satellite(X, Y) :- orbits(X, Y), \\+ intermediate(X, Y).
"""

ORBITS_SOUFFLE = """
.decl base_orbits(x:number, y:number)
.input base_orbits
.decl orbits(x:number, y:number)
.decl intermediate(x:number, y:number)
.decl satellite(x:number, y:number)
.printsize satellite
orbits(x, y) :- base_orbits(x, y).
orbits(x, y) :- orbits(x, z), orbits(z, y).
intermediate(x, y) :- orbits(x, z), orbits(z, y).
satellite(x, y) :- orbits(x, y), !intermediate(x, y).
"""

# Adapted verbatim in semantics from souffle-lang/benchmarks/benchmarks/family/family.dl
FAMILY_LOGICAL = """
parent(X, Y) :- father(X, Y).
parent(X, Y) :- mother(X, Y).
ancestor(X, Y) :- parent(X, Y).
ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).
grandmother(X, Y) :- mother(X, Z), ancestor(Z, Y).
sibling(X, Y) :- parent(Z, X), parent(Z, Y), X \\= Y.
cousin(X, Y) :- ancestor(Z, X), ancestor(Z, Y), X \\= Y, \\+ sibling(X, Y), \\+ parent(X, Y).
relative(X, Y) :- sibling(X, Z), parent(Z, Y).
"""

FAMILY_SOUFFLE = """
.decl father(x:number, y:number)
.input father
.decl mother(x:number, y:number)
.input mother
.decl parent(x:number, y:number)
.decl ancestor(x:number, y:number)
.decl grandmother(x:number, y:number)
.decl sibling(x:number, y:number)
.decl cousin(x:number, y:number)
.decl relative(x:number, y:number)
.printsize cousin
parent(x, y) :- father(x, y).
parent(x, y) :- mother(x, y).
ancestor(x, y) :- parent(x, y).
ancestor(x, y) :- parent(x, z), ancestor(z, y).
grandmother(x, y) :- mother(x, z), ancestor(z, y).
sibling(x, y) :- parent(z, x), parent(z, y), x != y.
cousin(x, y) :- ancestor(z, x), ancestor(z, y), x != y, !sibling(x, y), !parent(x, y).
relative(x, y) :- sibling(x, z), parent(z, y).
"""


def gen_pointsto_facts(seed: int, n_vars: int, n_objs: int, n_fields: int, n_edges: int) -> Dict[str, List[Tuple[int, ...]]]:
    rng = SplitMix64(seed)
    allocs = sorted({(rng.below(n_vars), rng.below(n_objs)) for _ in range(n_edges // 2)})
    prim = sorted({(rng.below(n_vars), rng.below(n_vars)) for _ in range(n_edges)})
    loads = sorted({(rng.below(n_vars), rng.below(n_vars), rng.below(n_fields)) for _ in range(n_edges // 2)})
    stores = sorted({(rng.below(n_vars), rng.below(n_vars), rng.below(n_fields)) for _ in range(n_edges // 2)})
    return {
        "assign_alloc": allocs,
        "primitive_assign": prim,
        "load": loads,
        "store": stores,
    }


def gen_dag_edges(seed: int, n_nodes: int, n_edges: int) -> List[Tuple[int, int]]:
    rng = SplitMix64(seed)
    edges = set()
    for _ in range(n_edges):
        a = rng.below(n_nodes)
        b = rng.below(n_nodes)
        if a != b:
            edges.add((a, b) if a < b else (b, a))
    return sorted(edges)


def gen_family_facts(seed: int, n_people: int, generations: int) -> Dict[str, List[Tuple[int, ...]]]:
    rng = SplitMix64(seed)
    per_gen = max(4, n_people // generations)
    fathers: List[Tuple[int, int]] = []
    mothers: List[Tuple[int, int]] = []
    for g in range(1, generations):
        parent_base = (g - 1) * per_gen
        child_base = g * per_gen
        half = per_gen // 2
        for c in range(per_gen):
            child = child_base + c
            dad = parent_base + rng.below(half)
            mom = parent_base + half + rng.below(per_gen - half)
            fathers.append((dad, child))
            mothers.append((mom, child))
    return {"father": sorted(set(fathers)), "mother": sorted(set(mothers))}


def prepare_datalog(archives: Path, data_dir: Path) -> None:
    # Verify the pinned Souffle benchmark archive is present and readable (confirming provenance of pointsto/orbits/family).
    souffle_tar = archives / "souffle-bench-acd6b9ec.tar.gz"
    with tarfile.open(souffle_tar, "r:gz") as tf:
        names = {os.path.basename(m.name) for m in tf.getmembers() if m.isfile()}
        for required in ("pointsto.dl", "orbits.dl", "family.dl", "tc.dl"):
            if required not in names:
                raise RuntimeError(f"Expected {required} in {souffle_tar.name}")

    dl_dir = data_dir / "datalog"
    dl_dir.mkdir(parents=True, exist_ok=True)
    graph_dir = data_dir / "graphs"

    grqc_n, grqc_e = load_snap_canonical(graph_dir / "ca-GrQc.txt")
    epin_n, epin_e = load_snap_canonical(graph_dir / "soc-Epinions1.txt")
    stan_n, stan_e = load_snap_canonical(graph_dir / "web-Stanford.txt")

    manifest: List[Dict[str, object]] = []

    # 1. SNAP Transitive Closure
    grqc_dag = orient_dag(grqc_e)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_tc_ca_grqc_dag", "tc", "tc", 2, TC_LOGICAL, TC_SOUFFLE,
            {"edge": grqc_dag},
            f"Transitive closure on full ca-GrQc DAG orientation (V={grqc_n}, E={len(grqc_dag)})",
        )
    )
    _, grqc_400 = induced_hub_bfs(grqc_n, grqc_e, 400)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_tc_ca_grqc_cyc400", "tc", "tc", 2, TC_LOGICAL, TC_SOUFFLE,
            {"edge": grqc_400},
            f"Transitive closure on cyclic ca-GrQc hub-BFS-400 (V=400, E={len(grqc_400)})",
        )
    )
    _, epin_500 = induced_hub_bfs(epin_n, epin_e, 500)
    epin_500_dag = orient_dag(epin_500)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_tc_epinions_dag500", "tc", "tc", 2, TC_LOGICAL, TC_SOUFFLE,
            {"edge": epin_500_dag},
            f"Transitive closure on soc-Epinions1 hub-BFS-500 DAG (V=500, E={len(epin_500_dag)})",
        )
    )
    _, stan_600 = induced_hub_bfs(stan_n, stan_e, 600)
    stan_600_dag = orient_dag(stan_600)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_tc_stanford_dag600", "tc", "tc", 2, TC_LOGICAL, TC_SOUFFLE,
            {"edge": stan_600_dag},
            f"Transitive closure on web-Stanford hub-BFS-600 DAG (V=600, E={len(stan_600_dag)})",
        )
    )

    # 2. SNAP Same-Generation
    _, grqc_200 = induced_hub_bfs(grqc_n, grqc_e, 200)
    grqc_200_dag = orient_dag(grqc_200)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_sg_ca_grqc_200", "sg", "sg", 2, SG_LOGICAL, SG_SOUFFLE,
            {"edge": grqc_200_dag},
            f"Same-generation on ca-GrQc hub-BFS-200 DAG (V=200, E={len(grqc_200_dag)})",
        )
    )
    _, epin_150 = induced_hub_bfs(epin_n, epin_e, 150)
    epin_150_dag = orient_dag(epin_150)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_sg_epinions_150", "sg", "sg", 2, SG_LOGICAL, SG_SOUFFLE,
            {"edge": epin_150_dag},
            f"Same-generation on soc-Epinions1 hub-BFS-150 DAG (V=150, E={len(epin_150_dag)})",
        )
    )
    _, stan_250 = induced_hub_bfs(stan_n, stan_e, 250)
    stan_250_dag = orient_dag(stan_250)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "snap_sg_stanford_250", "sg", "sg", 2, SG_LOGICAL, SG_SOUFFLE,
            {"edge": stan_250_dag},
            f"Same-generation on web-Stanford hub-BFS-250 DAG (V=250, E={len(stan_250_dag)})",
        )
    )

    # 3. Souffle benchmark programs (pointsto, orbits, family)
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "souffle_pointsto", "pointsto", "var_points_to", 2,
            POINTSTO_LOGICAL, POINTSTO_SOUFFLE,
            gen_pointsto_facts(seed=20261204, n_vars=250, n_objs=60, n_fields=8, n_edges=500),
            "Souffle field-sensitive Andersen points-to analysis (V=250, O=60, F=8)",
        )
    )
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "souffle_orbits", "orbits", "satellite", 2,
            ORBITS_LOGICAL, ORBITS_SOUFFLE,
            {"base_orbits": gen_dag_edges(seed=20261205, n_nodes=1000, n_edges=2500)},
            "Souffle orbits transitive closure + stratified negation (N=1000, E<=2500 DAG)",
        )
    )
    manifest.append(
        write_datalog_case(
            dl_dir, data_dir, "souffle_family", "family", "cousin", 2,
            FAMILY_LOGICAL, FAMILY_SOUFFLE,
            gen_family_facts(seed=20261206, n_people=300, generations=6),
            "Souffle family multi-stratum ancestor/sibling/cousin with negation (N=300, 6 generations)",
        )
    )

    (dl_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Offline tiny smoke dataset (zero network required)
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# CSP (MiniZinc Challenge 2022-2025 pinned instances, 19 families, 25 instances)
# ---------------------------------------------------------------------------
# Each entry: (archive_name, id, year, family, kind, mzn_suffix, data_suffix_or_None)
CSP_SELECTIONS: List[Tuple[str, str, int, str, str, str, Optional[str]]] = [
    ("mznc2022_probs.tar.gz", "2022/rws/e-90-s-2", 2022, "rotating-workforce-scheduling", "sat",
     "rotating-workforce-scheduling/rotating-workforce-scheduling.mzn",
     "rotating-workforce-scheduling/rws-instance-e-90-s-2.dzn"),
    ("mznc2023_probs.tar.gz", "2023/chessboard/chessboard4", 2023, "chessboard", "opt",
     "chessboard/chessboard.mzn", "chessboard/chessboard4.dzn"),
    ("mznc2023_probs.tar.gz", "2023/kidney-exchange/3_20_0.15_3", 2023, "kidney-exchange", "opt",
     "kidney-exchange/ccmcp.mzn", "kidney-exchange/3_20_0.15_3.dzn"),
    ("mznc2023_probs.tar.gz", "2023/kidney-exchange/3_20_0.30_4", 2023, "kidney-exchange", "opt",
     "kidney-exchange/ccmcp.mzn", "kidney-exchange/3_20_0.30_4.dzn"),
    ("mznc2023_probs.tar.gz", "2023/mrcpsp/j30_33_5", 2023, "mrcpsp", "opt",
     "mrcpsp/mrcpsp.mzn", "mrcpsp/j30_33_5.dzn"),
    ("mznc2023_probs.tar.gz", "2023/pennies-opt/n5", 2023, "pennies-opt", "opt",
     "pennies-opt/pennies.mzn", "pennies-opt/n5.dzn"),
    ("mznc2023_probs.tar.gz", "2023/pennies-opt/n7", 2023, "pennies-opt", "opt",
     "pennies-opt/pennies.mzn", "pennies-opt/n7.dzn"),
    ("mznc2023_probs.tar.gz", "2023/roster/dataset_10", 2023, "roster", "opt",
     "roster/roster_model.mzn", "roster/chicroster_dataset_10.dzn"),
    ("mznc2023_probs.tar.gz", "2023/roster/dataset_9", 2023, "roster", "opt",
     "roster/roster_model.mzn", "roster/chicroster_dataset_9.dzn"),
    ("mznc2023_probs.tar.gz", "2023/speck-opt/easy_1", 2023, "speck-optimisation", "opt",
     "speck-optimisation/SPECK-Optimisation.mzn", "speck-optimisation/easy_1.dzn"),
    ("mznc2023_probs.tar.gz", "2023/sudoku_fixed/p48", 2023, "sudoku_fixed", "sat",
     "sudoku_fixed/sudoku_fixed.mzn", "sudoku_fixed/sudoku_p48.dzn"),
    ("mznc2023_probs.tar.gz", "2023/table-layout/p1000_m3_r100_c10", 2023, "table-layout", "opt",
     "table-layout/TableLayout.mzn", "table-layout/p1000_m3_r100_c10.dzn"),
    ("mznc2024_probs.tar.gz", "2024/compression/bin_7", 2024, "compression", "opt",
     "compression/compression.mzn", "compression/bin_7.json"),
    ("mznc2024_probs.tar.gz", "2024/neighbours/new-2", 2024, "neighbours", "opt",
     "neighbours/neighbours-rect.mzn", "neighbours/neightbours-new-2.dzn"),
    ("mznc2024_probs.tar.gz", "2024/peacable_queens/pq_n7", 2024, "peacable_queens", "opt",
     "peacable_queens/peaceable_queens_mznc2021.mzn", "peacable_queens/pq_n7.dzn"),
    ("mznc2024_probs.tar.gz", "2024/portal/random_10_9_10", 2024, "portal", "opt",
     "portal/portal.mzn", "portal/random_10_9_10.json"),
    ("mznc2024_probs.tar.gz", "2024/word-eq/track_123", 2024, "word-equations", "sat",
     "word-equations/word_equations_01_track_123-int.mzn", None),
    ("mznc2024_probs.tar.gz", "2024/word-eq/track_140", 2024, "word-equations", "opt",
     "word-equations/word_equations_01_track_140-int.mzn", None),
    ("mznc2025_probs.tar.gz", "2025/atsp/inst1_0p05", 2025, "atsp", "opt",
     "atsp/atsp.mzn", "atsp/instance1_0p05.dzn"),
    ("mznc2025_probs.tar.gz", "2025/fbd1/FBDk04", 2025, "fbd1", "opt",
     "fbd1/FBD1.mzn", "fbd1/FBDk04.dzn"),
    ("mznc2025_probs.tar.gz", "2025/fbd1/FBDk06", 2025, "fbd1", "opt",
     "fbd1/FBD1.mzn", "fbd1/FBDk06.dzn"),
    ("mznc2025_probs.tar.gz", "2025/hitori/h5-1", 2025, "hitori", "opt",
     "hitori/hitori.mzn", "hitori/h5-1.dzn"),
    ("mznc2025_probs.tar.gz", "2025/is/vWQp9idqMs", 2025, "is", "opt",
     "is/model.mzn", "is/vWQp9idqMs.dzn"),
    ("mznc2025_probs.tar.gz", "2025/mondoku/8-8-4", 2025, "mondoku", "opt",
     "mondoku/mondoku-gcc-model-balance.mzn", "mondoku/8-8-4.dzn"),
    ("mznc2025_probs.tar.gz", "2025/mondoku/10-10-6", 2025, "mondoku", "opt",
     "mondoku/mondoku-gcc-model-balance.mzn", "mondoku/10-10-6.dzn"),
]


def prepare_csp(archives: Path, data_dir: Path) -> None:
    csp_dir = data_dir / "csp"
    csp_dir.mkdir(parents=True, exist_ok=True)

    by_archive: Dict[str, List[Tuple[str, int, str, str, str, Optional[str]]]] = {}
    for arch, inst_id, year, family, kind, mzn_suf, data_suf in CSP_SELECTIONS:
        by_archive.setdefault(arch, []).append((inst_id, year, family, kind, mzn_suf, data_suf))

    extracted_bytes: Dict[Tuple[str, str], bytes] = {}
    for arch_name, entries in by_archive.items():
        needed = set()
        for _, _, _, _, mzn_suf, data_suf in entries:
            needed.add(mzn_suf)
            if data_suf is not None:
                needed.add(data_suf)
        with tarfile.open(archives / arch_name, "r:gz") as tf:
            for member in tf.getmembers():
                if not member.isfile():
                    continue
                norm = member.name.lstrip("./")
                for suf in list(needed):
                    if norm == suf or norm.endswith("/" + suf):
                        src = tf.extractfile(member)
                        assert src is not None
                        extracted_bytes[(arch_name, suf)] = src.read()

    manifest: List[Dict[str, object]] = []
    for arch_name, inst_id, year, family, kind, mzn_suf, data_suf in CSP_SELECTIONS:
        if (arch_name, mzn_suf) not in extracted_bytes:
            raise RuntimeError(f"Expected {mzn_suf} in {arch_name}, not found")
        if data_suf is not None and (arch_name, data_suf) not in extracted_bytes:
            raise RuntimeError(f"Expected {data_suf} in {arch_name}, not found")
        inst_dir = csp_dir / inst_id
        inst_dir.mkdir(parents=True, exist_ok=True)
        mzn_dst = inst_dir / Path(mzn_suf).name
        mzn_dst.write_bytes(extracted_bytes[(arch_name, mzn_suf)])
        data_rel: Optional[str] = None
        if data_suf is not None:
            data_dst = inst_dir / Path(data_suf).name
            data_dst.write_bytes(extracted_bytes[(arch_name, data_suf)])
            data_rel = str(data_dst.relative_to(data_dir))
        manifest.append(
            {
                "id": inst_id,
                "year": year,
                "family": family,
                "kind": kind,
                "mzn_path": str(mzn_dst.relative_to(data_dir)),
                "data_path": data_rel,
            }
        )

    (csp_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


def prepare_smoke(data_dir: Path) -> None:
    data_dir.mkdir(parents=True, exist_ok=True)

    # Tiny SAT: 1 SAT (3-coloring of K3) + 1 UNSAT (PHP(4,3))
    sat_dir = data_dir / "sat" / "smoke"
    sat_dir.mkdir(parents=True, exist_ok=True)
    sat_k3 = (
        "c Tiny satisfiable 3-coloring of triangle K3\n"
        "p cnf 9 12\n"
        "1 2 3 0\n4 5 6 0\n7 8 9 0\n"
        "-1 -4 0\n-2 -5 0\n-3 -6 0\n"
        "-1 -7 0\n-2 -8 0\n-3 -9 0\n"
        "-4 -7 0\n-5 -8 0\n-6 -9 0\n"
    )
    php_clauses: List[str] = []
    # PHP(4, 3): 4 pigeons, 3 holes -> 12 vars, 4 + 3*6 = 22 clauses
    for p in range(4):
        php_clauses.append(" ".join(str(p * 3 + h + 1) for h in range(3)) + " 0")
    for h in range(3):
        for p in range(4):
            for q in range(p + 1, 4):
                php_clauses.append(f"-{p * 3 + h + 1} -{q * 3 + h + 1} 0")
    php_text = f"c Tiny UNSAT PHP(4,3)\np cnf 12 {len(php_clauses)}\n" + "\n".join(php_clauses) + "\n"

    (sat_dir / "k3_color_sat.cnf").write_text(sat_k3, encoding="utf-8")
    (sat_dir / "php43_unsat.cnf").write_text(php_text, encoding="utf-8")
    (data_dir / "sat" / "manifest.json").write_text(
        json.dumps(
            [
                {"id": "smoke/k3_color_sat", "family": "smoke", "path": "sat/smoke/k3_color_sat.cnf"},
                {"id": "smoke/php43_unsat", "family": "smoke", "path": "sat/smoke/php43_unsat.cnf"},
            ],
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )

    # Tiny Graph: 20-vertex directed graph with 2 SCCs + bridges + non-zero maxflow
    graph_dir = data_dir / "graphs"
    graph_dir.mkdir(parents=True, exist_ok=True)
    rng = SplitMix64(42)
    edges = set()
    # Two strongly connected rings of 10 nodes joined by 2 directed bridges
    for base in (0, 10):
        for i in range(10):
            edges.add((base + i, base + (i + 1) % 10))
            edges.add((base + (i + 1) % 10, base + i))
        for _ in range(12):
            u = base + rng.below(10)
            v = base + rng.below(10)
            if u != v:
                edges.add((u, v))
    edges.add((9, 10))
    edges.add((8, 11))
    # Use non-contiguous raw IDs + a self-loop to exercise SNAP normalisation!
    raw_lines = ["# Tiny smoke SNAP graph (non-contiguous IDs + self-loop)\n", "100\t100\n"]
    for u, v in sorted(edges):
        raw_lines.append(f"{100 + u * 7}\t{100 + v * 7}\n")
    (graph_dir / "tiny_snap.txt").write_text("".join(raw_lines), encoding="utf-8")
    (graph_dir / "manifest.json").write_text(
        json.dumps(
            [
                {
                    "id": "tiny_snap",
                    "path": "graphs/tiny_snap.txt",
                    "algos": ["bfs", "scc", "wcc", "cc", "dijkstra", "mst", "bridges", "maxflow", "matching", "bipartite_matching"],
                }
            ],
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )

    # Tiny Prolog: nreverse + 6-queens + primes(50)
    pl_dir = data_dir / "prolog"
    pl_dir.mkdir(parents=True, exist_ok=True)
    nrev_pl = (
        "top :- nreverse([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15], _).\n"
        "nreverse([], []).\n"
        "nreverse([H|T], R) :- nreverse(T, RT), app(RT, [H], R).\n"
        "app([], L, L).\n"
        "app([H|T], L, [H|R]) :- app(T, L, R).\n"
        + BENCH_HARNESS
    )
    queens6_pl = (
        "top :- queens(6, _), fail.\ntop.\n"
        "queens(N, Qs) :- range(1, N, Ns), queens(Ns, [], Qs).\n"
        "queens([], Qs, Qs).\n"
        "queens(Us, Safe, Qs) :- sel(Us, Us1, Q), safe(Safe, Q, 1), queens(Us1, [Q|Safe], Qs).\n"
        "safe([], _, _) :- !.\n"
        "safe([Y|Ys], X, D) :- X =\\= Y + D, X =\\= Y - D, D1 is D + 1, safe(Ys, X, D1).\n"
        "sel([X|Xs], Xs, X).\n"
        "sel([Y|Ys], [Y|Zs], X) :- sel(Ys, Zs, X).\n"
        "range(N, N, [N]) :- !.\n"
        "range(M, N, [M|Ns]) :- M < N, M1 is M + 1, range(M1, N, Ns).\n"
        + BENCH_HARNESS
    )
    (pl_dir / "smoke_nrev.pl").write_text(nrev_pl, encoding="utf-8")
    (pl_dir / "smoke_queens6.pl").write_text(queens6_pl, encoding="utf-8")
    (pl_dir / "smoke_primes.pl").write_text(PURE_PRIMES_PL + BENCH_HARNESS, encoding="utf-8")
    (pl_dir / "manifest.json").write_text(
        json.dumps(
            [
                {
                    "id": "smoke_nrev",
                    "path": "prolog/smoke_nrev.pl",
                    "goal": "bench_run(20)",
                    "verify_goal": "nreverse([1,2,3,4,5,6,7,8,9,10], R)",
                    "description": "Smoke naive reverse",
                    "adaptation": "synthetic smoke",
                },
                {
                    "id": "smoke_queens6",
                    "path": "prolog/smoke_queens6.pl",
                    "goal": "queens(6, Qs)",
                    "verify_goal": "queens(6, Qs)",
                    "description": "Smoke 6-queens (4 solutions)",
                    "adaptation": "synthetic smoke",
                },
                {
                    "id": "smoke_primes",
                    "path": "prolog/smoke_primes.pl",
                    "goal": "primes(50, Ps)",
                    "verify_goal": "primes(50, Ps)",
                    "description": "Smoke pure-SLD primes up to 50",
                    "adaptation": "synthetic smoke",
                },
            ],
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )

    # Tiny Datalog: TC, SG, pointsto, orbits, family
    dl_dir = data_dir / "datalog"
    dl_dir.mkdir(parents=True, exist_ok=True)
    tiny_dag = gen_dag_edges(seed=101, n_nodes=25, n_edges=60)
    dl_manifest = [
        write_datalog_case(
            dl_dir, data_dir, "smoke_tc", "tc", "tc", 2, TC_LOGICAL, TC_SOUFFLE,
            {"edge": tiny_dag}, "Smoke transitive closure (V=25 DAG)",
        ),
        write_datalog_case(
            dl_dir, data_dir, "smoke_sg", "sg", "sg", 2, SG_LOGICAL, SG_SOUFFLE,
            {"edge": tiny_dag}, "Smoke same-generation (V=25 DAG)",
        ),
        write_datalog_case(
            dl_dir, data_dir, "smoke_pointsto", "pointsto", "var_points_to", 2,
            POINTSTO_LOGICAL, POINTSTO_SOUFFLE,
            gen_pointsto_facts(seed=102, n_vars=20, n_objs=8, n_fields=3, n_edges=35),
            "Smoke Andersen points-to analysis",
        ),
        write_datalog_case(
            dl_dir, data_dir, "smoke_orbits", "orbits", "satellite", 2,
            ORBITS_LOGICAL, ORBITS_SOUFFLE,
            {"base_orbits": tiny_dag}, "Smoke orbits with stratified negation",
        ),
        write_datalog_case(
            dl_dir, data_dir, "smoke_family", "family", "cousin", 2,
            FAMILY_LOGICAL, FAMILY_SOUFFLE,
            gen_family_facts(seed=103, n_people=32, generations=4),
            "Smoke family multi-stratum negation",
        ),
    ]
    (dl_dir / "manifest.json").write_text(json.dumps(dl_manifest, indent=2) + "\n", encoding="utf-8")

    # Tiny CSP: 6-queens (SAT), 0/1 knapsack (OPT), 3-queens (UNSAT)
    csp_dir = data_dir / "csp" / "smoke"
    csp_dir.mkdir(parents=True, exist_ok=True)
    (csp_dir / "queens6.mzn").write_text(
        'include "globals.mzn";\n'
        "array [1..6] of var 1..6: q;\n"
        "constraint all_different(q);\n"
        "constraint all_different([q[i] + i | i in 1..6]);\n"
        "constraint all_different([q[i] - i | i in 1..6]);\n"
        "solve satisfy;\n",
        encoding="utf-8",
    )
    (csp_dir / "knapsack.mzn").write_text(
        "array [1..6] of int: w = [4, 3, 5, 7, 2, 6];\n"
        "array [1..6] of int: v = [7, 4, 8, 11, 3, 9];\n"
        "array [1..6] of var bool: x;\n"
        "constraint sum (i in 1..6) (w[i] * x[i]) <= 15;\n"
        "solve maximize sum (i in 1..6) (v[i] * x[i]);\n",
        encoding="utf-8",
    )
    (csp_dir / "queens3_unsat.mzn").write_text(
        'include "globals.mzn";\n'
        "array [1..3] of var 1..3: q;\n"
        "constraint all_different(q);\n"
        "constraint all_different([q[i] + i | i in 1..3]);\n"
        "constraint all_different([q[i] - i | i in 1..3]);\n"
        "solve satisfy;\n",
        encoding="utf-8",
    )
    (data_dir / "csp" / "manifest.json").write_text(
        json.dumps(
            [
                {"id": "smoke/queens6", "year": 0, "family": "smoke", "kind": "sat",
                 "mzn_path": "csp/smoke/queens6.mzn", "data_path": None},
                {"id": "smoke/knapsack", "year": 0, "family": "smoke", "kind": "opt",
                 "mzn_path": "csp/smoke/knapsack.mzn", "data_path": None},
                {"id": "smoke/queens3_unsat", "year": 0, "family": "smoke", "kind": "sat",
                 "mzn_path": "csp/smoke/queens3_unsat.mzn", "data_path": None},
            ],
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--archives", type=Path, help="Directory holding verified downloaded archives")
    ap.add_argument("--data-dir", type=Path, required=True, help="Output data directory")
    ap.add_argument("--smoke", action="store_true", help="Generate tiny offline smoke datasets instead of unpacking archives")
    ap.add_argument("--only-csp", action="store_true", help="Unpack only the CSP (MiniZinc Challenge) domain")
    ap.add_argument(
        "--only",
        default=None,
        help="Comma-separated subset: sat,holdout,competition,graphs,large,prolog,datalog,csp",
    )
    args = ap.parse_args()

    if args.smoke:
        prepare_smoke(args.data_dir)
        print(f"prepare_data.py: generated offline smoke dataset in {args.data_dir}")
        return 0

    if not args.archives:
        ap.error("--archives is required unless --smoke is set")

    if args.only_csp and args.only:
        ap.error("pass either --only-csp or --only, not both")
    known = {"sat", "holdout", "competition", "graphs", "large", "prolog", "datalog", "csp"}
    if args.only_csp:
        only = {"csp"}
    elif args.only:
        only = {part.strip() for part in args.only.split(",") if part.strip()}
        unknown = sorted(only - known)
        if unknown:
            ap.error("unknown --only group(s): " + ", ".join(unknown))
    else:
        only = set(known)

    # sat and holdout share one unpacker: it writes both manifests and needs both archive sets.
    if "sat" in only or "holdout" in only:
        prepare_sat(args.archives, args.data_dir)
    if "competition" in only:
        prepare_sat_competition(args.archives, args.data_dir)
    if "graphs" in only:
        prepare_graphs(args.archives, args.data_dir)
    if "large" in only:
        prepare_graphs_large(args.archives, args.data_dir)
    if "prolog" in only:
        prepare_prolog(args.archives, args.data_dir)
    if "datalog" in only:
        prepare_datalog(args.archives, args.data_dir)
    if "csp" in only:
        prepare_csp(args.archives, args.data_dir)
    print(f"prepare_data.py: prepared {', '.join(sorted(only))} in {args.data_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

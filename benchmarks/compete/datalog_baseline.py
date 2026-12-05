#!/usr/bin/env python3
"""Pure Python stdlib semi-naive Datalog baseline for head-to-head comparison and answer cross-checking.

Supports the five benchmark program families in benchmarks/compete/data/datalog/:
  tc, sg, pointsto, orbits, family

Reads the exact TSV .facts/ files shared with Souffle, runs indexed semi-naive fixpoint evaluation, and emits:
  {"tool":"py-seminaive","instance":...,"answer":"tuples=...", "seconds":..., "peak_rss_kb":...}
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import resource
import sys
import time
from typing import Dict, Iterable, List, Set, Tuple


def peak_rss_kb() -> int:
    if sys.platform.startswith("linux"):
        try:
            with open("/proc/self/status", "r", encoding="utf-8") as fh:
                for line in fh:
                    if line.startswith("VmHWM:"):
                        return int(line.split()[1])
        except OSError:
            pass
    rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    if sys.platform == "darwin":
        return int(rss // 1024)
    return int(rss)


def read_facts(path: Path) -> List[Tuple[int, ...]]:
    rows: List[Tuple[int, ...]] = []
    with path.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            rows.append(tuple(int(x) for x in line.split()))
    return rows


def hash_tuples(rows: Iterable[Tuple[int, ...]]) -> str:
    """Matches datalog_runner.cpp's 64-bit FNV-1a hash over sorted integer tuples."""
    h = 0xCBF29CE484222325
    mask = 0xFFFFFFFFFFFFFFFF
    for row in sorted(rows):
        text = "\t".join(str(x) for x in row) + "\n"
        for b in text.encode("utf-8"):
            h ^= b
            h = (h * 0x100000001B3) & mask
    return f"{h:016x}"


def eval_tc(facts_dir: Path) -> Set[Tuple[int, int]]:
    edges = [(a, b) for a, b in read_facts(facts_dir / "edge.facts")]
    pred: Dict[int, List[int]] = {}
    for a, b in edges:
        pred.setdefault(b, []).append(a)
    tc: Set[Tuple[int, int]] = set(edges)
    delta: Set[Tuple[int, int]] = set(edges)
    while delta:
        nxt: Set[Tuple[int, int]] = set()
        for z, y in delta:
            for x in pred.get(z, ()):
                pair = (x, y)
                if pair not in tc:
                    nxt.add(pair)
        tc |= nxt
        delta = nxt
    return tc


def eval_sg(facts_dir: Path) -> Set[Tuple[int, int]]:
    edges = [(a, b) for a, b in read_facts(facts_dir / "edge.facts")]
    succ: Dict[int, List[int]] = {}
    for a, b in edges:
        succ.setdefault(a, []).append(b)
    sg: Set[Tuple[int, int]] = set()
    for ch in succ.values():
        for x in ch:
            for y in ch:
                if x != y:
                    sg.add((x, y))
    delta: Set[Tuple[int, int]] = set(sg)
    while delta:
        nxt: Set[Tuple[int, int]] = set()
        for a, b in delta:
            sa = succ.get(a)
            sb = succ.get(b)
            if not sa or not sb:
                continue
            for x in sa:
                for y in sb:
                    pair = (x, y)
                    if pair not in sg:
                        nxt.add(pair)
        sg |= nxt
        delta = nxt
    return sg


def eval_pointsto(facts_dir: Path) -> Set[Tuple[int, int]]:
    alloc = [(v, h) for v, h in read_facts(facts_dir / "assign_alloc.facts")]
    prim = [(s, d) for s, d in read_facts(facts_dir / "primitive_assign.facts")]
    loads = [(b, d, f) for b, d, f in read_facts(facts_dir / "load.facts")]
    stores = [(s, b, f) for s, b, f in read_facts(facts_dir / "store.facts")]

    # Indexes on EDBs
    # store(V1, IV2, F) indexed by IV2 -> list of (V1, F)
    store_by_base: Dict[int, List[Tuple[int, int]]] = {}
    for v1, iv2, f in stores:
        store_by_base.setdefault(iv2, []).append((v1, f))
    # load(IV1, V2, F) indexed by (IV1, F) -> list of V2
    load_by_base_field: Dict[Tuple[int, int], List[int]] = {}
    for iv1, v2, f in loads:
        load_by_base_field.setdefault((iv1, f), []).append(v2)

    assign: Set[Tuple[int, int]] = set(prim)
    assign_by_src: Dict[int, List[int]] = {}
    for s, d in assign:
        assign_by_src.setdefault(s, []).append(d)

    vpt: Set[Tuple[int, int]] = set(alloc)
    vpt_by_var: Dict[int, List[int]] = {}
    vpt_by_heap: Dict[int, List[int]] = {}
    for v, h in vpt:
        vpt_by_var.setdefault(v, []).append(h)
        vpt_by_heap.setdefault(h, []).append(v)

    alias: Set[Tuple[int, int]] = set()

    delta_assign = set(assign)
    delta_vpt = set(vpt)
    delta_alias: Set[Tuple[int, int]] = set()

    while delta_assign or delta_vpt or delta_alias:
        new_alias: Set[Tuple[int, int]] = set()
        new_vpt: Set[Tuple[int, int]] = set()
        new_assign: Set[Tuple[int, int]] = set()

        # alias(V1, V2) :- var_points_to(V1, H), var_points_to(V2, H).
        for v1, h in delta_vpt:
            for v2 in vpt_by_heap.get(h, ()):
                if (v1, v2) not in alias:
                    new_alias.add((v1, v2))
                if (v2, v1) not in alias:
                    new_alias.add((v2, v1))

        # var_points_to(V1, H) :- assign(V2, V1), var_points_to(V2, H).
        for v2, v1 in delta_assign:
            for h in vpt_by_var.get(v2, ()):
                if (v1, h) not in vpt:
                    new_vpt.add((v1, h))
        for v2, h in delta_vpt:
            for v1 in assign_by_src.get(v2, ()):
                if (v1, h) not in vpt:
                    new_vpt.add((v1, h))

        # assign(V1, V2) :- store(V1, IV2, F), alias(IV2, IV1), load(IV1, V2, F).
        for iv2, iv1 in delta_alias:
            for v1, f in store_by_base.get(iv2, ()):
                for v2 in load_by_base_field.get((iv1, f), ()):
                    if (v1, v2) not in assign:
                        new_assign.add((v1, v2))

        for pair in new_alias:
            alias.add(pair)
        for v, h in new_vpt:
            vpt.add((v, h))
            vpt_by_var.setdefault(v, []).append(h)
            vpt_by_heap.setdefault(h, []).append(v)
        for s, d in new_assign:
            assign.add((s, d))
            assign_by_src.setdefault(s, []).append(d)

        delta_alias = new_alias
        delta_vpt = new_vpt
        delta_assign = new_assign

    return vpt


def eval_orbits(facts_dir: Path) -> Set[Tuple[int, int]]:
    base = [(a, b) for a, b in read_facts(facts_dir / "base_orbits.facts")]
    # Stratum 0: transitive closure of orbits
    out_map: Dict[int, List[int]] = {}
    in_map: Dict[int, List[int]] = {}
    orbits: Set[Tuple[int, int]] = set(base)
    for a, b in orbits:
        out_map.setdefault(a, []).append(b)
        in_map.setdefault(b, []).append(a)
    delta = set(orbits)
    while delta:
        nxt: Set[Tuple[int, int]] = set()
        for x, z in delta:
            for y in out_map.get(z, ()):
                if (x, y) not in orbits:
                    nxt.add((x, y))
        for z, y in delta:
            for x in in_map.get(z, ()):
                if (x, y) not in orbits:
                    nxt.add((x, y))
        for x, y in nxt:
            orbits.add((x, y))
            out_map.setdefault(x, []).append(y)
            in_map.setdefault(y, []).append(x)
        delta = nxt
    # Stratum 1: intermediate(X, Y) :- orbits(X, Z), orbits(Z, Y).
    intermediate: Set[Tuple[int, int]] = set()
    for x, z in orbits:
        for y in out_map.get(z, ()):
            intermediate.add((x, y))
    # Stratum 2: satellite(X, Y) :- orbits(X, Y), !intermediate(X, Y).
    return orbits - intermediate


def eval_family(facts_dir: Path) -> Set[Tuple[int, int]]:
    father = set(read_facts(facts_dir / "father.facts"))
    mother = set(read_facts(facts_dir / "mother.facts"))
    parent: Set[Tuple[int, int]] = {(a, b) for a, b in (father | mother)}

    children_of: Dict[int, List[int]] = {}
    parents_of: Dict[int, List[int]] = {}
    for p, c in parent:
        children_of.setdefault(p, []).append(c)
        parents_of.setdefault(c, []).append(p)

    # ancestor(X, Y) :- parent(X, Y). ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).
    ancestor: Set[Tuple[int, int]] = set(parent)
    delta: Set[Tuple[int, int]] = set(parent)
    while delta:
        nxt: Set[Tuple[int, int]] = set()
        for z, y in delta:
            for x in parents_of.get(z, ()):
                if (x, y) not in ancestor:
                    nxt.add((x, y))
        ancestor |= nxt
        delta = nxt

    # sibling(X, Y) :- parent(Z, X), parent(Z, Y), X != Y.
    sibling: Set[Tuple[int, int]] = set()
    for ch in children_of.values():
        for x in ch:
            for y in ch:
                if x != y:
                    sibling.add((x, y))

    # cousin(X, Y) :- ancestor(Z, X), ancestor(Z, Y), X != Y, !sibling(X, Y), !parent(X, Y).
    desc_of: Dict[int, List[int]] = {}
    for z, x in ancestor:
        desc_of.setdefault(z, []).append(x)
    cousin: Set[Tuple[int, int]] = set()
    for ds in desc_of.values():
        for x in ds:
            for y in ds:
                if x != y and (x, y) not in sibling and (x, y) not in parent:
                    cousin.add((x, y))
    return cousin


EVALUATORS = {
    "tc": eval_tc,
    "sg": eval_sg,
    "pointsto": eval_pointsto,
    "orbits": eval_orbits,
    "family": eval_family,
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("kind", choices=sorted(EVALUATORS))
    ap.add_argument("facts_dir", type=Path)
    ap.add_argument("--hash", action="store_true", help="Include 64-bit FNV-1a digest of sorted output tuples")
    ap.add_argument("--instance", default=None)
    args = ap.parse_args()

    instance = args.instance or os.path.basename(str(args.facts_dir))
    try:
        t0 = time.perf_counter()
        result = EVALUATORS[args.kind](args.facts_dir)
        t1 = time.perf_counter()
        answer = f"tuples={len(result)}"
        if args.hash:
            answer += f",hash={hash_tuples(result)}"
        print(
            json.dumps(
                {
                    "tool": "py-seminaive",
                    "instance": instance,
                    "answer": answer,
                    "seconds": round(t1 - t0, 9),
                    "peak_rss_kb": peak_rss_kb(),
                }
            )
        )
        return 0
    except Exception as err:
        print(
            json.dumps(
                {
                    "tool": "py-seminaive",
                    "instance": instance,
                    "answer": f"ERROR: {err}",
                    "seconds": 0.0,
                    "peak_rss_kb": peak_rss_kb(),
                }
            )
        )
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

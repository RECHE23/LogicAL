#!/usr/bin/env python3
"""Checks that two sat_runner builds take the same search on every compete SAT instance (main suite and held-out).

usage: tools/sat_same_search.py REFERENCE_RUNNER CANDIDATE_RUNNER [--data benchmarks/compete/data] [--timeout 60]
Exits 1 and lists the instances whose conflicts, decisions or answer differ.
"""
import argparse
import json
import subprocess
import sys

ap = argparse.ArgumentParser()
ap.add_argument("reference")
ap.add_argument("candidate")
ap.add_argument("--data", default="benchmarks/compete/data")
ap.add_argument("--timeout", type=float, default=60.0)
args = ap.parse_args()
items = []
for name in ("manifest.json", "manifest_holdout.json"):
    with open(f"{args.data}/sat/{name}", encoding="utf-8") as f:
        items += json.load(f)
differ = []
for it in items:
    rows = []
    for runner in (args.reference, args.candidate):
        try:
            done = subprocess.run([runner, f"{args.data}/{it['path']}"], capture_output=True, text=True,
                                  timeout=args.timeout, check=False)
            d = json.loads(done.stdout.strip().splitlines()[-1])
            rows.append((d["answer"], d.get("conflicts"), d.get("decisions")))
        except subprocess.TimeoutExpired:
            rows.append(("TIMEOUT", None, None))
    if rows[0] != rows[1]:
        differ.append((it["id"], rows[0], rows[1]))
print(f"{len(items) - len(differ)}/{len(items)} instances take the same search")
for row in differ:
    print("DIFFER", *row)
sys.exit(1 if differ else 0)

#!/usr/bin/env python3
"""Measure maxsat_runner and RC2 on generated WCNF files with one timeout per tool."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

from pysat.examples.rc2 import RC2Stratified
from pysat.formula import WCNF


def run_rc2(path):
    formula = WCNF(from_file=str(path))
    with RC2Stratified(formula, blo="div", exhaust=True, minz=True) as solver:
        model = solver.compute()
        return {"status": "OPTIMAL" if model is not None else "UNSAT",
                "cost": solver.cost if model is not None else None}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runner")
    parser.add_argument("--instances")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--rc2-one")
    args = parser.parse_args()
    if args.rc2_one:
        print(json.dumps(run_rc2(Path(args.rc2_one))))
        return
    if not args.instances or not args.runner:
        parser.error("--instances and --runner are required")
    print("instance,logical_status,logical_cost,logical_seconds,rc2_status,rc2_cost,rc2_seconds")
    for path in sorted(Path(args.instances).glob("*.wcnf")):
        logical = subprocess.run([args.runner, str(path), "-t", str(args.timeout * 1000)],
                                 capture_output=True, text=True, timeout=args.timeout + 3, check=False)
        try:
            data = json.loads(logical.stdout)
            logical_status, logical_cost, logical_seconds = data["answer"], data.get("cost"), data["seconds"]
        except (json.JSONDecodeError, KeyError):
            logical_status, logical_cost, logical_seconds = "ERROR", None, 0.0
        start = time.perf_counter()
        try:
            rc2 = subprocess.run([sys.executable, __file__, "--rc2-one", str(path)],
                                 capture_output=True, text=True, timeout=args.timeout, check=False)
            rc2_data = json.loads(rc2.stdout)
            rc2_status, rc2_cost = rc2_data["status"], rc2_data["cost"]
        except (subprocess.TimeoutExpired, json.JSONDecodeError, KeyError):
            rc2_status, rc2_cost = "TIMEOUT", None
        rc2_seconds = time.perf_counter() - start
        fields = [path.stem, logical_status, logical_cost, f"{logical_seconds:.6f}",
                  rc2_status, rc2_cost, f"{rc2_seconds:.6f}"]
        print(",".join("" if field is None else str(field) for field in fields), flush=True)


if __name__ == "__main__":
    main()

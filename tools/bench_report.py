"""Summarise a C++ benchmark run: one line per case, its median, interquartile range and minimum per operation.

    python tools/bench_report.py build/bench/benchmarks/bench_sat.json [...]

A run is sciforge.bench's JSON (<sciforge/bench.hpp>'s emit_run); every statistic is derived here from the raw
samples, by sciforge.bench (SciForge's python/ on PYTHONPATH, as `make bench` sets it). A file that is not such a run
is printed as it is, so that a benchmark's own report is never lost.
"""
import argparse
import json
import sys

try:
    from sciforge.bench import fmt, load_run, median_iqr
except ImportError:  # pragma: no cover - SciForge's python/ is not on the path
    print("bench_report: sciforge.bench not importable (put SciForge's python/ on PYTHONPATH)", file=sys.stderr)
    sys.exit(2)


def report(path):
    try:
        run = load_run(path)
    except (json.JSONDecodeError, KeyError, TypeError, ValueError):
        with open(path, encoding="utf-8", errors="replace") as f:
            sys.stdout.write(f.read())
        return
    if run.meta:
        print("  " + ", ".join(f"{key}={value}" for key, value in sorted(run.meta.items())))
    width = max((len(case.name) for case in run.cases), default=0)
    for case in run.cases:
        if not case.samples:
            print(f"  {case.name:<{width}}  (no samples)")
            continue
        median, _, _, iqr, minimum = median_iqr(case.samples)
        if case.unit == "s":
            numbers = f"{fmt(median, 9)}  ±{fmt(iqr / 2, 9)}  min {fmt(minimum, 9)}"
        else:
            numbers = f"{median:.6g} {case.unit}  ±{iqr / 2:.3g}  min {minimum:.6g}"
        extra = ", ".join(f"{key}={value}" for key, value in sorted(case.extra.items()))
        print(f"  {case.name:<{width}}  {numbers}" + (f"  ({extra})" if extra else ""))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("runs", nargs="+", help="benchmark runs (JSON)")
    for path in parser.parse_args().runs:
        report(path)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Generate 20 weighted and 20 unweighted moderate random partial MaxSAT instances."""
import argparse
from pathlib import Path
import random


def clause(rng, n, width):
    return [v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), width)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output")
    parser.add_argument("--seed", type=int, default=20261210)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    out = Path(args.output)
    out.mkdir(parents=True, exist_ok=True)
    for weighted in (False, True):
        for index in range(20):
            n = rng.randint(200, 400)
            path = out / f"{'weighted' if weighted else 'unweighted'}-{index + 1:02d}.wcnf"
            lines = [f"c seed={args.seed} instance={path.stem}", f"c variables={n}"]
            for _ in range(3 * n):
                lines.append("h " + " ".join(map(str, clause(rng, n, 3))) + " 0")
            for variable in rng.sample(range(1, n + 1), max(1, n // 2)):
                sign = 1 if rng.random() < 0.5 else -1
                weight = rng.randint(1, 100) if weighted else 1
                lines.append(f"{weight} {sign * variable} 0")
            for _ in range(max(1, n // 8)):
                weight = rng.randint(1, 100) if weighted else 1
                lines.append(f"{weight} " + " ".join(map(str, clause(rng, n, rng.randint(2, 4)))) + " 0")
            path.write_text("\n".join(lines) + "\n", encoding="ascii")


if __name__ == "__main__":
    main()

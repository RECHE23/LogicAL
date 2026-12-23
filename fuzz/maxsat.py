"""Differential fuzzing of weighted partial MaxSAT against PySAT's RC2.

The driver receives current-format WCNF problems with randomly enabled RC2 refinements. Status, optimum cost, every
hard clause and the reported model's exact cost are checked.
"""
import argparse
import random
import subprocess
import sys
from oracles import missing
import time

try:
    from pysat.examples.rc2 import RC2
    from pysat.formula import WCNF
except ImportError as error:  # pragma: no cover - the oracle is optional
    missing(f"fuzz/maxsat.py: skipped, oracle unavailable ({error})")

BATCH = 32


def random_clause(rng, n):
    size = rng.randint(1, min(5, n))
    return [v if rng.random() < 0.5 else -v for v in rng.sample(range(1, n + 1), size)]


def random_problem(rng):
    n = rng.randint(0, 9)
    hard = []
    soft = []
    if n:
        for _ in range(rng.randint(0, 4 * n)):
            hard.append(random_clause(rng, n))
        if rng.random() < 0.12:
            hard += [ [1], [-1] ]
        equal = rng.random() < 0.5
        common = rng.choice([1, 2, 3, 5, 11])
        for _ in range(rng.randint(0, 5 * n)):
            weight = common if equal else rng.choice([1, 2, 3, 4, 7, 13, 31])
            soft.append((weight, [rng.choice([1, -1]) * rng.randint(1, n)]
                         if rng.random() < 0.4 else random_clause(rng, n)))
    options = (rng.randrange(2), rng.randrange(2), rng.randrange(2), rng.choice([0, 1_000, 10_000_000]),
               rng.choice([0, 1, 5]), rng.randrange(2), rng.choice([1, 10, 100, 1000]))
    return n, hard, soft, options


def encode(problem):
    n, hard, soft, options = problem
    lines = ["o " + " ".join(map(str, options)), "c variables " + str(n)]
    lines += ["h " + " ".join(map(str, clause)) + " 0" for clause in hard]
    lines += [f"{weight} " + " ".join(map(str, clause)) + " 0" for weight, clause in soft]
    lines.append("e")
    return "\n".join(lines) + "\n"


def run_driver(driver, problems):
    result = subprocess.run([driver], input="".join(map(encode, problems)), capture_output=True, text=True,
                            check=False)
    if result.returncode:
        raise RuntimeError(f"driver exited {result.returncode}: {result.stderr[:500]}")
    answers = []
    current = []
    for line in result.stdout.splitlines():
        if line == "e":
            answers.append(current)
            current = []
        else:
            current.append(line)
    if len(answers) != len(problems):
        raise RuntimeError(f"driver answered {len(answers)} problems for {len(problems)}")
    return answers


def satisfies(model, clause):
    values = set(model)
    return any(literal in values for literal in clause)


def check(problem, answer):
    n, hard, soft, _ = problem
    errors = [line for line in answer if line.startswith("x ")]
    if errors:
        return f"driver refused: {errors[0]}"
    formula = WCNF()
    formula.nv = n
    for clause in hard:
        formula.append(clause)
    for weight, clause in soft:
        formula.append(clause, weight=weight)
    with RC2(formula) as oracle:
        oracle_model = oracle.compute()
    expected = None if oracle_model is None else oracle.cost
    status = answer[0].split(maxsplit=1)[1]
    if expected is None:
        return None if status == "UNSAT" else f"{status}, RC2 says UNSAT"
    if status == "UNSAT":
        return "UNSAT, RC2 finds a model"
    if status not in ("OPTIMAL", "SAT"):
        return f"{status}, expected optimum {expected}"
    costs = [line for line in answer if line.startswith("o ")]
    models = [line for line in answer if line.startswith("v")]
    if len(costs) != 1 or len(models) != 1:
        return "missing cost or model"
    cost = int(costs[0][2:])
    model = [int(word) for word in models[0].split()[1:-1]]
    if len(model) != n or sorted(map(abs, model)) != list(range(1, n + 1)):
        return f"model has {len(model)} literals for {n} variables: {model}"
    if not all(satisfies(model, clause) for clause in hard):
        return f"model violates a hard clause: {model}"
    actual = sum(weight for weight, clause in soft if not satisfies(model, clause))
    if actual != cost:
        return f"reported cost {cost}, model cost {actual}"
    return None if cost == expected else f"cost {cost}, RC2 optimum {expected}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", required=True)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=1000)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    done = 0
    start = time.time()
    while done < args.iterations:
        problems = [random_problem(rng) for _ in range(min(BATCH, args.iterations - done))]
        answers = run_driver(args.driver, problems)
        for offset, (problem, answer) in enumerate(zip(problems, answers)):
            message = check(problem, answer)
            if message is not None:
                print(f"fuzz/maxsat.py: DISAGREEMENT, seed {args.seed}, case {done + offset}: {message}")
                print(encode(problem), end="")
                print("\n".join(answer))
                return 1
        done += len(problems)
    print(f"fuzz/maxsat.py: seed {args.seed}, {done} cases agree in {time.time() - start:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Differential fuzzing for logical::sat::pb_driver."""

from __future__ import annotations

import argparse
import random
import subprocess
import sys
from oracles import missing, required
from dataclasses import dataclass
from typing import Dict, List, Optional, Sequence, Tuple


LiteralName = str
Term = Tuple[int, Tuple[LiteralName, ...]]
Constraint = Tuple[List[Term], str, int]


@dataclass(frozen=True)
class DriverSetting:
    name: str
    args: Tuple[str, ...]


SETTINGS: Tuple[DriverSetting, ...] = (
    DriverSetting("native", ()),
    DriverSetting("encoded", ("--encode",)),
    DriverSetting("adder-weighted", ("--encode", "--bdd-node-limit", "0")),
    DriverSetting("adder-both", ("--encode", "--bdd-node-limit", "0", "--totalizer-limit", "0")),
)
# Run on small cases with an objective: the optimum is checked against brute force (with coefficients beyond 64
# bits, only the model and its exact value).
OPT_SETTINGS: Tuple[DriverSetting, ...] = (
    DriverSetting("min-native", ("--minimise",)),
    DriverSetting("min-encoded", ("--encode", "--minimise")),
)


def parse_literal_name(name: LiteralName) -> Tuple[int, bool]:
    negated = name.startswith("~")
    core = name[1:] if negated else name
    if not core.startswith("x"):
        raise ValueError(f"invalid literal name: {name}")
    return int(core[1:]) - 1, negated


def eval_term(assignment: Sequence[bool], term: Term) -> int:
    coefficient, lits = term
    holds = True
    for lit_name in lits:
        variable, negated = parse_literal_name(lit_name)
        value = assignment[variable]
        holds = holds and ((not value) if negated else value)
    return coefficient if holds else 0


def eval_constraint(assignment: Sequence[bool], constraint: Constraint) -> bool:
    terms, relation, bound = constraint
    total = sum(eval_term(assignment, term) for term in terms)
    if relation == ">=":
        return total >= bound
    if relation == "<=":
        return total <= bound
    return total == bound


def eval_formula(assignment: Sequence[bool], constraints: Sequence[Constraint]) -> bool:
    return all(eval_constraint(assignment, c) for c in constraints)


def render_formula(num_vars: int, constraints: Sequence[Constraint], objective: Optional[List[Term]],
                   maximise: bool) -> str:
    lines = [f"* #variable= {num_vars} #constraint= {len(constraints)}"]
    for terms, relation, bound in constraints:
        pieces: List[str] = []
        for coefficient, lits in terms:
            sign = "+" if coefficient >= 0 else ""
            pieces.append(f"{sign}{coefficient} {' '.join(lits)}")
        lines.append(" ".join(pieces) + f" {relation} {bound} ;")
    if objective is not None:
        head = "max:" if maximise else "min:"
        parts: List[str] = [head]
        for coefficient, lits in objective:
            sign = "+" if coefficient >= 0 else ""
            parts.append(f"{sign}{coefficient} {' '.join(lits)}")
        lines.append(" ".join(parts) + " ;")
    return "\n".join(lines) + "\n"


def random_term(rng: random.Random, num_vars: int, large_coeffs: bool, allow_products: bool) -> Term:
    max_coeff = (1 << 40) if large_coeffs else 400
    coefficient = rng.randint(1, max_coeff)
    if rng.random() < 0.5:
        coefficient = -coefficient
    if allow_products and num_vars >= 2 and rng.random() < 0.2:
        width = rng.randint(2, min(4, num_vars))
        chosen = rng.sample(range(num_vars), width)
        lits = []
        for var in chosen:
            neg = "~" if rng.random() < 0.4 else ""
            lits.append(f"{neg}x{var + 1}")
        return coefficient, tuple(lits)
    var = rng.randrange(num_vars)
    neg = "~" if rng.random() < 0.4 else ""
    return coefficient, (f"{neg}x{var + 1}",)


Case = Tuple[str, int, List[Constraint], Optional[List[Term]], bool]


def generate_case(rng: random.Random, iteration: int) -> Case:
    small = (iteration % 5) != 0
    if small:
        num_vars = rng.randint(1, 14)
    else:
        num_vars = rng.randint(30, 60)
    constraints: List[Constraint] = []
    count = rng.randint(1, 9 if small else 24)
    for _ in range(count):
        relation = rng.choice([">=", "<=", "="])
        term_count = rng.randint(1, min(8, num_vars) if small else min(20, num_vars))
        large_coeffs = not small
        terms = [random_term(rng, num_vars, large_coeffs, allow_products=small) for _ in range(term_count)]
        if small:
            bound = rng.randint(-1200, 1200)
        else:
            bound = rng.randint(-(1 << 41), (1 << 41))
        constraints.append((terms, relation, bound))
    objective = None
    if rng.random() < 0.35:
        objective = [random_term(rng, num_vars, large_coeffs=not small, allow_products=small)
                     for _ in range(rng.randint(0, 6))]
    if objective and small and rng.random() < 0.25:
        # Coefficients beyond 64 bits: the solver minimises a scaled objective and reports exact values.
        shift = rng.randint(56, 84)
        objective = [((coefficient << shift) + rng.randint(-1000, 1000), lits) for coefficient, lits in objective]
    maximise = rng.random() < 0.5
    text = render_formula(num_vars, constraints, objective, maximise)
    return text, num_vars, constraints, objective, maximise


def stored_cost(assignment: Sequence[bool], objective: Sequence[Term], maximise: bool) -> int:
    """The objective as the solver minimises it: a max: objective is negated."""
    value = sum(eval_term(assignment, term) for term in objective)
    return -value if maximise else value


def brute_optimum(num_vars: int, constraints: Sequence[Constraint], objective: Sequence[Term],
                  maximise: bool) -> Optional[int]:
    best: Optional[int] = None
    for bits in range(1 << num_vars):
        assignment = [((bits >> i) & 1) != 0 for i in range(num_vars)]
        if eval_formula(assignment, constraints):
            cost = stored_cost(assignment, objective, maximise)
            best = cost if best is None or cost < best else best
    return best


def brute_oracle(num_vars: int, constraints: Sequence[Constraint]) -> Tuple[bool, Optional[List[bool]]]:
    for bits in range(1 << num_vars):
        assignment = [((bits >> i) & 1) != 0 for i in range(num_vars)]
        if eval_formula(assignment, constraints):
            return True, assignment
    return False, None


def pysat_oracle(num_vars: int, constraints: Sequence[Constraint]) -> Optional[Tuple[bool, Optional[List[bool]]]]:
    try:
        from pysat.pb import EncType, PBEnc  # type: ignore
        from pysat.solvers import Solver  # type: ignore
    except Exception:
        return None

    clauses: List[List[int]] = []
    for terms, relation, bound in constraints:
        weights: List[int] = []
        literals: List[int] = []
        for coefficient, lits in terms:
            if len(lits) != 1:
                # Product terms are handled by local brute-force only.
                return None
            variable, negated = parse_literal_name(lits[0])
            if coefficient == 0:
                continue
            if coefficient > 0:
                literals.append(-(variable + 1) if negated else (variable + 1))
                weights.append(coefficient)
            else:
                literals.append((variable + 1) if negated else -(variable + 1))
                weights.append(-coefficient)
                bound -= coefficient
        if relation == "<=":
            relation = ">="
            literals = [-lit for lit in literals]
            bound = sum(weights) - bound
        # The adder encoding grows with the logarithm of the weights, which reach 2^40 here; the others take seconds.
        # pysat refuses a negative bound: settle the trivial constraints here (at least 0 always holds; more than
        # the sum of the weights, or an equality outside [0, sum], never does).
        total = sum(weights)
        if bound > total or (relation == "=" and bound < 0):
            clauses.append([])
            continue
        if relation != "=" and bound <= 0:
            continue
        if relation == "=":
            ge = PBEnc.atleast(lits=literals, weights=weights, bound=bound, top_id=num_vars, encoding=EncType.adder)
            le = PBEnc.atmost(lits=literals, weights=weights, bound=bound, top_id=ge.nv, encoding=EncType.adder)
            clauses.extend(ge.clauses)
            clauses.extend(le.clauses)
            num_vars = le.nv
        else:
            ge = PBEnc.atleast(lits=literals, weights=weights, bound=bound, top_id=num_vars, encoding=EncType.adder)
            clauses.extend(ge.clauses)
            num_vars = ge.nv

    if [] in clauses:
        return False, None
    with Solver() as solver:
        for clause in clauses:
            solver.add_clause(clause)
        sat_answer = solver.solve()
        if not sat_answer:
            return False, None
        model = solver.get_model()
        assignment = [False] * max(1, num_vars)
        for lit in model:
            variable = abs(lit) - 1
            if variable < len(assignment):
                assignment[variable] = lit > 0
        return True, assignment


def parse_driver_output(output: str) -> Tuple[bool, Optional[List[bool]]]:
    lines = [line.strip() for line in output.splitlines() if line.strip()]
    if not lines:
        raise RuntimeError("empty driver output")
    if lines[0] == "s UNSATISFIABLE":
        return False, None
    if lines[0] not in ("s SATISFIABLE", "s OPTIMUM FOUND"):
        raise RuntimeError(f"unexpected status line: {lines[0]}")
    model_lines = [line for line in lines[1:] if line.startswith("v ")]
    if not model_lines:
        raise RuntimeError("missing model line")
    model: Dict[int, bool] = {}
    tokens = model_lines[0].split()
    for token in tokens[1:]:
        value = int(token)
        if value == 0:
            break
        model[abs(value) - 1] = value > 0
    if not model:
        raise RuntimeError("empty model")
    ordered = [model[k] for k in sorted(model)]
    return True, ordered


def check_model(model: Sequence[bool], num_vars: int, constraints: Sequence[Constraint]) -> bool:
    if len(model) < num_vars:
        return False
    return eval_formula(model[:num_vars], constraints)


def check_optimum(proc: subprocess.CompletedProcess[str], num_vars: int, constraints: Sequence[Constraint],
                  objective: Sequence[Term], maximise: bool, optimum: Optional[int]) -> Optional[str]:
    """Checks a --minimise run: its status, its model and its `o` value against the brute-force optimum."""
    if proc.returncode != 0:
        return "driver failure"
    lines = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    if optimum is None:
        return None if lines and lines[0] == "s UNSATISFIABLE" else "missed unsatisfiability"
    # A coefficient beyond 64 bits scales the searched objective: a model with its exact value, never an optimum.
    wide = any(not -(1 << 63) < coefficient < (1 << 63) for coefficient, _ in objective)
    if not lines or lines[0] != ("s SATISFIABLE" if wide else "s OPTIMUM FOUND"):
        return "missing optimum"
    try:
        _, model = parse_driver_output(proc.stdout)
    except RuntimeError:
        return "parse failure"
    assert model is not None
    values = [int(line.split()[1]) for line in lines if line.startswith("o ")]
    if not check_model(model, num_vars, constraints):
        return "invalid model"
    cost = stored_cost(model[:num_vars], objective, maximise)
    if values != [cost] or (not wide and cost != optimum):
        return "wrong optimum"
    return None


def run_driver(driver: str, setting: DriverSetting, text: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [driver, *setting.args],
        input=text,
        text=True,
        capture_output=True,
        timeout=30,
        check=False,
    )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--driver", required=True)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--iterations", type=int, default=30000)
    args = parser.parse_args()

    try:
        from pysat.pb import PBEnc  # type: ignore  # noqa: F401
        from pysat.solvers import Solver  # type: ignore  # noqa: F401
        pysat_available = True
    except Exception:  # noqa: BLE001
        pysat_available = False
    if not pysat_available and required():
        missing("PB fuzz: pysat unavailable")
    if not pysat_available:
        print("PB fuzz: pysat unavailable; large-case oracle falls back to skipped")

    counts = {setting.name: 0 for setting in SETTINGS}
    for iteration in range(args.iterations):
        rng = random.Random((args.seed * 1000003) + iteration)
        text, num_vars, constraints, objective, maximise = generate_case(rng, iteration)
        small_case = num_vars <= 14
        oracle = brute_oracle(num_vars, constraints) if small_case else pysat_oracle(num_vars, constraints)
        if oracle is None:
            continue
        oracle_sat, oracle_model = oracle
        for setting in SETTINGS:
            counts[setting.name] += 1
            try:
                proc = run_driver(args.driver, setting, text)
            except subprocess.TimeoutExpired:
                print(f"PB fuzz timeout seed={args.seed} iteration={iteration} setting={setting.name}")
                print(text)
                sys.exit(1)
            if proc.returncode != 0:
                print(f"PB fuzz driver failure seed={args.seed} iteration={iteration} setting={setting.name}")
                print(text)
                print(proc.stderr)
                sys.exit(1)
            try:
                sat_answer, model = parse_driver_output(proc.stdout)
            except Exception as error:  # noqa: BLE001
                print(f"PB fuzz parse failure seed={args.seed} iteration={iteration} setting={setting.name}")
                print(text)
                print(proc.stdout)
                print(error)
                sys.exit(1)
            if sat_answer != oracle_sat:
                print(f"PB fuzz disagreement seed={args.seed} iteration={iteration} setting={setting.name}")
                print(text)
                print("oracle:", oracle_sat)
                print("driver:", sat_answer)
                sys.exit(1)
            if sat_answer:
                assert model is not None
                if not check_model(model, num_vars, constraints):
                    print(f"PB fuzz invalid model seed={args.seed} iteration={iteration} setting={setting.name}")
                    print(text)
                    print(proc.stdout)
                    sys.exit(1)
                if oracle_model is not None and not check_model(oracle_model, num_vars, constraints):
                    print(f"PB fuzz internal oracle error seed={args.seed} iteration={iteration}")
                    print(text)
                    sys.exit(1)
        if objective is not None and small_case:
            optimum = brute_optimum(num_vars, constraints, objective, maximise)
            for setting in OPT_SETTINGS:
                counts[setting.name] = counts.get(setting.name, 0) + 1
                proc = run_driver(args.driver, setting, text)
                failure = check_optimum(proc, num_vars, constraints, objective, maximise, optimum)
                if failure:
                    print(f"PB fuzz optimisation {failure} seed={args.seed} iteration={iteration} setting={setting.name}")
                    print(text)
                    print(proc.stdout, proc.stderr)
                    print("oracle optimum:", optimum)
                    sys.exit(1)

    print(
        "PB fuzz:"
        + "".join(f" {name}={counts[name]}" for name in sorted(counts))
        + f" (seed {args.seed}, iterations {args.iterations})"
    )


if __name__ == "__main__":
    main()

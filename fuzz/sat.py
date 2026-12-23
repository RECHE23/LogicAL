"""Comparative fuzzing of logical::sat's CDCL solver against PySAT (CaDiCaL 1.5.3 and MiniSat 2.2) and, for formulas
of at most 16 variables, against brute force.

Each case draws a formula from a family — uniform random 3-SAT at the threshold ratio 4.26 (5 to 150 variables),
random mixed-length k-SAT, pigeonhole, parity (XOR) chains, random miters of AND/XOR/ITE circuits, graph colouring,
and adversarial small formulas full of units, duplicates, tautologies and empty clauses — then a mode:

- plain: one solve; the answer must agree with the oracle, a model must satisfy every clause;
- assumptions: several solves of one solver under random assumptions; a model must also satisfy the assumptions, a
  core must be a subset of them that the oracle finds unsatisfiable with the clauses;
- incremental: solves interleaved with clause additions, the oracle following the same sequence;
- proof: one solve recording a DRAT proof; an UNSAT answer's proof is replayed by an independent RUP checker;
- budget: a conflict budget; UNKNOWN is accepted, any other answer is checked as above;
- any mode may switch on the opt-in simplification (`preprocess`, `inprocess`, or both) in half the cases, and
  exercises focused/stable `modes`, focused-mode `vmtf`, focused random sequences `randec`, and learnt-clause
  `tiers`, each on or off half the time;
- encoding: cardinality encodings written into an empty sink (the solver, or a `cnf` added afterwards), solved under
  full assignments of their variables and without assumptions, against the counts computed directly.

The driver (fuzz/sat_driver.cpp, built beforehand) reads the problems on standard input. A disagreement prints the
seed, the case number and a shrunk instance (clauses removed while the disagreement persists), then the campaign
exits non-zero. Without PySAT it skips with a message and exits 0.

    python3 fuzz/sat.py --driver build/sat_driver --seed 1 --iterations 5000
"""
import argparse
import itertools
import random
import subprocess
import sys
from oracles import missing
import time

try:
    import numpy as np
    from pysat.solvers import Cadical153, Minisat22
except ImportError as error:  # pragma: no cover - the oracle is optional
    missing(f"fuzz/sat.py: skipped, oracle unavailable ({error})")

BATCH = 64
COUNTS = {"sat": 0, "unsat": 0, "unknown": 0, "cores": 0, "proofs": 0, "brute": 0}


# ----------------------------------------------------------------------------------------------------------------
# Formula families. A formula is (variables, [clause]), a clause a list of nonzero DIMACS integers.
# ----------------------------------------------------------------------------------------------------------------

def random_k(rng, n, m, k):
    clauses = []
    for _ in range(m):
        vs = rng.sample(range(1, n + 1), min(k, n))
        clauses.append([v if rng.random() < 0.5 else -v for v in vs])
    return n, clauses


def random_3sat(rng):
    n = rng.choice([rng.randint(5, 30), rng.randint(30, 80), rng.randint(80, 150)])
    ratio = rng.choice([4.26, 4.26, 4.26, rng.uniform(3.0, 5.5)])
    return random_k(rng, n, max(1, round(ratio * n)), 3)


def mixed_ksat(rng):
    n = rng.randint(3, 60)
    clauses = []
    for _ in range(rng.randint(1, 6 * n)):
        k = rng.choice([1, 2, 2, 3, 3, 3, 4, 5, 7])
        k = min(k, n)
        if rng.random() < 0.02:
            k = 0  # an empty clause now and then: the formula is UNSAT
        vs = rng.sample(range(1, n + 1), k)
        clauses.append([v if rng.random() < 0.5 else -v for v in vs])
    return n, clauses


def pigeonhole(rng):
    holes = rng.randint(1, 6)
    pigeons = holes + rng.choice([1, 1, 0, -1])
    pigeons = max(pigeons, 1)
    var = lambda p, h: p * holes + h + 1
    clauses = [[var(p, h) for h in range(holes)] for p in range(pigeons)]
    for h in range(holes):
        for p, q in itertools.combinations(range(pigeons), 2):
            clauses.append([-var(p, h), -var(q, h)])
    return pigeons * holes, clauses


def xor_clauses(xs, parity):
    """The direct encoding of x_1 xor ... xor x_k = parity: one clause forbidding each assignment of the wrong
    parity (the clause whose literals that assignment all falsifies)."""
    out = []
    for bits in itertools.product([0, 1], repeat=len(xs)):
        if sum(bits) % 2 != parity:
            out.append([-x if b else x for x, b in zip(xs, bits)])
    return out


def parity_chain(rng):
    """A chain of 3-variable XORs through auxiliary variables (Tseitin): sat or unsat depending on the parities."""
    n = rng.randint(2, 14)
    xs = list(range(1, n + 1))
    nxt = n + 1
    clauses = []
    acc = xs[0]
    for x in xs[1:]:
        t = nxt
        nxt += 1
        clauses += xor_clauses([acc, x, t], 0)  # t = acc xor x
        acc = t
    clauses.append([acc] if rng.random() < 0.5 else [-acc])
    if rng.random() < 0.5:
        # a second chain over a shuffled order with the opposite (or same) parity
        order = xs[:]
        rng.shuffle(order)
        acc2 = order[0]
        for x in order[1:]:
            t = nxt
            nxt += 1
            clauses += xor_clauses([acc2, x, t], 0)
            acc2 = t
        clauses.append([acc2] if rng.random() < 0.5 else [-acc2])
    return nxt - 1, clauses


def colouring(rng):
    vertices = rng.randint(3, 25)
    colours = rng.randint(2, 4)
    p = rng.uniform(0.1, 0.6)
    var = lambda v, c: v * colours + c + 1
    clauses = [[var(v, c) for c in range(colours)] for v in range(vertices)]
    for v in range(vertices):
        for c, d in itertools.combinations(range(colours), 2):
            clauses.append([-var(v, c), -var(v, d)])
    for u, v in itertools.combinations(range(vertices), 2):
        if rng.random() < p:
            for c in range(colours):
                clauses.append([-var(u, c), -var(v, c)])
    return vertices * colours, clauses


def adversarial(rng):
    n = rng.randint(1, 12)
    clauses = []
    for _ in range(rng.randint(0, 40)):
        k = rng.choice([0, 1, 1, 2, 2, 3, 4]) if rng.random() < 0.95 else 0
        c = [rng.choice([1, -1]) * rng.randint(1, n) for _ in range(k)]
        if c and rng.random() < 0.3:
            c.append(c[0])  # duplicate
        if c and rng.random() < 0.1:
            c.append(-c[0])  # tautology
        clauses.append(c)
    return n, clauses


def and_clauses(output, inputs):
    return [[output] + [-x for x in inputs]] + [[-output, x] for x in inputs]


def ite_clauses(output, c, t, e):
    return [
        [output, -c, -t],
        [-output, -c, t],
        [output, c, -e],
        [-output, c, e],
    ]


def random_signed_lit(rng, vars_):
    v = rng.choice(vars_)
    return v if rng.random() < 0.5 else -v


def random_miter(rng):
    base_inputs = rng.randint(2, 8)
    gates = rng.randint(2, 14)
    clauses = []
    next_var = 1
    inputs_a = list(range(next_var, next_var + base_inputs))
    next_var += base_inputs
    inputs_b = list(range(next_var, next_var + base_inputs))
    next_var += base_inputs
    for a, b in zip(inputs_a, inputs_b):
        clauses += [[-a, b], [a, -b]]

    def build_copy(input_vars):
        nonlocal next_var, clauses
        available = input_vars[:]
        produced = []
        for _ in range(gates):
            output = next_var
            next_var += 1
            kind = rng.choice(["and", "xor", "ite"])
            if kind == "and":
                arity = rng.choice([2, 2, 3])
                picks = [v if rng.random() < 0.5 else -v for v in rng.sample(available, min(arity, len(available)))]
                clauses += and_clauses(output, picks)
                descriptor = ("and", tuple(picks))
            elif kind == "xor":
                arity = rng.choice([2, 2, 3, 4])
                picks = rng.sample(available, min(arity, len(available)))
                clauses += xor_clauses([output] + picks, 0)
                descriptor = ("xor", tuple(picks))
            else:
                c = random_signed_lit(rng, available)
                t = random_signed_lit(rng, available)
                e = random_signed_lit(rng, available)
                clauses += ite_clauses(output, c, t, e)
                descriptor = ("ite", (c, t, e))
            available.append(output)
            produced.append((output, descriptor))
        return produced, available[-1]

    copy_a, out_a = build_copy(inputs_a)
    remap = {a: b for a, b in zip(inputs_a, inputs_b)}
    out_b = None
    mutated = rng.random() < 0.35
    mutate_index = rng.randrange(len(copy_a)) if mutated else -1
    built_b = {}

    def map_lit(lit):
        var = built_b[abs(lit)] if abs(lit) in built_b else remap[abs(lit)]
        return var if lit > 0 else -var

    for idx, (out_a_gate, descriptor) in enumerate(copy_a):
        out_b_gate = next_var
        next_var += 1
        built_b[out_a_gate] = out_b_gate
        vars_pool = sorted(set(list(remap.values()) + list(built_b.values())))
        kind = descriptor[0]
        if idx == mutate_index:
            kind = rng.choice(["and", "xor", "ite"])
            if kind == "and":
                arity = min(len(vars_pool), rng.choice([2, 3]))
                picks = rng.sample(vars_pool, arity)
                clauses += and_clauses(out_b_gate, picks)
            elif kind == "xor":
                arity = min(len(vars_pool), rng.choice([2, 3, 4]))
                picks = rng.sample(vars_pool, arity)
                clauses += xor_clauses([out_b_gate] + picks, 0)
            else:
                c = random_signed_lit(rng, vars_pool)
                t = random_signed_lit(rng, vars_pool)
                e = random_signed_lit(rng, vars_pool)
                clauses += ite_clauses(out_b_gate, c, t, e)
        elif kind == "and":
            clauses += and_clauses(out_b_gate, [map_lit(l) for l in descriptor[1]])
        elif kind == "xor":
            clauses += xor_clauses([out_b_gate] + [map_lit(l) for l in descriptor[1]], 0)
        else:
            c, t, e = [map_lit(l) for l in descriptor[1]]
            clauses += ite_clauses(out_b_gate, c, t, e)
        out_b = out_b_gate
    clauses += [[out_a, out_b], [-out_a, -out_b]]
    return next_var - 1, clauses


FAMILIES = [random_3sat, random_3sat, mixed_ksat, pigeonhole, parity_chain, random_miter, colouring, adversarial,
            adversarial]


# ----------------------------------------------------------------------------------------------------------------
# Oracles and checks.
# ----------------------------------------------------------------------------------------------------------------

def oracle_solve(clauses, assumptions=(), solver_class=Cadical153):
    if any(len(c) == 0 for c in clauses):
        return False
    with solver_class(bootstrap_with=clauses) as s:
        return s.solve(assumptions=list(assumptions))


def brute_force(n, clauses, assumptions=()):
    """Satisfiability by enumeration (n <= 16), vectorised over all 2^n assignments."""
    if any(len(c) == 0 for c in clauses):
        return False
    rows = np.arange(1 << n, dtype=np.uint32)
    bits = ((rows[:, None] >> np.arange(n, dtype=np.uint32)) & 1).astype(bool)
    ok = np.ones(1 << n, dtype=bool)
    for lit in assumptions:
        ok &= bits[:, abs(lit) - 1] == (lit > 0)
    for c in clauses:
        sat = np.zeros(1 << n, dtype=bool)
        for lit in c:
            sat |= bits[:, abs(lit) - 1] == (lit > 0)
        ok &= sat
        if not ok.any():
            return False
    return bool(ok.any())


def satisfies(model, clauses, assumptions=()):
    values = set(model)
    return all(any(l in values for l in c) for c in clauses) and all(a in values for a in assumptions)


def rup_check(n, clauses, steps):
    """Replays a DRAT proof made of RUP steps (forward check). Returns an error string or None."""
    db = [sorted(set(c)) for c in clauses]
    live = [True] * len(db)
    for deletion, lits in steps:
        key = sorted(set(lits))
        if deletion:
            for i in range(len(db) - 1, -1, -1):
                if live[i] and db[i] == key:
                    live[i] = False
                    break
            else:
                return f"deletion of a clause not held: {lits}"
            continue
        value = {}
        for l in key:
            value[-l] = True
            value[l] = False
        # A tautology (x and -x both in the lemma) holds trivially; the assignment above cannot represent it.
        if not any(-l in key for l in key):
            conflict = False
            changed = True
            while changed and not conflict:
                changed = False
                for i, c in enumerate(db):
                    if not live[i]:
                        continue
                    unassigned = None
                    count = 0
                    satisfied = False
                    for l in c:
                        v = value.get(l)
                        if v is True:
                            satisfied = True
                            break
                        if v is None:
                            count += 1
                            unassigned = l
                    if satisfied:
                        continue
                    if count == 0:
                        conflict = True
                        break
                    if count == 1:
                        value[unassigned] = True
                        value[-unassigned] = False
                        changed = True
            if not conflict:
                return f"lemma not RUP: {lits}"
        if not key:
            return None
        db.append(key)
        live.append(True)
    return "proof does not end with the empty clause"


# ----------------------------------------------------------------------------------------------------------------
# Cases: a formula, a mode and the commands sent to the driver.
# ----------------------------------------------------------------------------------------------------------------

ENCODINGS = ["amo-pairwise", "amo-sequential", "eo-pairwise", "eo-sequential", "at-most-k", "at-least-k", "exactly-k"]


def encoding_holds(kind, k, lits, true_literals):
    """Whether the cardinality constraint holds when exactly `true_literals` are true (literals count with
    multiplicity)."""
    count = sum(1 for l in lits if l in true_literals)
    if kind.startswith("amo"):
        return count <= 1
    if kind.startswith("eo"):
        return count == 1
    if kind == "at-most-k":
        return count <= k
    if kind == "at-least-k":
        return count >= k
    return count == k


def encoding_case(rng):
    """Cardinality encodings written into an empty sink (`p cnf 0 0`), straight into the solver or through a `cnf`,
    then solved under full assignments of the constrained variables and without assumptions."""
    m = rng.randint(1, 8)
    commands = []
    for e in range(rng.randint(1, 3)):
        size = rng.randint(0, 7)
        lits = [rng.choice([1, -1]) * rng.randint(1, m) for _ in range(size)]
        if e == 0:
            lits.append(rng.choice([1, -1]) * m)  # the first encoding creates every variable used later
        commands.append(("=", (rng.choice(ENCODINGS), rng.randint(0, size + 1), lits)))
    variables = sorted({abs(l) for _, (_, _, lits) in commands for l in lits})
    for _ in range(rng.randint(1, 4)):
        commands.append(("s", [v if rng.random() < 0.5 else -v for v in variables]))
    commands.append(("s", []))
    options = ["via-cnf"] if rng.random() < 0.5 else []
    return {"n": 0, "clauses": [], "mode": "encoding", "options": options, "commands": commands}


def encoding_case_valid(case):
    """Whether every variable the case uses is created by its first encoding: a later encoding or an assumption over
    a variable past those may meet an auxiliary of an earlier encoding, a misuse rather than a solver error (the
    shrinker may produce such cases; they never count as failing)."""
    encodings = [payload for tag, payload in case["commands"] if tag == "="]
    if not encodings:
        return False
    declared = max((abs(l) for l in encodings[0][2]), default=0)
    used = [abs(l) for _, _, lits in encodings for l in lits]
    used += [abs(l) for tag, lits in case["commands"] if tag == "s" for l in lits]
    return all(v <= declared for v in used)


def check_encoding(case, solves):
    if not encoding_case_valid(case):
        return None
    encodings = [payload for tag, payload in case["commands"] if tag == "="]
    variables = sorted({abs(l) for _, _, lits in encodings for l in lits})

    def all_hold(true_literals):
        return all(encoding_holds(kind, k, lits, true_literals) for kind, k, lits in encodings)

    assumption_sets = [lits for tag, lits in case["commands"] if tag == "s"]
    if len(solves) != len(assumption_sets):
        return f"{len(solves)} answers for {len(assumption_sets)} solves"
    for i, (answer, assumptions) in enumerate(zip(solves, assumption_sets)):
        if assumptions:
            truth = all_hold(set(assumptions))
        else:
            truth = any(all_hold({v if b else -v for v, b in zip(variables, bits)})
                        for bits in itertools.product([False, True], repeat=len(variables)))
        if (answer["status"] == "SATISFIABLE") != truth:
            return f"solve {i + 1}: {answer['status']}, expected {'SAT' if truth else 'UNSAT'}"
        if truth:
            model = set(answer["values"])
            if not all(a in model for a in assumptions):
                return f"solve {i + 1}: model violates an assumption"
            if not all_hold({l for l in model if abs(l) in variables}):
                return f"solve {i + 1}: model violates an encoded constraint"
            COUNTS["sat"] += 1
        else:
            COUNTS["unsat"] += 1
    return None


def make_case(rng):
    if rng.random() < 0.12:
        return encoding_case(rng)
    n, clauses = rng.choice(FAMILIES)(rng)
    mode = rng.choice(["plain", "plain", "assumptions", "incremental", "proof", "budget"])
    if mode == "proof" and n > 60:
        mode = "plain"
    case = {"n": n, "clauses": clauses, "mode": mode, "options": [], "commands": []}
    if rng.random() < 0.3:
        case["options"].append("luby")
    # The opt-in simplification, in half the cases: before the first solve, during search, or both.
    if rng.random() < 0.5:
        case["options"] += rng.choice([["preprocess"], ["inprocess"], ["preprocess", "inprocess"]])
    # Focused/stable modes (with short mode segments), focused-mode VMTF, focused random sequences, tiered learnt
    # clauses and stable-mode walk rephasing, each on or off.
    for option in ("modes", "vmtf", "randec", "tiers", "walk"):
        case["options"].append(option if rng.random() < 0.5 else f"no-{option}")
    case["options"].append("no-congruence" if rng.random() < 0.25 else "congruence")
    if mode == "proof":
        case["options"].append("proof")
        case["commands"].append(("s", []))
    elif mode == "budget":
        case["options"].append(f"budget {rng.choice([1, 2, 5, 20, 100])}")
        for _ in range(rng.randint(1, 3)):
            case["commands"].append(("s", []))
    elif mode == "assumptions":
        for _ in range(rng.randint(1, 5)):
            k = rng.randint(0, min(n, 8))
            case["commands"].append(("s", [rng.choice([1, -1]) * rng.randint(1, n) for _ in range(k)]))
    elif mode == "incremental":
        for _ in range(rng.randint(2, 6)):
            if rng.random() < 0.5:
                k = rng.randint(0, min(n, 4))
                case["commands"].append(("s", [rng.choice([1, -1]) * rng.randint(1, n) for _ in range(k)]))
            else:
                for _ in range(rng.randint(1, 3)):
                    k = rng.choice([1, 2, 3, 3])
                    case["commands"].append(("+", [rng.choice([1, -1]) * rng.randint(1, n) for _ in range(k)]))
        case["commands"].append(("s", []))
    else:
        case["commands"].append(("s", []))
    return case


def encode(case):
    lines = [f"o {o}" for o in case["options"]]
    lines.append(f"p cnf {case['n']} {len(case['clauses'])}")
    lines += [" ".join(map(str, c + [0])) for c in case["clauses"]]
    for tag, payload in case["commands"]:
        if tag == "=":
            kind, k, lits = payload
            lines.append(" ".join(["=", kind, str(k)] + [str(l) for l in lits] + ["0"]))
        else:
            lines.append(" ".join([tag] + [str(l) for l in payload] + ["0"]))
    lines.append("e")
    return "\n".join(lines) + "\n"


def run_driver(driver, cases):
    text = "".join(encode(c) for c in cases)
    out = subprocess.run([driver], input=text, capture_output=True, text=True, check=False)
    if out.returncode != 0:
        raise RuntimeError(f"driver exited {out.returncode}: {out.stderr[:500]}")
    answers, current = [], []
    for line in out.stdout.splitlines():
        if line == "e":
            answers.append(current)
            current = []
        else:
            current.append(line)
    if len(answers) != len(cases):
        raise RuntimeError(f"driver answered {len(answers)} problems for {len(cases)}")
    return answers


def parse_answer(lines):
    solves, proof, error = [], [], None
    for line in lines:
        if line.startswith("x "):
            error = line[2:]
        elif line.startswith("s "):
            solves.append({"status": line[2:], "values": []})
        elif line.startswith("v ") or line.startswith("k "):
            solves[-1]["values"] = [int(t) for t in line[2:].split()[:-1]]
        elif line.startswith("r"):
            tokens = line.split()[1:]
            deletion = bool(tokens) and tokens[0] == "d"
            if deletion:
                tokens = tokens[1:]
            proof.append((deletion, [int(t) for t in tokens[:-1]]))
    return solves, proof, error


def check(case, lines):
    """Returns None when the driver's answer is right, else a description of the disagreement."""
    solves, proof, error = parse_answer(lines)
    if error is not None:
        return f"driver error: {error}"
    if case["mode"] == "encoding":
        return check_encoding(case, solves)
    n = case["n"]
    clauses = [list(c) for c in case["clauses"]]
    expected_solves = sum(1 for tag, _ in case["commands"] if tag == "s")
    if len(solves) != expected_solves:
        return f"{len(solves)} answers for {expected_solves} solves"
    k = 0
    final_unsat_plain = False
    for tag, lits in case["commands"]:
        if tag == "+":
            clauses.append(list(lits))
            continue
        answer = solves[k]
        k += 1
        if n <= 16:
            COUNTS["brute"] += 1
            truth = brute_force(n, clauses, lits)
        else:
            truth = oracle_solve(clauses, lits, Minisat22 if lits else Cadical153)
        if answer["status"] == "UNKNOWN":
            if "budget" not in " ".join(case["options"]):
                return f"solve {k}: UNKNOWN without a budget"
            COUNTS["unknown"] += 1
            continue
        if answer["status"] == "SATISFIABLE":
            if not truth:
                return f"solve {k}: SAT, oracle UNSAT"
            if not satisfies(answer["values"], clauses, lits):
                return f"solve {k}: model violates a clause or an assumption"
            if len(answer["values"]) < n:
                return f"solve {k}: model of {len(answer['values'])} variables, expected {n}"
            COUNTS["sat"] += 1
            continue
        if truth:
            return f"solve {k}: UNSAT, oracle SAT"
        core = answer["values"]
        if not set(core) <= set(lits):
            return f"solve {k}: core {core} not within the assumptions {lits}"
        if oracle_solve(clauses, core, Minisat22):
            return f"solve {k}: core {core} is satisfiable with the clauses"
        COUNTS["unsat"] += 1
        COUNTS["cores"] += bool(core)
        final_unsat_plain = not core
    if "proof" in case["options"] and final_unsat_plain:
        problem = rup_check(n, case["clauses"], proof)
        if problem is not None:
            return f"proof rejected: {problem}"
        COUNTS["proofs"] += 1
    return None


def shrink(driver, case):
    """Removes clauses (then commands) one at a time while the disagreement persists."""
    current = case
    changed = True
    while changed:
        changed = False
        for key in ("clauses", "commands"):
            i = 0
            while i < len(current[key]):
                candidate = dict(current)
                candidate[key] = current[key][:i] + current[key][i + 1:]
                if key == "commands" and not any(t == "s" for t, _ in candidate["commands"]):
                    i += 1
                    continue
                try:
                    failing = check(candidate, run_driver(driver, [candidate])[0]) is not None
                except RuntimeError:
                    failing = True
                if failing:
                    current = candidate
                    changed = True
                else:
                    i += 1
    return current


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--seed", type=int, default=int(time.time()) % 100000)
    parser.add_argument("--iterations", type=int, default=2000)
    parser.add_argument("--driver", required=True, help="path to the built fuzz/sat_driver.cpp")
    args = parser.parse_args()
    rng = random.Random(args.seed)
    print(f"fuzz/sat.py: seed {args.seed}, {args.iterations} cases")
    done = 0
    modes = {}
    start = time.time()
    while done < args.iterations:
        cases = [make_case(rng) for _ in range(min(BATCH, args.iterations - done))]
        answers = run_driver(args.driver, cases)
        for i, (case, lines) in enumerate(zip(cases, answers)):
            problem = check(case, lines)
            if problem is not None:
                print(f"DISAGREEMENT (seed {args.seed}, case {done + i}): {problem}")
                small = shrink(args.driver, case)
                print(f"shrunk ({check(small, run_driver(args.driver, [small])[0])}):")
                print(encode(small), end="")
                return 1
            modes[case["mode"]] = modes.get(case["mode"], 0) + 1
        done += len(cases)
    summary = ", ".join(f"{m} {c}" for m, c in sorted(modes.items()))
    answers = ", ".join(f"{k} {v}" for k, v in COUNTS.items())
    print(f"fuzz/sat.py: {done} cases agree ({summary}; answers checked: {answers}) in {time.time() - start:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())

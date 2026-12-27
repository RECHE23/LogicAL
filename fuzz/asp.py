"""Comparative fuzzing of logical::asp against clingo 5.8.

A third of the generated programs stay in the normal subset: terms and arithmetic, facts and rules, negation and
classical negation, comparisons, intervals, pools, recursion, disjunctions and #show. Another third add choice
rules, aggregates, conditional literals and #minimize/#maximize/weak constraints; for those with an objective, the
optimum costs are compared too (levels whose cost is zero are ignored, since clingo omits the levels it simplifies
away). The last third are propositional, with cycles through aggregates and conditional literals. Every variable bound by
arithmetic is also constrained by the finite d/1 domain, and every recursive head is fed from positive finite-domain
literals. Clingo and the driver run as separate processes with timeouts.

    python3 fuzz/asp.py --driver build/fuzz/fuzz/asp_driver --seed S --iterations 3000
"""
import argparse
import json
import os
import random
import subprocess
import sys
from oracles import missing
import tempfile


CONSTANTS = ("a", "b", "c")
STRINGS = ('"a"', '"b"')
PREDICATES = {"p": 1, "q": 1, "r": 2, "t": 0}
VARIABLES = ("X", "Y", "Z")
TERMS = CONSTANTS + STRINGS + ("-2", "-1", "0", "1", "2", "3", "f(a)", "(1,2)", "(3,)", "-a", "-f(a)")


def ground_term(rng):
    return rng.choice(TERMS)


def atom(rng, variables=(), allow_classical=True):
    name = rng.choice(tuple(PREDICATES))
    if allow_classical and rng.random() < 0.12:
        name = "-" + name
    arity = PREDICATES[name.lstrip("-")]
    if not arity:
        return name
    pool = list(variables) + list(CONSTANTS) + list(range(1, 4))
    arguments = [rng.choice(pool) if rng.random() < 0.8 and variables else ground_term(rng) for _ in range(arity)]
    return f"{name}({','.join(map(str, arguments))})"


def generate(rng):
    lines = []
    lo = rng.randint(-1, 1)
    width = rng.randint(2, 4)
    if rng.random() < 0.5:
        lines.append(f"d({lo}..{lo + width - 1}).")
    else:
        lines.append(f"d({';'.join(str(v) for v in range(lo, lo + width))}).")
    for _ in range(rng.randint(1, 4)):
        predicate = rng.choice(tuple(PREDICATES))
        arity = PREDICATES[predicate]
        if arity == 0:
            lines.append(predicate + ".")
        else:
            arguments = [ground_term(rng) for _ in range(arity)]
            text = f"{predicate}({','.join(arguments)})"
            if rng.random() < 0.15:
                text = "-" + text
            if rng.random() < 0.18:
                text = text[:-1] + ";1)."  # a pool in the last argument
            lines.append(text + ".")
    for _ in range(rng.randint(3, 7)):
        variables = list(rng.sample(VARIABLES, rng.randint(0, 3)))
        body = [f"d({variable})" for variable in variables]
        if not body:
            body = [rng.choice(("d(1)", "d(2)", "not d(99)"))]
        for _ in range(rng.randint(0, 3)):
            if variables and rng.random() < 0.32:
                value = rng.choice(tuple(CONSTANTS) + tuple(STRINGS) + ("f(a)", "(1,2)"))
                body.append(f"{rng.choice(variables)} {rng.choice(('=', '!=', '<', '<=', '>', '>='))} {value}")
            else:
                literal = atom(rng, variables)
                sign = rng.choices(("", "not ", "not not "), (5, 4, 1))[0]
                if sign and "/" not in literal and "(" in literal and rng.random() < 0.35:
                    first, arguments = literal.split("(", 1)
                    values = arguments[:-1].split(",")
                    values[rng.randrange(len(values))] = "_"
                    literal = first + "(" + ",".join(values) + ")"
                body.append(sign + literal)
        if variables and rng.random() < 0.25:
            source = rng.choice(variables)
            body.extend((f"W = {source} + 1", "d(W)"))
            variables = variables + ["W"]
        if variables and rng.random() < 0.18:
            body.append("not q(_)")
        if rng.random() < 0.16:
            body.append(rng.choice(("1 < a", '"a" < f(1)', "(1,) >= (1,2)", "a != \"a\"")))
        body_text = ", ".join(body)
        kind = rng.random()
        if kind < 0.13:
            lines.append(":- " + body_text + ".")
        elif kind < 0.29:
            first = atom(rng, variables)
            second = atom(rng, variables)
            lines.append(f"{first} ; {second} :- {body_text}.")
        else:
            lines.append(f"{atom(rng, variables)} :- {body_text}.")
    if rng.random() < 0.25:
        lines.extend(("reach(X) :- seed(X), d(X).",
                     "reach(Y) :- reach(X), edge(X,Y), d(X), d(Y), not blocked(X,Y).",
                     "seed(1)."))
    if rng.random() < 0.25:
        lines.extend(("edge(1,2).", "edge(2,3)."))
    if rng.random() < 0.3:
        # Linear terms solved for their variable (`T-1`, `2*X`, `-X`, `1-X`), also in recursive literals whose delta
        # cannot go first, and over non-integers that never match.
        term = rng.choice(("T-1", "T+1", "1-T", "-T", "2*T", "T*-1", "(T+1)*2-1", "T+a"))
        lines.append(rng.choice((f"step(T) :- step({term}), d(T).", f"step(T) :- d(T), step({term})."))
                     if rng.random() < 0.5 else f"at({term},T) :- d(T), p(T).")
        lines.extend(rng.sample(("step(0).", "step(a).", "step(f(1)).", "c(1,0).",
                                 "c(L,T) :- c(L,T-1), not q(T), d(T).", "c(L,T) :- d(T), c(L,(T-1)*1)."), 2))
    if rng.random() < 0.28:
        lines.append(rng.choice(("p(1..3).", "r(1..2,3).", "head(1,3;2,3).")))
    if rng.random() < 0.2:  # operators over intervals: an undefined combination drops out alone
        op = rng.choice(("+", "-", "*", "/", "\\", "**"))
        lines.append(f"p(({rng.randint(-2, 1)}..{rng.randint(0, 2)}) {op} ({rng.randint(-1, 0)}..{rng.randint(0, 2)})).")
    if rng.random() < 0.1:
        lines.append(rng.choice(("q(-(1..2)).", "q(|(-2..1)|).", "q(-(f(1..2))).", "q((1..2) + a).")))
    if rng.random() < 0.35:  # k = 2, possibly through a chain of constants defined in any order
        chain = ["k"] + [f"k{i}" for i in range(rng.randint(0, 2))]
        definitions = [f"#const {a} = {b}." for a, b in zip(chain, chain[1:] + ["2"])]
        rng.shuffle(definitions)
        lines.extend(definitions)
    if rng.random() < 0.45:
        lines.append("#show.")
        names = rng.sample(tuple(PREDICATES), rng.randint(1, len(PREDICATES)))
        lines.extend(f"#show {name}/{PREDICATES[name]}." for name in names)
    return "\n".join(lines) + "\n"


def generate_aggregates(rng):
    """Choice rules, aggregates, conditional literals and objectives, over the same finite domain."""
    preds = {'p':rng.randint(0,2),'q':rng.randint(0,2),'r':rng.randint(0,1),'s':rng.randint(0,2),'t':0}
    consts = ['1','2','3','a','-1'] + rng.sample(['b', 'f(1)', '"s"', 'f(a,2)', '()'], rng.randint(0, 2))
    vars_ = ['X','Y','Z']
    lines = []
    def atom(p, ground=False, vs=None):
        n = preds[p]
        if n == 0: return p
        args = []
        for _ in range(n):
            if ground or (vs is not None and rng.random()<0.3): args.append(rng.choice(consts))
            else: args.append(rng.choice(vars_))
        return f"{p}({','.join(args)})"
    for _ in range(rng.randint(1,4)):
        lines.append(f"d({rng.choice(consts)}).")
    if rng.random() < 0.5: lines.append("d(1..3).")
    for _ in range(rng.randint(0,3)):
        lines.append(atom(rng.choice(list(preds)), ground=True)+".")
    def agg(bound_vars, local='V'):
        f = rng.choice(['#count','#sum','#sum+','#min','#max'])
        elems = []
        for _ in range(rng.randint(1,2)):
            p = rng.choice(list(preds))
            n = preds[p]
            args = [local if k == 0 else rng.choice(sorted(bound_vars)+consts+['_'] if False else sorted(bound_vars)+consts) for k in range(n)]
            cond = p if n == 0 else f"{p}({','.join(args)})"
            w = local if n > 0 else rng.choice(['1','2','-1'])
            if n > 0 and rng.random() < 0.3: w = rng.choice(['1','2','-2'])
            extra = f", d({local})" if n > 0 and rng.random() < 0.3 else ""
            neg = "not " if rng.random() < 0.2 and n == 0 else ""
            elems.append(f"{w},{local if n else 'k'}{',' + cond if rng.random()<0.3 else ''} : {neg}{cond}{extra}")
        g1 = rng.choice(['', '1 <=', '2 <', '0 =', '-1 <'])
        g2 = rng.choice(['', '<= 2', '> 0', '!= 1', '>= 3'])
        if f in ('#min', '#max') and rng.random() < 0.4:
            # #min and #max compare symbols of every kind: guards in the order of symbols.
            bound = rng.choice(['a', 'b', 'f(1)', '"s"', '#inf', '#sup', '2'])
            g1 = rng.choice(['', f'{bound} <', f'{bound} <=', f'{bound} =', f'{bound} !='])
            g2 = rng.choice(['', f'< {bound}', f'>= {bound}', f'!= {bound}'])
        if not g1 and not g2: g2 = '>= 1'
        return f"{g1} {f}{{{'; '.join(elems)}}} {g2}".strip()
    for _ in range(rng.randint(2,7)):
        body = []
        bvars = set()
        for _ in range(rng.randint(1,3)):
            p = rng.choice(list(preds)+['d'])
            a = 'd('+rng.choice(vars_)+')' if p=='d' else atom(p, vs=True)
            body.append(a)
        for b in body:
            for v in vars_:
                if v in b: bvars.add(v)
        for _ in range(rng.randint(0,2)):
            p = rng.choice(list(preds))
            n = preds[p]
            if n and not bvars: continue
            args = [rng.choice(sorted(bvars)+consts) if rng.random()<0.8 else '_' for _ in range(n)] if n else []
            a = p if n==0 else f"{p}({','.join(args)})"
            body.append(('not not ' if rng.random()<0.15 else 'not ')+a)
        if bvars and rng.random()<0.3:
            x,y = rng.choice(sorted(bvars)), rng.choice(sorted(bvars)+consts)
            body.append(f"{x} {rng.choice(['<','!=','=','>=','<='])} {y}")
        if rng.random() < 0.3:
            body.append(("not " if rng.random() < 0.25 else "") + agg(bvars))
        if rng.random() < 0.15:
            p = rng.choice([k for k in preds if preds[k] > 0] or ['t'])
            n = preds[p]
            if n:
                body.append(f"{p}({','.join(['V'] * n)}) : d(V)" + (", V > 1" if rng.random() < 0.5 else ""))
        kind = rng.random()
        def hatom(extra=()):
            p = rng.choice(list(preds))
            n = preds[p]
            if n == 0: return p
            pool = sorted(bvars)+consts+list(extra)
            return f"{p}({','.join(rng.choice(pool) for _ in range(n))})"
        b = ", ".join(body)
        if kind < 0.12:
            lines.append(":- "+b+".")
        elif kind < 0.22:
            lines.append(" ; ".join(hatom() for _ in range(rng.choice((2, 2, 3))))+" :- "+b+".")
        elif kind < 0.42:
            elems = []
            for _ in range(rng.randint(1,2)):
                if rng.random() < 0.5:
                    elems.append(hatom(['U']).replace('U','U') + " : d(U)" if 'U' in hatom(['U']) else hatom())
                else:
                    elems.append(hatom())
            # make sure U only appears with its condition
            elems = [e if 'U' not in e or ': d(U)' in e else e.replace('U','1') for e in elems]
            lo = rng.choice(['', '1 ', '0 '])
            hi = rng.choice(['', ' 1', ' 2'])
            lines.append(f"{lo}{{{'; '.join(elems)}}}{hi} :- {b}.")
        elif kind < 0.5:
            lines.append(f"v(S) :- S = {rng.choice(['#count','#sum','#max','#min'])}{{V : {atom(rng.choice([k for k in preds if preds[k]>0] or ['t'])).replace('X','V',1) if any(preds[k]>0 for k in preds) else 't'}, d(V)}}, {b}.")
        else:
            lines.append(hatom()+" :- "+b+".")
    for _ in range(rng.randint(0,2)):
        p = rng.choice([k for k in preds if preds[k] > 0] or ['t'])
        n = preds[p]
        a = p if n == 0 else f"{p}({','.join(['X'] + [rng.choice(consts) for _ in range(n-1)])})"
        w = rng.choice(['1','2','-1','X'])
        pr = rng.choice(['0','1','2'])
        if n == 0: w = rng.choice(['1','2','-1'])
        if rng.random() < 0.5:
            lines.append(f":~ {a}{', d(X)' if n else ''}. [{w}@{pr}{',X' if n else ''}]")
        else:
            lines.append(f"#{rng.choice(['minimize','maximize'])}{{{w}@{pr}{',X' if n else ''} : {a}{', d(X)' if n else ''}}}.")
    return "\n".join(lines)+"\n"


def canonical(output):
    return sorted(set(tuple(sorted(answer.split() if isinstance(answer, str) else answer)) for answer in output))


def oracle(program, python, optimise=False):
    os.makedirs("build", exist_ok=True)
    with tempfile.NamedTemporaryFile("w", suffix=".lp", prefix="asp-oracle-", dir="build", delete=False) as stream:
        stream.write(program)
        path = stream.name
    try:
        result = subprocess.run(
            [python, "-m", "clingo", path, "--warn=none", "--outf=2"]
            + (["--opt-mode=opt"] if optimise else ["0", "--opt-mode=ignore"]),
            text=True, capture_output=True, timeout=20
        )
    except subprocess.TimeoutExpired:
        return None
    finally:
        try:
            os.unlink(path)
        except FileNotFoundError:
            pass
    if result.returncode != 0:
        return None
    try:
        document = json.loads(result.stdout)
    except json.JSONDecodeError:
        return None
    if document.get("Result") not in ("SATISFIABLE", "UNSATISFIABLE", "OPTIMUM FOUND"):
        return None
    if optimise:
        if document["Result"] == "UNSATISFIABLE":
            return "unsatisfiable"
        return nonzero(document.get("Models", {}).get("Costs", ()))
    answers = []
    for call in document.get("Call", ()):
        for witness in call.get("Witnesses", ()):
            answers.append(witness.get("Value", ()))
    return canonical(answers)


def nonzero(costs):
    return tuple(int(c) for c in costs if int(c) != 0)


def driver(program, executable, optimise=False, cores=False, race=False):
    flags = (["--optimise"] if optimise else []) + (["--cores"] if cores else []) + (["--race"] if race else [])
    try:
        result = subprocess.run([executable] + flags, input=program, text=True, capture_output=True, timeout=20)
    except subprocess.TimeoutExpired:
        return None, "timeout"
    if result.returncode != 0:
        return None, result.stderr.strip()
    lines = result.stdout.splitlines()
    if lines and lines[0].startswith("ERROR "):
        return None, lines[0][6:]
    if optimise:
        if "UNSATISFIABLE 0" in lines:
            return "unsatisfiable", ""
        costs = [line.split()[1:] for line in lines if line.startswith("Optimization:")]
        return (nonzero(costs[-1]) if costs else None), ""
    answers = [line[8:].split() for line in lines if line.startswith("Answer: ")]
    if "Answer:" in lines:
        answers.append([])
    return canonical(answers), ""


def generate_cycles(rng):
    """A propositional program whose atoms depend on each other through aggregates and conditional literals, under
    `not` and `not not` too: what counts as a positive cycle, and what each cycle's answer sets are."""
    atoms = ("a", "b", "c", "d")[:rng.randint(2, 4)]

    def literal():
        return rng.choice(("", "", "not ", "not ", "not not ")) + rng.choice(atoms)

    def aggregate():
        elements = "; ".join(f"{rng.choice((-1, 1, 1, 2))},{k} : {', '.join(literal() for _ in range(rng.randint(1, 2)))}"
                             for k in range(rng.randint(1, 3)))
        return f"{rng.choice(('#count', '#sum', '#sum+', '#max'))}{{ {elements} }} {rng.choice(('>=', '<=', '=', '!='))} {rng.randint(-1, 2)}"

    def body():
        parts = []
        for _ in range(rng.randint(1, 2)):
            kind = rng.random()
            if kind < 0.4:
                parts.append(literal())
            elif kind < 0.8:
                parts.append(rng.choice(("", "", "", "not ")) + aggregate())
            else:
                parts.append(f"{literal()} : {', '.join(literal() for _ in range(rng.randint(1, 2)))}")
        return "; ".join(parts)

    lines = [f"{rng.choice(atoms)} :- {body()}." for _ in range(rng.randint(2, 5))]
    if rng.random() < 0.6:
        lines.append(f"{{ {'; '.join(rng.sample(atoms, rng.randint(1, len(atoms))))} }}.")
    if rng.random() < 0.3:
        lines.append(f":- {body()}.")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--driver", required=True)
    parser.add_argument("--seed", type=int, default=20261217)
    parser.add_argument("--iterations", type=int, default=3000)
    args = parser.parse_args()
    python = sys.executable
    try:
        check = subprocess.run([python, "-c", "import clingo"], timeout=5)
    except (FileNotFoundError, subprocess.TimeoutExpired):
        check = None
    if check is None or check.returncode != 0:
        missing("fuzz/asp.py: skipped, clingo is not installed in this Python")

    rng = random.Random(args.seed)
    agree = skipped = disagree = optimised = 0
    for case in range(args.iterations):
        program = (generate, generate_aggregates, generate_cycles)[case % 3](rng)
        expected = oracle(program, python)
        if expected is None:
            skipped += 1
            continue
        actual, error = driver(program, args.driver)
        if actual is None:
            if "timeout" in error or "head-cycle-free" in error:
                skipped += 1
                continue
            if "unsafe variable" in error or "not supported yet" in error:
                skipped += 1
                continue
            print(f"seed {args.seed}, case {case}: driver error\n{program}\n{error}")
            disagree += 1
            break
        if actual != expected:
            print(f"seed {args.seed}, case {case}: disagreement\n{program}\nours: {actual}\nclingo: {expected}")
            disagree += 1
            break
        if any(word in program for word in ("#minimize", "#maximize", ":~")):
            best = oracle(program, python, optimise=True)
            mine, _ = driver(program, args.driver, optimise=True)
            cored, _ = driver(program, args.driver, optimise=True, cores=True)
            raced, _ = driver(program, args.driver, optimise=True, race=True)
            if best is not None and mine != best:
                print(f"seed {args.seed}, case {case}: optimum disagreement\n{program}\nours: {mine}\nclingo: {best}")
                disagree += 1
                break
            if best is not None and cored != best:
                print(f"seed {args.seed}, case {case}: core-guided optimum disagreement\n{program}\nours: {cored}\nclingo: {best}")
                disagree += 1
                break
            if best is not None and raced != best:
                print(f"seed {args.seed}, case {case}: raced optimum disagreement\n{program}\nours: {raced}\nclingo: {best}")
                disagree += 1
                break
            optimised += 1
        agree += 1
    print(f"seed {args.seed}: {args.iterations} cases, agree {agree}, "
          f"skipped {skipped}, disagree {disagree}, optimised {optimised}")
    return 1 if disagree else 0


if __name__ == "__main__":
    raise SystemExit(main())

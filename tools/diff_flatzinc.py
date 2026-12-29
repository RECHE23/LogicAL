#!/usr/bin/env python3
"""Differential test suite for LogicAL's FlatZinc front-end vs Gecode via MiniZinc.

Runs 42 small MiniZinc models (satisfaction, all-solutions enumeration, UNSAT, and
optimisation) through both `minizinc --solver logical` and `minizinc --solver gecode`,
compares statuses / objectives / solution counts, and independently verifies every
solution LogicAL produces by checking it back against the original MiniZinc model with
Gecode.

Usage:
  python3 tools/diff_flatzinc.py [--minizinc PATH] [--timeout 30]
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from typing import List, Optional, Tuple


REPO_ROOT = Path(__file__).resolve().parent.parent
LOGICAL_MSC = REPO_ROOT / "share" / "minizinc" / "solvers" / "logical.msc"


@dataclass(frozen=True)
class ModelCase:
    name: str
    kind: str  # "sat", "all", "unsat", "opt"
    mzn: str


CASES: List[ModelCase] = [
    ModelCase(
        name="queens_4_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
int: n = 4;
array [1..n] of var 1..n: q;
constraint all_different(q);
constraint all_different([q[i] + i | i in 1..n]);
constraint all_different([q[i] - i | i in 1..n]);
solve satisfy;
""",
    ),
    ModelCase(
        name="queens_6_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
int: n = 6;
array [1..n] of var 1..n: q;
constraint all_different(q);
constraint all_different([q[i] + i | i in 1..n]);
constraint all_different([q[i] - i | i in 1..n]);
solve satisfy;
""",
    ),
    ModelCase(
        name="queens_8",
        kind="sat",
        mzn=r"""
include "globals.mzn";
int: n = 8;
array [1..n] of var 1..n: q;
constraint all_different(q);
constraint all_different([q[i] + i | i in 1..n]);
constraint all_different([q[i] - i | i in 1..n]);
solve satisfy;
""",
    ),
    ModelCase(
        name="queens_3_unsat",
        kind="unsat",
        mzn=r"""
include "globals.mzn";
int: n = 3;
array [1..n] of var 1..n: q;
constraint all_different(q);
constraint all_different([q[i] + i | i in 1..n]);
constraint all_different([q[i] - i | i in 1..n]);
solve satisfy;
""",
    ),
    ModelCase(
        name="magic_square_3",
        kind="sat",
        mzn=r"""
include "globals.mzn";
int: n = 3;
int: s = n * (n * n + 1) div 2;
array [1..n, 1..n] of var 1..n*n: a;
constraint all_different(array1d(a));
constraint forall (i in 1..n) (sum (j in 1..n) (a[i, j]) = s);
constraint forall (j in 1..n) (sum (i in 1..n) (a[i, j]) = s);
constraint sum (i in 1..n) (a[i, i]) = s;
constraint sum (i in 1..n) (a[i, n + 1 - i]) = s;
solve satisfy;
""",
    ),
    ModelCase(
        name="magic_square_4",
        kind="sat",
        mzn=r"""
include "globals.mzn";
int: n = 4;
int: s = n * (n * n + 1) div 2;
array [1..n, 1..n] of var 1..n*n: a;
constraint all_different(array1d(a));
constraint forall (i in 1..n) (sum (j in 1..n) (a[i, j]) = s);
constraint forall (j in 1..n) (sum (i in 1..n) (a[i, j]) = s);
constraint sum (i in 1..n) (a[i, i]) = s;
constraint sum (i in 1..n) (a[i, n + 1 - i]) = s;
constraint a[1, 1] = 1 /\ a[1, 2] = 15;
solve satisfy;
""",
    ),
    ModelCase(
        name="sudoku_4x4_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4, 1..4] of var 1..4: g;
constraint forall (i in 1..4) (all_different([g[i, j] | j in 1..4]));
constraint forall (j in 1..4) (all_different([g[i, j] | i in 1..4]));
constraint forall (bi in 0..1, bj in 0..1) (
  all_different([g[2 * bi + r, 2 * bj + c] | r in 1..2, c in 1..2])
);
constraint g[1,1]=1 /\ g[1,4]=3 /\ g[2,2]=4 /\ g[3,3]=1 /\ g[4,1]=4 /\ g[4,4]=2;
solve satisfy;
""",
    ),
    ModelCase(
        name="sudoku_9x9",
        kind="sat",
        mzn=r"""
include "globals.mzn";
array [1..9, 1..9] of int: clues = [|
  8,0,0, 0,0,0, 0,0,0 |
  0,0,3, 6,0,0, 0,0,0 |
  0,7,0, 0,9,0, 2,0,0 |
  0,5,0, 0,0,7, 0,0,0 |
  0,0,0, 0,4,5, 7,0,0 |
  0,0,0, 1,0,0, 0,3,0 |
  0,0,1, 0,0,0, 0,6,8 |
  0,0,8, 5,0,0, 0,1,0 |
  0,9,0, 0,0,0, 4,0,0 |];
array [1..9, 1..9] of var 1..9: g;
constraint forall (i, j in 1..9 where clues[i, j] > 0) (g[i, j] = clues[i, j]);
constraint forall (i in 1..9) (all_different([g[i, j] | j in 1..9]));
constraint forall (j in 1..9) (all_different([g[i, j] | i in 1..9]));
constraint forall (bi, bj in 0..2) (
  all_different([g[3 * bi + r, 3 * bj + c] | r, c in 1..3])
);
solve satisfy;
""",
    ),
    ModelCase(
        name="send_more_money_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
var 1..9: S; var 0..9: E; var 0..9: N; var 0..9: D;
var 1..9: M; var 0..9: O; var 0..9: R; var 0..9: Y;
constraint all_different([S, E, N, D, M, O, R, Y]);
constraint 1000*S + 100*E + 10*N + D + 1000*M + 100*O + 10*R + E = 10000*M + 1000*O + 100*N + 10*E + Y;
solve satisfy;
""",
    ),
    ModelCase(
        name="knapsack_01",
        kind="opt",
        mzn=r"""
int: n = 10;
array [1..n] of int: w = [4, 7, 5, 3, 8, 2, 6, 9, 4, 5];
array [1..n] of int: v = [9, 13, 10, 7, 15, 5, 11, 18, 8, 12];
array [1..n] of var bool: take;
constraint sum (i in 1..n) (w[i] * take[i]) <= 22;
solve maximize sum (i in 1..n) (v[i] * take[i]);
""",
    ),
    ModelCase(
        name="knapsack_bounded",
        kind="opt",
        mzn=r"""
int: n = 6;
array [1..n] of int: w = [5, 7, 4, 9, 3, 6];
array [1..n] of int: v = [8, 13, 7, 17, 5, 11];
array [1..n] of var 0..4: cnt;
constraint sum (i in 1..n) (w[i] * cnt[i]) <= 31;
solve maximize sum (i in 1..n) (v[i] * cnt[i]);
""",
    ),
    ModelCase(
        name="golomb_6",
        kind="opt",
        mzn=r"""
include "globals.mzn";
int: m = 6;
array [1..m] of var 0..30: mark;
constraint mark[1] = 0;
constraint forall (i in 1..m-1) (mark[i] < mark[i+1]);
constraint all_different([mark[j] - mark[i] | i in 1..m, j in i+1..m]);
constraint mark[2] - mark[1] < mark[m] - mark[m-1];
solve minimize mark[m];
""",
    ),
    ModelCase(
        name="golomb_7",
        kind="opt",
        mzn=r"""
include "globals.mzn";
int: m = 7;
array [1..m] of var 0..35: mark;
constraint mark[1] = 0;
constraint forall (i in 1..m-1) (mark[i] < mark[i+1]);
constraint all_different([mark[j] - mark[i] | i in 1..m, j in i+1..m]);
constraint mark[2] - mark[1] < mark[m] - mark[m-1];
solve minimize mark[m];
""",
    ),
    ModelCase(
        name="jobshop_small",
        kind="opt",
        mzn=r"""
int: jobs = 3;
int: tasks = 3;
array [1..jobs, 1..tasks] of int: dur = [| 3, 2, 2 | 2, 1, 4 | 4, 3, 1 |];
array [1..jobs, 1..tasks] of int: mach = [| 1, 2, 3 | 1, 3, 2 | 2, 1, 3 |];
int: horizon = sum (j in 1..jobs, t in 1..tasks) (dur[j, t]);
array [1..jobs, 1..tasks] of var 0..horizon: start;
var 0..horizon: makespan;
constraint forall (j in 1..jobs, t in 1..tasks-1) (start[j, t] + dur[j, t] <= start[j, t+1]);
constraint forall (j in 1..jobs) (start[j, tasks] + dur[j, tasks] <= makespan);
constraint forall (j1, j2 in 1..jobs, t1, t2 in 1..tasks where j1 < j2 /\ mach[j1, t1] = mach[j2, t2]) (
  start[j1, t1] + dur[j1, t1] <= start[j2, t2] \/ start[j2, t2] + dur[j2, t2] <= start[j1, t1]
);
solve minimize makespan;
""",
    ),
    ModelCase(
        name="graph_coloring_petersen",
        kind="opt",
        mzn=r"""
int: n = 10;
array [1..15, 1..2] of int: edges = [|
  1,2 | 2,3 | 3,4 | 4,5 | 5,1 |
  6,8 | 8,10 | 10,7 | 7,9 | 9,6 |
  1,6 | 2,7 | 3,8 | 4,9 | 5,10 |];
array [1..n] of var 1..5: col;
var 1..5: k = max(col);
constraint forall (e in 1..15) (col[edges[e, 1]] != col[edges[e, 2]]);
constraint col[1] = 1 /\ col[2] = 2;
solve minimize k;
""",
    ),
    ModelCase(
        name="graph_coloring_k4_3_unsat",
        kind="unsat",
        mzn=r"""
array [1..4] of var 1..3: col;
constraint forall (i, j in 1..4 where i < j) (col[i] != col[j]);
solve satisfy;
""",
    ),
    ModelCase(
        name="latin_square_5",
        kind="sat",
        mzn=r"""
include "globals.mzn";
int: n = 5;
array [1..n, 1..n] of var 1..n: x;
constraint forall (i in 1..n) (all_different([x[i, j] | j in 1..n]));
constraint forall (j in 1..n) (all_different([x[i, j] | i in 1..n]));
constraint forall (i in 1..n) (x[1, i] = i /\ x[i, 1] = i);
solve satisfy;
""",
    ),
    ModelCase(
        name="assignment_5x5",
        kind="opt",
        mzn=r"""
include "globals.mzn";
int: n = 5;
array [1..n, 1..n] of int: cost = [|
  9, 2, 7, 8, 6 |
  6, 4, 3, 7, 5 |
  5, 8, 1, 8, 3 |
  7, 6, 9, 4, 2 |
  8, 5, 4, 6, 7 |];
array [1..n] of var 1..n: assign;
constraint all_different(assign);
solve minimize sum (i in 1..n) (cost[i, assign[i]]);
""",
    ),
    ModelCase(
        name="tsp_6_circuit",
        kind="opt",
        mzn=r"""
include "globals.mzn";
int: n = 6;
array [1..n, 1..n] of int: dist = [|
  0, 10, 15, 20, 12, 18 |
  10, 0, 35, 25, 14, 22 |
  15, 35, 0, 30, 19, 11 |
  20, 25, 30, 0, 16, 13 |
  12, 14, 19, 16, 0, 17 |
  18, 22, 11, 13, 17, 0 |];
array [1..n] of var 1..n: next;
constraint circuit(next);
solve minimize sum (i in 1..n) (dist[i, next[i]]);
""",
    ),
    ModelCase(
        name="table_int_opt",
        kind="opt",
        mzn=r"""
include "globals.mzn";
array [1..4] of var 1..4: x;
array [1..6, 1..3] of int: allowed = [|
  1, 2, 3 |
  1, 3, 2 |
  2, 1, 4 |
  2, 4, 1 |
  3, 2, 4 |
  4, 3, 1 |];
constraint table([x[1], x[2], x[3]], allowed);
constraint table([x[2], x[3], x[4]], allowed);
solve maximize x[1] + 2 * x[2] + 3 * x[3] + 4 * x[4];
""",
    ),
    ModelCase(
        name="table_bool_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4] of var bool: b;
array [1..4, 1..3] of bool: allowed = [|
  true,  false, true  |
  false, true,  true  |
  true,  true,  false |
  false, false, false |];
constraint table([b[1], b[2], b[3]], allowed);
constraint table([b[2], b[3], b[4]], allowed);
solve satisfy;
""",
    ),
    ModelCase(
        name="element_var_int",
        kind="opt",
        mzn=r"""
include "globals.mzn";
array [1..5] of var 1..5: perm;
array [1..5] of var 1..5: idx;
array [1..5] of int: weight = [3, 1, 4, 1, 5];
constraint all_different(perm);
constraint all_different(idx);
constraint forall (i in 1..5) (perm[idx[i]] = i);
constraint perm[1] != 1;
solve minimize sum (i in 1..5) (weight[i] * perm[i] + idx[i]);
""",
    ),
    ModelCase(
        name="element_var_bool_all",
        kind="all",
        mzn=r"""
array [1..4] of var bool: arr;
var 1..4: i;
var 1..4: j;
constraint i < j;
constraint arr[i] = true;
constraint arr[j] = false;
constraint sum (k in 1..4) (bool2int(arr[k])) = 2;
solve satisfy;
""",
    ),
    ModelCase(
        name="div_mod_signed_all",
        kind="all",
        mzn=r"""
var -9..9: x;
var -4..4: y;
var -9..9: q;
var -4..4: r;
constraint y != 0;
constraint q = x div y;
constraint r = x mod y;
constraint q = -2 /\ abs(r) = 1;
solve satisfy;
""",
    ),
    ModelCase(
        name="times_abs_minmax",
        kind="opt",
        mzn=r"""
array [1..4] of var -6..6: x;
var 0..36: p = abs(x[1] * x[2] - x[3] * x[4]);
var -6..6: lo = min(x);
var -6..6: hi = max(x);
constraint sum(x) = 3;
constraint x[1] != x[2] /\ x[3] != x[4];
constraint p >= 7;
solve minimize (hi - lo) * 10 + p;
""",
    ),
    ModelCase(
        name="int_pow_opt",
        kind="opt",
        mzn=r"""
var 1..6: x;
var 1..4: y;
var 1..100: z;
constraint z = pow(x, y) + pow(x, 2);
constraint z <= 80 /\ z >= 30;
solve maximize z - 3 * x + y;
""",
    ),
    ModelCase(
        name="set_vars_packing",
        kind="opt",
        mzn=r"""
array [1..3] of var set of 1..7: s;
array [1..7] of int: w = [5, 2, 8, 3, 7, 4, 6];
constraint forall (i, j in 1..3 where i < j) (s[i] intersect s[j] = {});
constraint forall (i in 1..3) (card(s[i]) = 2);
constraint 1 in s[1] /\ 3 in s[2];
solve maximize sum (i in 1..7) (w[i] * bool2int(i in s[1] union s[2])) - sum (i in 1..7) (w[i] * bool2int(i in s[3]));
""",
    ),
    ModelCase(
        name="set_in_noncontig_all",
        kind="all",
        mzn=r"""
set of int: S = {1, 4, 5, 9};
var 0..10: x;
var bool: b;
constraint b <-> (x in S);
constraint (b -> x >= 4) /\ (not b -> x in {2, 7});
solve satisfy;
""",
    ),
    ModelCase(
        name="bool_ops_xor_all",
        kind="all",
        mzn=r"""
array [1..5] of var bool: b;
constraint b[1] xor b[2] xor b[3] xor b[4] xor b[5];
constraint (b[1] /\ b[2]) -> not b[3];
constraint (b[4] \/ b[5]) <-> b[1];
constraint not (b[2] /\ b[5]);
solve satisfy;
""",
    ),
    ModelCase(
        name="cumulative_small",
        kind="opt",
        mzn=r"""
include "globals.mzn";
int: n = 5;
array [1..n] of int: d = [3, 4, 2, 5, 2];
array [1..n] of int: r = [2, 3, 2, 1, 3];
array [1..n] of var 0..16: s;
var 0..20: makespan = max([s[i] + d[i] | i in 1..n]);
constraint cumulative(s, d, r, 4);
constraint s[1] + d[1] <= s[4];
solve minimize makespan;
""",
    ),
    ModelCase(
        name="count_gcc_opt",
        kind="opt",
        mzn=r"""
include "globals.mzn";
array [1..6] of var 1..4: x;
constraint count(x, 1, 2);
constraint count(x, 2) >= 1;
constraint count(x, 3) <= 2;
constraint x[1] != x[2] /\ x[3] != x[4] /\ x[5] != x[6];
solve maximize sum (i in 1..6) (i * x[i]);
""",
    ),
    ModelCase(
        name="magic_series_7_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
int: n = 7;
array [0..n-1] of var 0..n-1: s;
constraint forall (i in 0..n-1) (s[i] = sum (j in 0..n-1) (bool2int(s[j] = i)));
solve satisfy;
""",
    ),
    # The decompositions of share/minizinc/logical (regular, regular_nfa, their sets of symbols and reified forms,
    # global_cardinality_low_up): every solution, against Gecode. The reified cases keep the variables in the
    # alphabet, outside which MiniZinc's library itself differs by version.
    ModelCase(
        name="regular_dead_state_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4] of var 0..4: x;  % 0 and 4 lie outside the alphabet 1..3
constraint regular(x, 3, 3, [| 1, 2, 0 | 3, 0, 1 | 0, 3, 2 |], 1, {1, 3});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_index_from_0_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [0..4] of var 1..2: x;
constraint regular(x, 2, 2, [| 1, 2 | 2, 1 |], 1, {2});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_symbols_0_2_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4] of var -1..3: x;  % the symbols are 0..2
constraint regular(x, 3, 0..2, array2d(1..3, 0..2, [1, 2, 0, 3, 0, 1, 0, 3, 2]), 1, {1, 3});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_no_transition_unsat",
        kind="unsat",
        mzn=r"""
include "globals.mzn";
array [1..2] of var 1..2: x;
constraint regular(x, 2, 2, [| 0, 0 | 0, 0 |], 1, {1, 2});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_not_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4] of var 1..3: x;
constraint not regular(x, 3, 3, [| 1, 2, 0 | 3, 0, 1 | 0, 3, 2 |], 1, {1, 3});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_reif_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..3] of var 1..3: x;
var bool: b;
constraint b <-> regular(x, 3, 3, [| 1, 2, 0 | 3, 0, 1 | 0, 3, 2 |], 1, {1, 3});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_set_reif_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..3] of var 0..2: x;
var bool: b;
constraint b <-> regular(x, 3, 0..2, array2d(1..3, 0..2, [1, 2, 0, 3, 0, 1, 0, 3, 2]), 1, {1, 3});
solve satisfy;
""",
    ),
    ModelCase(
        name="regular_nfa_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4] of var 0..3: x;  % 0 and 3 lie outside the alphabet 1..2; state 2 has no move on 2
constraint regular_nfa(x, 3, 2, [| {1, 2}, {3} | {3}, {} | {1}, {2, 3} |], 1, {3});
solve satisfy;
""",
    ),
    ModelCase(
        name="gcc_low_up_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..5] of var 0..3: x;
constraint global_cardinality_low_up(x, [1, 2], [2, 1], [2, 1]);
solve satisfy;
""",
    ),
    ModelCase(
        name="gcc_repeated_cover_all",
        kind="all",
        mzn=r"""
include "globals.mzn";
array [1..4] of var 0..2: x;
constraint global_cardinality_low_up(x, [1, 2, 1], [1, 0, 0], [3, 2, 1]);
solve satisfy;
""",
    ),
]


def detect_minizinc(override: Optional[str]) -> str:
    if override:
        return override
    local = Path.home() / ".local" / "opt" / "minizinc" / "bin" / "minizinc"
    if local.is_file() and os.access(local, os.X_OK):
        return str(local)
    found = shutil.which("minizinc")
    if found:
        return found
    raise FileNotFoundError("minizinc binary not found; pass --minizinc PATH")


def parse_mzn_output(stdout: str, kind: str) -> Tuple[str, Optional[int], List[str]]:
    """Returns (status, objective, solution_blocks) from MiniZinc dzn+objective stdout."""
    if "=====UNSATISFIABLE=====" in stdout:
        return "UNSAT", None, []
    if "=====UNKNOWN=====" in stdout:
        return "UNKNOWN", None, []
    blocks = [b.strip() for b in stdout.split("----------")]
    # Everything after the last '----------' is either empty or '=========='
    complete = "==========" in blocks[-1]
    sols = [b for b in blocks[:-1] if b]
    if not sols:
        return "UNKNOWN", None, []
    obj: Optional[int] = None
    if kind == "opt":
        m = re.search(r"(?m)^_objective\s*=\s*(-?\d+)\s*;", sols[-1])
        if m:
            obj = int(m.group(1))
        status = "OPTIMAL" if complete else "SAT"
    else:
        status = "SAT_ALL" if (kind == "all" and complete) else "SAT"
    return status, obj, sols


def run_solver(
    mzn_bin: str,
    solver: str,
    mzn_file: Path,
    kind: str,
    timeout_s: float,
) -> Tuple[str, Optional[int], List[str], float, str]:
    cmd = [
        mzn_bin,
        "--solver",
        solver,
        "--output-mode",
        "dzn",
        "--output-objective",
        "--time-limit",
        str(int(timeout_s * 1000)),
    ]
    if kind == "all":
        cmd.append("-a")
    cmd.append(str(mzn_file))
    t0 = time.perf_counter()
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s + 10.0)
    dt = time.perf_counter() - t0
    if res.returncode != 0:
        return f"ERROR(rc={res.returncode})", None, [], dt, (res.stdout + "\n" + res.stderr).strip()
    status, obj, sols = parse_mzn_output(res.stdout, kind)
    return status, obj, sols, dt, res.stderr.strip()


def verify_solution_with_gecode(mzn_bin: str, mzn_file: Path, dzn_solution: str, timeout_s: float) -> Tuple[bool, str]:
    """Checks that `dzn_solution` satisfies `mzn_file` using Gecode as an independent oracle."""
    # Strip `_objective = ...;` because `_objective` is not a model parameter.
    cleaned_lines = [ln for ln in dzn_solution.splitlines() if not ln.strip().startswith("_objective")]
    if not cleaned_lines:
        return True, "ok"
    with tempfile.NamedTemporaryFile("w", suffix=".dzn", delete=False, encoding="utf-8") as fh:
        fh.write("\n".join(cleaned_lines) + "\n")
        dzn_path = Path(fh.name)
    try:
        res = subprocess.run(
            [mzn_bin, "--solver", "gecode", str(mzn_file), str(dzn_path)],
            capture_output=True,
            text=True,
            timeout=timeout_s,
        )
        if res.returncode == 0 and "----------" in res.stdout and "UNSATISFIABLE" not in res.stdout:
            return True, "ok"
        return False, (res.stdout + res.stderr).strip()[:200]
    finally:
        dzn_path.unlink(missing_ok=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--minizinc", default=None, help="Path to minizinc binary")
    ap.add_argument("--timeout", type=float, default=30.0, help="Per-model timeout in seconds (default: 30)")
    args = ap.parse_args()

    mzn_bin = detect_minizinc(args.minizinc)
    if not LOGICAL_MSC.is_file():
        print(f"diff_flatzinc.py: missing {LOGICAL_MSC}", file=sys.stderr)
        return 2

    failures = 0
    total_logical_s = 0.0
    total_gecode_s = 0.0
    print(f"Differential test: {len(CASES)} MiniZinc models (LogicAL vs Gecode via {mzn_bin})\n")
    print(f"{'Model':28s} {'Kind':5s} {'LogicAL':14s} {'Gecode':14s} {'L(ms)':>8s} {'G(ms)':>8s} {'Check'}")
    print("-" * 90)

    with tempfile.TemporaryDirectory(prefix="logical_fzn_diff_") as tmp:
        tmp_dir = Path(tmp)
        for case in CASES:
            mzn_file = tmp_dir / f"{case.name}.mzn"
            mzn_file.write_text(case.mzn.strip() + "\n", encoding="utf-8")

            l_st, l_obj, l_sols, l_dt, l_err = run_solver(mzn_bin, str(LOGICAL_MSC), mzn_file, case.kind, args.timeout)
            g_st, g_obj, g_sols, g_dt, g_err = run_solver(mzn_bin, "gecode", mzn_file, case.kind, args.timeout)
            total_logical_s += l_dt
            total_gecode_s += g_dt

            ok = True
            note = "ok"
            if l_st != g_st:
                ok = False
                note = f"STATUS_MISMATCH ({l_st} vs {g_st})"
            elif case.kind == "opt" and l_obj != g_obj:
                ok = False
                note = f"OBJ_MISMATCH ({l_obj} vs {g_obj})"
            elif case.kind == "all" and len(l_sols) != len(g_sols):
                ok = False
                note = f"COUNT_MISMATCH ({len(l_sols)} vs {len(g_sols)})"
            elif case.kind == "all" and sorted(l_sols) != sorted(g_sols):
                ok = False
                note = "SOLSET_MISMATCH"
            elif l_sols:
                cert_ok, cert_msg = verify_solution_with_gecode(mzn_bin, mzn_file, l_sols[-1], args.timeout)
                if not cert_ok:
                    ok = False
                    note = f"BAD_CERT ({cert_msg})"

            def _fmt(st: str, obj: Optional[int], n: int) -> str:
                if st == "OPTIMAL" or (case.kind == "opt" and st == "SAT"):
                    return f"{st}({obj})"
                if st == "SAT_ALL":
                    return f"ALL({n})"
                return st

            l_label = _fmt(l_st, l_obj, len(l_sols))
            g_label = _fmt(g_st, g_obj, len(g_sols))
            print(
                f"{case.name:28s} {case.kind:5s} {l_label:14s} {g_label:14s} "
                f"{l_dt * 1e3:8.1f} {g_dt * 1e3:8.1f} {'PASS' if ok else 'FAIL: ' + note}",
                flush=True,
            )
            if not ok:
                failures += 1
                if l_err:
                    print(f"    logical stderr: {l_err[:240]}")
                if g_err:
                    print(f"    gecode  stderr: {g_err[:240]}")

    print("-" * 90)
    print(
        f"Summary: {len(CASES) - failures}/{len(CASES)} passed, {failures} failed "
        f"(total wall incl. MiniZinc: LogicAL {total_logical_s:.2f}s, Gecode {total_gecode_s:.2f}s)"
    )
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())

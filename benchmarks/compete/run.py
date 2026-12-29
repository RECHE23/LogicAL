#!/usr/bin/env python3
"""Head-to-head benchmark orchestrator for LogicAL vs established native tools.

Domains covered:
  - sat:     LogicAL sat_runner vs kissat, cadical, minisat binaries (SAT/UNSAT agreement + CNF model verification)
  - graph:   LogicAL graph_runner vs Boost.Graph and LEMON (when built) and networkx, igraph, networkit
  - prolog:  LogicAL prolog_runner vs swipl (solution count verification + calibrated execution)
  - datalog: LogicAL datalog_runner vs souffle (when installed) and a Python semi-naive baseline
  - csp:     LogicAL csp_runner vs Gecode, Chuffed, and OR-Tools CP-SAT (1 thread) on MiniZinc Challenge instances

Writes per-domain JSONL records to <out-dir>/<domain>.jsonl and a Markdown report to <report>.

Usage:
  python3 benchmarks/compete/run.py [--domains all] [--timeout 60] [--repeats 3] [--smoke]
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import datetime
import json
import math
import os
from pathlib import Path
import platform
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any, Dict, List, Optional, Sequence, Tuple


SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent


# ---------------------------------------------------------------------------
# Subprocess execution with exact per-child peak RSS + timeout
# ---------------------------------------------------------------------------
# On Linux, `exec` folds the high-water RSS of the address space it replaces into the new program's `ru_maxrss`: a
# child forked (or vforked) from this Python process reports at least our own RSS, which grows with the CNF files read
# to verify models. GNU time forks the measured program from its own small process, so its `%M` is the program's
# peak alone; `wait4` (and a runner's self-reported `getrusage`) is the fallback where GNU time is missing.
@dataclass
class ProcResult:
    returncode: int
    stdout: str
    stderr: str
    wall_seconds: float
    peak_rss_kb: int
    timed_out: bool
    rss_exact: bool = False  # measured by GNU time: no RSS inherited from this process


def _detect_gnu_time() -> Optional[str]:
    if not sys.platform.startswith("linux"):
        return None
    path = shutil.which("time") or ("/usr/bin/time" if Path("/usr/bin/time").exists() else None)
    if path is None:
        return None
    try:
        probe = subprocess.run([path, "--version"], capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.SubprocessError):
        return None
    return path if "GNU" in (probe.stdout + probe.stderr) else None


GNU_TIME: Optional[str] = _detect_gnu_time()


def peak_rss(data: Dict[str, Any], res: ProcResult) -> int:
    """The exact external measure when there is one, else the runner's own report, else `wait4`'s."""
    if res.rss_exact:
        return res.peak_rss_kb
    return peak_rss(data, res)


def run_proc(cmd: Sequence[str], timeout_s: float) -> ProcResult:
    """Runs `cmd` in its own process group, enforces `timeout_s`, and measures the child's peak RSS."""
    out_f = tempfile.TemporaryFile(mode="w+b")
    err_f = tempfile.TemporaryFile(mode="w+b")
    rss_fd, rss_name = tempfile.mkstemp(prefix="rss-", suffix=".txt")
    os.close(rss_fd)
    rss_path = Path(rss_name)
    argv = list(cmd)
    if GNU_TIME is not None:
        if shutil.which(argv[0]) is None:  # as `Popen` raises without the wrapper
            raise FileNotFoundError(f"No such file or directory: {argv[0]!r}")
        argv = [GNU_TIME, "-q", "-f", "%M", "-o", str(rss_path), *argv]
    timed_out = [False]
    backstop: List[threading.Timer] = []
    t0 = time.perf_counter()
    try:
        proc = subprocess.Popen(
            argv,
            stdout=out_f,
            stderr=err_f,
            start_new_session=True,
        )

        def _kill_group() -> None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass

        def _kill() -> None:
            timed_out[0] = True
            if GNU_TIME is None:
                _kill_group()
                return
            # Kill the measured program alone, so that GNU time still writes its peak; the group goes 5 s later at
            # the latest (the backstop is armed first: `wait4` returns as soon as the program dies).
            backstop.append(threading.Timer(5.0, _kill_group))
            backstop[0].daemon = True
            backstop[0].start()
            try:
                children = Path(f"/proc/{proc.pid}/task/{proc.pid}/children").read_text().split()
            except OSError:
                children = []
            for child in children:
                try:
                    os.kill(int(child), signal.SIGKILL)
                except (ProcessLookupError, ValueError):
                    pass

        timer = threading.Timer(timeout_s, _kill)
        timer.daemon = True
        timer.start()
        try:
            _, status, rusage = os.wait4(proc.pid, 0)
        finally:
            timer.cancel()
            for t in backstop:
                t.cancel()
        wall = time.perf_counter() - t0
        _kill_group()  # descendants the program left behind
        rc = os.waitstatus_to_exitcode(status)
        # Prevent Popen.__del__ from warning about an unwaited child since os.wait4 already reaped it.
        proc.returncode = rc

        rss = int(rusage.ru_maxrss)
        if sys.platform == "darwin":
            rss //= 1024
        rss_exact = False
        if GNU_TIME is not None:
            lines = rss_path.read_text(encoding="utf-8", errors="replace").split()
            if lines and lines[-1].isdigit():
                rss, rss_exact = int(lines[-1]), True

        out_f.seek(0)
        err_f.seek(0)
        stdout = out_f.read().decode("utf-8", errors="replace")
        stderr = err_f.read().decode("utf-8", errors="replace")
        return ProcResult(
            returncode=rc,
            stdout=stdout,
            stderr=stderr,
            wall_seconds=wall,
            peak_rss_kb=rss,
            timed_out=timed_out[0],
            rss_exact=rss_exact,
        )
    finally:
        out_f.close()
        err_f.close()
        rss_path.unlink(missing_ok=True)


# ---------------------------------------------------------------------------
# Environment detection
# ---------------------------------------------------------------------------
def detect_oracle_python(override: Optional[str]) -> str:
    if override:
        return override
    opt = Path("/opt/oracles/bin/python")
    if opt.is_file() and os.access(opt, os.X_OK):
        return str(opt)
    venv = REPO_ROOT / ".venv" / "bin" / "python"
    if venv.is_file() and os.access(venv, os.X_OK):
        return str(venv)
    return sys.executable


def probe_python_module(python_exe: str, module_name: str) -> Optional[str]:
    code = (
        f"import {module_name} as m; "
        f"print(getattr(m, '__version__', 'installed'))"
    )
    res = subprocess.run([python_exe, "-c", code], capture_output=True, text=True)
    if res.returncode == 0:
        return res.stdout.strip().splitlines()[-1] if res.stdout.strip() else "installed"
    return None


def probe_binary_version(binary: str, args: Sequence[str] = ("--version",)) -> Optional[str]:
    path = shutil.which(binary)
    if not path:
        return None
    try:
        res = subprocess.run([path, *args], capture_output=True, text=True, timeout=5)
        text = (res.stdout + "\n" + res.stderr).strip()
        for line in text.splitlines():
            line = line.strip()
            if line:
                return line[:100]
        return path
    except Exception:
        return path


def system_info(oracle_python: str) -> Dict[str, str]:
    info: Dict[str, str] = {
        "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M UTC"),
        "platform": platform.platform(),
        "machine": platform.machine(),
        "cpu_count": str(os.cpu_count() or "?"),
        "python": oracle_python,
    }
    try:
        with open("/proc/cpuinfo", "r", encoding="utf-8") as fh:
            for line in fh:
                if line.startswith("model name"):
                    info["cpu"] = line.split(":", 1)[1].strip()
                    break
    except OSError:
        pass
    try:
        with open("/proc/meminfo", "r", encoding="utf-8") as fh:
            for line in fh:
                if line.startswith("MemTotal:"):
                    kb = int(line.split()[1])
                    info["memory"] = f"{kb / (1024 * 1024):.1f} GiB"
                    break
    except OSError:
        pass
    return info


# ---------------------------------------------------------------------------
# SAT certificate verification & solver wrappers
# ---------------------------------------------------------------------------
def parse_dimacs_clauses(cnf_path: Path) -> Tuple[int, List[List[int]]]:
    num_vars = 0
    clauses: List[List[int]] = []
    cur: List[int] = []
    with cnf_path.open("r", encoding="latin1") as fh:
        for line in fh:
            words = line.split()
            if not words or words[0].startswith("c"):
                continue
            if words[0].startswith("%"):
                break
            if words[0] == "p":
                num_vars = int(words[2])
                continue
            for w in words:
                lit = int(w)
                if lit == 0:
                    clauses.append(cur)
                    cur = []
                else:
                    cur.append(lit)
    if cur:
        clauses.append(cur)
    return num_vars, clauses


def verify_sat_model(cnf_path: Path, model_lits: Sequence[int]) -> Tuple[bool, str]:
    num_vars, clauses = parse_dimacs_clauses(cnf_path)
    assign: Dict[int, bool] = {}
    for lit in model_lits:
        if lit == 0:
            continue
        v = abs(lit)
        val = lit > 0
        if v in assign and assign[v] != val:
            return False, f"contradictory literal for var {v}"
        assign[v] = val
    for idx, clause in enumerate(clauses):
        if not any(assign.get(abs(l), False) == (l > 0) for l in clause):
            return False, f"clause {idx + 1} unsatisfied"
    if num_vars > 0 and not assign:
        return False, "empty model"
    return True, "ok"


def parse_v_lines(text: str) -> List[int]:
    lits: List[int] = []
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("v ") or s == "v":
            for tok in s.split()[1:]:
                val = int(tok)
                if val == 0:
                    break
                lits.append(val)
    return lits


def run_sat_once(tool: str, binary: str, cnf_path: Path, instance_id: str, timeout_s: float) -> Dict[str, Any]:
    with tempfile.TemporaryDirectory() as tmp:
        model_file = Path(tmp) / "model.txt"
        if tool == "logical":
            cmd = [binary, str(cnf_path), "--model-out", str(model_file), "--instance", instance_id]
            res = run_proc(cmd, timeout_s)
            if res.timed_out:
                return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
            if res.returncode != 0 or not res.stdout.strip():
                return {
                    "status": "error",
                    "answer": f"ERROR(rc={res.returncode})",
                    "seconds": res.wall_seconds,
                    "peak_rss_kb": res.peak_rss_kb,
                    "detail": (res.stdout + res.stderr).strip()[:300],
                }
            data = json.loads(res.stdout.strip().splitlines()[-1])
            ans = str(data["answer"])
            verified = True
            v_msg = "ok"
            if ans == "SAT":
                if not model_file.exists():
                    verified, v_msg = False, "missing model file"
                else:
                    lits = parse_v_lines(model_file.read_text(encoding="utf-8"))
                    verified, v_msg = verify_sat_model(cnf_path, lits)
            return {
                "status": "ok" if ans in ("SAT", "UNSAT") else "error",
                "answer": ans,
                "seconds": res.wall_seconds,  # process wall clock, as for the competitors
                "peak_rss_kb": peak_rss(data, res),
                "verified": verified,
                "verify_msg": v_msg,
                "extra": {k: data[k] for k in ("seconds", "solve_seconds", "vars", "clauses", "conflicts") if k in data},
            }

        if tool in ("kissat", "cadical"):
            cmd = [binary, str(cnf_path)]
            res = run_proc(cmd, timeout_s)
            if res.timed_out:
                return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
            ans = "UNKNOWN"
            if res.returncode == 20 or re.search(r"(?m)^s\s+UNSATISFIABLE\b", res.stdout):
                ans = "UNSAT"
            elif res.returncode == 10 or re.search(r"(?m)^s\s+SATISFIABLE\b", res.stdout):
                ans = "SAT"
            else:
                return {
                    "status": "error",
                    "answer": f"ERROR(rc={res.returncode})",
                    "seconds": res.wall_seconds,
                    "peak_rss_kb": res.peak_rss_kb,
                    "detail": (res.stderr or res.stdout).strip()[:300],
                }
            verified, v_msg = True, "ok"
            if ans == "SAT":
                lits = parse_v_lines(res.stdout)
                verified, v_msg = verify_sat_model(cnf_path, lits)
            return {
                "status": "ok",
                "answer": ans,
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "verified": verified,
                "verify_msg": v_msg,
            }

        if tool == "minisat":
            cmd = [binary, str(cnf_path), str(model_file)]
            res = run_proc(cmd, timeout_s)
            if res.timed_out:
                return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
            ans = "UNKNOWN"
            if res.returncode == 20 or re.search(r"(?m)^\s*(s\s+)?UNSATISFIABLE\s*$", res.stdout):
                ans = "UNSAT"
            elif res.returncode == 10 or re.search(r"(?m)^\s*(s\s+)?SATISFIABLE\s*$", res.stdout):
                ans = "SAT"
            else:
                return {
                    "status": "error",
                    "answer": f"ERROR(rc={res.returncode})",
                    "seconds": res.wall_seconds,
                    "peak_rss_kb": res.peak_rss_kb,
                    "detail": (res.stderr or res.stdout).strip()[:300],
                }
            verified, v_msg = True, "ok"
            if ans == "SAT":
                if not model_file.exists():
                    verified, v_msg = False, "missing minisat model file"
                else:
                    lines = model_file.read_text(encoding="utf-8").splitlines()
                    if not lines or lines[0].strip() != "SAT":
                        verified, v_msg = False, "unexpected minisat model header"
                    else:
                        lits = [int(t) for t in " ".join(lines[1:]).split() if int(t) != 0]
                        verified, v_msg = verify_sat_model(cnf_path, lits)
            return {
                "status": "ok",
                "answer": ans,
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "verified": verified,
                "verify_msg": v_msg,
            }

        raise ValueError(f"unknown sat tool {tool}")


# ---------------------------------------------------------------------------
# Graph runner wrappers
# ---------------------------------------------------------------------------
def run_graph_once(
    tool: str,
    runner_bin: str,
    oracle_python: str,
    graph_path: Path,
    algo: str,
    instance_id: str,
    timeout_s: float,
) -> Dict[str, Any]:
    if tool in ("logical", "boost", "lemon"):
        cmd = [runner_bin, str(graph_path), algo, "--instance", instance_id]
    else:
        cmd = [oracle_python, str(SCRIPT_DIR / "graph_competitor.py"), tool, str(graph_path), algo, "--instance", instance_id]

    res = run_proc(cmd, timeout_s)
    if res.timed_out:
        return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
    if res.returncode == 3:
        return {"status": "unsupported", "answer": "UNSUPPORTED", "seconds": 0.0, "peak_rss_kb": res.peak_rss_kb}
    if res.returncode != 0 or not res.stdout.strip():
        return {
            "status": "error",
            "answer": f"ERROR(rc={res.returncode})",
            "seconds": res.wall_seconds,
            "peak_rss_kb": res.peak_rss_kb,
            "detail": (res.stdout + res.stderr).strip()[:300],
        }
    data = json.loads(res.stdout.strip().splitlines()[-1])
    ans = str(data["answer"])
    if ans == "UNSUPPORTED":
        return {"status": "unsupported", "answer": "UNSUPPORTED", "seconds": 0.0, "peak_rss_kb": peak_rss(data, res)}
    return {
        "status": "ok" if not ans.startswith("ERROR:") else "error",
        "answer": ans,
        "seconds": float(data["seconds"]),
        "peak_rss_kb": peak_rss(data, res),
        "verified": True,
        "extra": {k: data[k] for k in ("load_seconds", "vertices", "edges") if k in data},
    }


# ---------------------------------------------------------------------------
# Prolog runner wrappers
# ---------------------------------------------------------------------------
def run_prolog_once(
    tool: str,
    binary: str,
    pl_path: Path,
    goal: str,
    instance_id: str,
    timeout_s: float,
) -> Dict[str, Any]:
    if tool == "logical":
        cmd = [binary, str(pl_path), goal, "--instance", instance_id]
        res = run_proc(cmd, timeout_s)
        if res.timed_out:
            return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
        if res.returncode != 0 or not res.stdout.strip():
            return {
                "status": "error",
                "answer": f"ERROR(rc={res.returncode})",
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "detail": (res.stdout + res.stderr).strip()[:300],
            }
        data = json.loads(res.stdout.strip().splitlines()[-1])
        ans = str(data["answer"])
        ok = ans.startswith("solutions=")
        return {
            "status": "ok" if ok else "error",
            "answer": ans,
            "seconds": float(data["seconds"]),
            "peak_rss_kb": peak_rss(data, res),
            "verified": ok,
            "extra": {k: data[k] for k in ("inferences", "consult_seconds", "first_solution") if k in data},
        }

    if tool == "swipl":
        swi_goal = (
            f"get_time(_T0), findall(1, ({goal}), _L), get_time(_T1), "
            f"length(_L, _N), _DT is _T1 - _T0, "
            f"format('PROLOG_RESULT solutions=~w seconds=~9f~n', [_N, _DT])"
        )
        cmd = [binary, "-q", "-s", str(pl_path), "-g", swi_goal, "-t", "halt"]
        res = run_proc(cmd, timeout_s)
        if res.timed_out:
            return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
        m = re.search(r"PROLOG_RESULT solutions=(\d+) seconds=([0-9.eE+-]+)", res.stdout)
        if res.returncode != 0 or not m:
            return {
                "status": "error",
                "answer": f"ERROR(rc={res.returncode})",
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "detail": (res.stderr or res.stdout).strip()[:300],
            }
        return {
            "status": "ok",
            "answer": f"solutions={m.group(1)}",
            "seconds": float(m.group(2)),
            "peak_rss_kb": res.peak_rss_kb,
            "verified": True,
            "extra": {"wall_seconds": round(res.wall_seconds, 9)},
        }

    raise ValueError(f"unknown prolog tool {tool}")


# ---------------------------------------------------------------------------
# Datalog runner wrappers
# ---------------------------------------------------------------------------
_SOUFFLE_CACHE: Dict[str, Optional[Path]] = {}


def souffle_compiled(binary: str, program: Path, timeout_s: float) -> Optional[Path]:
    """Compiles a Soufflé program to a native executable once (cached); None if compilation fails."""
    key = str(program)
    if key not in _SOUFFLE_CACHE:
        out_dir = SCRIPT_DIR / "results" / "souffle-bin"
        out_dir.mkdir(parents=True, exist_ok=True)
        exe = out_dir / program.stem
        res = run_proc([binary, "-o", str(exe), str(program)], max(timeout_s, 600.0))
        _SOUFFLE_CACHE[key] = exe if (res.returncode == 0 and exe.exists()) else None
    return _SOUFFLE_CACHE[key]


def run_datalog_once(
    tool: str,
    binary: str,
    oracle_python: str,
    item: Dict[str, Any],
    data_dir: Path,
    timeout_s: float,
    use_hash: bool,
) -> Dict[str, Any]:
    instance_id = str(item["id"])
    target_rel = str(item["target_relation"])

    if tool == "logical":
        cmd = [binary, str(data_dir / item["dl_path"]), "--instance", instance_id]
        if use_hash:
            cmd.append("--hash")
        res = run_proc(cmd, timeout_s)
        if res.timed_out:
            return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
        if res.returncode != 0 or not res.stdout.strip():
            return {
                "status": "error",
                "answer": f"ERROR(rc={res.returncode})",
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "detail": (res.stdout + res.stderr).strip()[:300],
            }
        data = json.loads(res.stdout.strip().splitlines()[-1])
        ans = str(data["answer"])
        return {
            "status": "ok" if ans.startswith("tuples=") else "error",
            "answer": ans,
            "seconds": res.wall_seconds,  # process wall clock, as for souffle
            "peak_rss_kb": peak_rss(data, res),
            "verified": ans.startswith("tuples="),
            "extra": {k: data[k] for k in ("seconds", "parse_seconds", "eval_seconds", "query_seconds", "total_facts") if k in data},
        }

    if tool in ("souffle", "souffle-compiled"):
        if tool == "souffle":  # the interpreter: parsing and planning the program are part of the run
            cmd = [binary, "-F", str(data_dir / item["facts_dir"]), str(data_dir / item["souffle_path"])]
        else:  # the program compiled to C++ once, outside the timing (Soufflé's fastest mode)
            exe = souffle_compiled(binary, data_dir / item["souffle_path"], timeout_s)
            if exe is None:
                return {"status": "error", "answer": "ERROR(compile)", "seconds": 0.0, "peak_rss_kb": 0}
            cmd = [str(exe), "-F", str(data_dir / item["facts_dir"])]
        res = run_proc(cmd, timeout_s)
        if res.timed_out:
            return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
        m = re.search(rf"^{re.escape(target_rel)}\s+(\d+)\s*$", res.stdout, flags=re.M)
        if res.returncode != 0 or not m:
            return {
                "status": "error",
                "answer": f"ERROR(rc={res.returncode})",
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "detail": (res.stderr or res.stdout).strip()[:300],
            }
        return {
            "status": "ok",
            "answer": f"tuples={m.group(1)}",
            "seconds": res.wall_seconds,
            "peak_rss_kb": res.peak_rss_kb,
            "verified": True,
        }

    if tool == "py-seminaive":
        cmd = [
            oracle_python,
            str(SCRIPT_DIR / "datalog_baseline.py"),
            str(item["kind"]),
            str(data_dir / item["facts_dir"]),
            "--instance",
            instance_id,
        ]
        if use_hash:
            cmd.append("--hash")
        res = run_proc(cmd, timeout_s)
        if res.timed_out:
            return {"status": "timeout", "answer": "TIMEOUT", "seconds": timeout_s, "peak_rss_kb": res.peak_rss_kb}
        if res.returncode != 0 or not res.stdout.strip():
            return {
                "status": "error",
                "answer": f"ERROR(rc={res.returncode})",
                "seconds": res.wall_seconds,
                "peak_rss_kb": res.peak_rss_kb,
                "detail": (res.stdout + res.stderr).strip()[:300],
            }
        data = json.loads(res.stdout.strip().splitlines()[-1])
        ans = str(data["answer"])
        return {
            "status": "ok" if ans.startswith("tuples=") else "error",
            "answer": ans,
            "seconds": float(data["seconds"]),
            "peak_rss_kb": peak_rss(data, res),
            "verified": ans.startswith("tuples="),
        }

    raise ValueError(f"unknown datalog tool {tool}")


def detect_minizinc(override: Optional[str] = None) -> Optional[str]:
    if override:
        return override
    found = shutil.which("minizinc")
    if found:
        return found
    local = Path.home() / ".local" / "opt" / "minizinc" / "bin" / "minizinc"
    if local.is_file() and os.access(local, os.X_OK):
        return str(local)
    return None


def detect_fzn_binary(mzn_bin: Optional[str], exe_name: str) -> Optional[str]:
    if mzn_bin:
        sibling = Path(mzn_bin).resolve().parent / exe_name
        if sibling.is_file() and os.access(sibling, os.X_OK):
            return str(sibling)
    return shutil.which(exe_name)


# ---------------------------------------------------------------------------
# CSP (MiniZinc / FlatZinc) flattening & solver wrappers
# ---------------------------------------------------------------------------
def detect_fzn_solve_kind(fzn_path: Path) -> str:
    """Inspects the trailing solve item of a .fzn file to determine 'minimize', 'maximize', or 'satisfy'."""
    with fzn_path.open("rb") as fh:
        fh.seek(0, os.SEEK_END)
        size = fh.tell()
        fh.seek(max(0, size - 4096))
        tail = fh.read().decode("utf-8", errors="ignore")
    m = re.search(r"(?m)^\s*solve\b[^;]*\b(minimize|maximize|satisfy)\b", tail)
    return m.group(1) if m else "satisfy"


def flatten_for_solver(
    mzn_bin: str,
    solver_spec: str,
    mzn_path: Path,
    data_path: Optional[Path],
    fzn_out: Path,
    ozn_out: Path,
    timeout_s: float = 120.0,
) -> Tuple[bool, str]:
    """Flattens a MiniZinc model+data once for a solver library (outside solver timing)."""
    fzn_out.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        mzn_bin,
        "-c",
        "--solver",
        solver_spec,
        "--output-mode",
        "dzn",
        "--output-objective",
        "--fzn",
        str(fzn_out),
        "--ozn",
        str(ozn_out),
        str(mzn_path),
    ]
    if data_path is not None:
        cmd.append(str(data_path))
    res = run_proc(cmd, timeout_s)
    if res.timed_out:
        return False, "flatten timeout"
    if res.returncode != 0 or not fzn_out.exists() or not ozn_out.exists():
        return False, (res.stderr or res.stdout).strip()[:240]
    return True, "ok"


def decode_fzn_output(
    mzn_bin: str,
    ozn_path: Path,
    raw_stdout: str,
    solve_kind: str,
) -> Tuple[str, Optional[int]]:
    """Decodes raw FlatZinc stdout via `minizinc --ozn-file` (outside timing)."""
    if "=====UNSATISFIABLE=====" in raw_stdout:
        return "UNSAT", None
    if "----------" not in raw_stdout:
        return "UNKNOWN", None
    parts = raw_stdout.split("----------")
    complete = "==========" in parts[-1]
    is_opt = solve_kind in ("minimize", "maximize")
    if not is_opt:
        return "SAT", None
    sample = parts[-2] + "\n----------\n"
    obj: Optional[int] = None
    try:
        dec = subprocess.run(
            [mzn_bin, "--ozn-file", str(ozn_path)],
            input=sample,
            capture_output=True,
            text=True,
            timeout=30.0,
        )
        if dec.returncode == 0:
            m = re.search(r"(?m)^_objective\s*=\s*(-?\d+)\s*;", dec.stdout)
            if m:
                obj = int(m.group(1))
    except Exception:
        pass
    return ("OPTIMAL" if complete else "SAT"), obj


def run_csp_once(
    tool: str,
    binary: str,
    mzn_bin: str,
    fzn_path: Path,
    ozn_path: Path,
    solve_kind: str,
    instance_id: str,
    timeout_s: float,
) -> Dict[str, Any]:
    is_opt = solve_kind in ("minimize", "maximize")
    timeout_ms = max(1, int(timeout_s * 1000))

    if tool == "logical":
        # Free search (-f): the variables of the model's search annotations first, under LogicAL's own heuristics,
        # as LogicAL's figures have always been measured; without -f it follows them as written (the FD class).
        cmd = [binary, "-f", "-t", str(timeout_ms), "--instance", instance_id]
        if is_opt:
            cmd.append("-a")
        cmd.append(str(fzn_path))
    elif tool == "gecode":
        cmd = [binary, "-p", "1", "-t", str(timeout_ms)]
        if is_opt:
            cmd.append("-a")
        cmd.append(str(fzn_path))
    elif tool == "chuffed":
        cmd = [binary, "-t", str(timeout_ms)]
        if is_opt:
            cmd.append("-a")
        cmd.append(str(fzn_path))
    elif tool == "cp-sat":
        cmd = [binary, "--threads=1", f"--time_limit={timeout_s:g}"]
        if is_opt:
            cmd.append("--display_all_solutions")
        cmd.append(str(fzn_path))
    else:
        raise ValueError(f"unknown csp tool {tool}")

    # Give the solver's own time limit a 5 s safety buffer before SIGKILL so incumbents flush cleanly.
    res = run_proc(cmd, timeout_s + 5.0)

    rss_kb = res.peak_rss_kb
    extra: Dict[str, Any] = {"solve_kind": solve_kind}
    logical_err: Optional[str] = None
    if tool == "logical" and res.stderr.strip():
        try:
            j = json.loads(res.stderr.strip().splitlines()[-1])
            rss_kb = int(j.get("peak_rss_kb", rss_kb))
            for k in ("seconds", "solve_seconds", "vars", "constraints", "nodes", "fails", "propagations"):
                if k in j:
                    extra[k] = j[k]
            if str(j.get("answer", "")).startswith("ERROR:"):
                logical_err = str(j["answer"])
        except Exception:
            pass

    if logical_err is not None:
        return {
            "status": "error",
            "answer": logical_err,
            "objective": None,
            "seconds": res.wall_seconds,
            "peak_rss_kb": rss_kb,
            "extra": extra,
        }

    if not res.timed_out and res.returncode != 0 and "----------" not in res.stdout and "UNSATISFIABLE" not in res.stdout:
        return {
            "status": "error",
            "answer": f"ERROR(rc={res.returncode})",
            "objective": None,
            "seconds": res.wall_seconds,
            "peak_rss_kb": rss_kb,
            "detail": (res.stderr or res.stdout).strip()[:300],
            "extra": extra,
        }

    fzn_st, obj = decode_fzn_output(mzn_bin, ozn_path, res.stdout, solve_kind)
    if fzn_st == "UNSAT":
        return {
            "status": "ok",
            "answer": "UNSAT",
            "objective": None,
            "seconds": res.wall_seconds,
            "peak_rss_kb": rss_kb,
            "verified": True,
            "extra": extra,
        }
    if is_opt:
        if fzn_st == "OPTIMAL" and obj is not None:
            return {
                "status": "ok",
                "answer": f"OPTIMAL({obj})",
                "objective": obj,
                "seconds": res.wall_seconds,
                "peak_rss_kb": rss_kb,
                "verified": True,
                "extra": extra,
            }
        if fzn_st == "SAT" and obj is not None:
            return {
                "status": "timeout",
                "answer": f"SAT({obj})",
                "objective": obj,
                "seconds": timeout_s,
                "peak_rss_kb": rss_kb,
                "verified": True,
                "extra": extra,
            }
        return {
            "status": "timeout",
            "answer": "TIMEOUT",
            "objective": None,
            "seconds": timeout_s,
            "peak_rss_kb": rss_kb,
            "verified": False,
            "extra": extra,
        }

    # Satisfaction instance
    if fzn_st == "SAT":
        return {
            "status": "ok",
            "answer": "SAT",
            "objective": None,
            "seconds": res.wall_seconds,
            "peak_rss_kb": rss_kb,
            "verified": True,
            "extra": extra,
        }
    return {
        "status": "timeout",
        "answer": "TIMEOUT",
        "objective": None,
        "seconds": timeout_s,
        "peak_rss_kb": rss_kb,
        "verified": False,
        "extra": extra,
    }


# ---------------------------------------------------------------------------
# Repetition aggregation & cross-tool agreement
# ---------------------------------------------------------------------------
def aggregate_runs(tool: str, domain: str, instance_id: str, runs: List[Dict[str, Any]]) -> Dict[str, Any]:
    if not runs:
        return {
            "domain": domain,
            "tool": tool,
            "instance": instance_id,
            "status": "error",
            "answer": "NO_RUNS",
            "seconds": 0.0,
            "peak_rss_kb": -1,
            "runs_seconds": [],
            "verified": False,
        }
    ok_runs = [r for r in runs if r["status"] == "ok"]
    if not ok_runs:
        last = runs[-1]
        rec_fail: Dict[str, Any] = {
            "domain": domain,
            "tool": tool,
            "instance": instance_id,
            "status": last["status"],
            "answer": last["answer"],
            "seconds": round(float(last["seconds"]), 9),
            "peak_rss_kb": int(last["peak_rss_kb"]),
            "runs_seconds": [round(float(r["seconds"]), 9) for r in runs],
            "verified": bool(last.get("verified", False)),
            "detail": last.get("detail", ""),
        }
        if "objective" in last:
            rec_fail["objective"] = last["objective"]
        if "extra" in last:
            rec_fail["extra"] = last["extra"]
        return rec_fail
    times = [float(r["seconds"]) for r in ok_runs]
    answers = {str(r["answer"]) for r in ok_runs}
    all_verified = all(bool(r.get("verified", True)) for r in ok_runs)
    consistent = len(answers) == 1
    first_ok = ok_runs[0]
    rec: Dict[str, Any] = {
        "domain": domain,
        "tool": tool,
        "instance": instance_id,
        "status": "ok" if (consistent and all_verified) else "error",
        "answer": next(iter(answers)) if consistent else f"NONDETERMINISTIC({sorted(answers)})",
        "seconds": round(statistics.median(times), 9),
        "peak_rss_kb": max(int(r["peak_rss_kb"]) for r in ok_runs),
        "runs_seconds": [round(t, 9) for t in times],
        "verified": consistent and all_verified,
    }
    if not all_verified:
        bad = [r.get("verify_msg", "verification failed") for r in ok_runs if not r.get("verified", True)]
        rec["detail"] = "; ".join(bad)
    if "objective" in first_ok:
        rec["objective"] = first_ok["objective"]
    if "extra" in first_ok:
        rec["extra"] = first_ok["extra"]
    return rec


def run_repeated(fn, repeats: int) -> List[Dict[str, Any]]:
    runs: List[Dict[str, Any]] = []
    for _ in range(repeats):
        r = fn()
        runs.append(r)
        # Do not waste repeats on timeouts, unsupported algorithms, or hard errors.
        if r["status"] != "ok":
            break
    return runs


def canonical_datalog_count(ans: str) -> str:
    return ans.split(",", 1)[0]


def check_agreement(domain: str, by_tool: Dict[str, Dict[str, Any]]) -> Tuple[bool, str]:
    for tool, r in by_tool.items():
        if r["status"] == "error" and not r.get("verified", True):
            detail = r.get("detail") or r["answer"]
            if r["answer"].startswith("NONDETERMINISTIC") or any(
                kw in detail for kw in ("unsatisfied", "contradictory", "empty model", "missing model", "minisat model")
            ):
                return False, f"BAD_CERT({tool}: {detail})"

    ok_recs = [r for r in by_tool.values() if r["status"] == "ok"]
    if not ok_recs:
        return True, "no-ok"

    if domain == "datalog":
        # Compare tuple counts across all tools (including Souffle, which prints counts only), AND compare full
        # FNV-1a hashes between tools that emitted hashes (logical and py-seminaive).
        counts = {canonical_datalog_count(r["answer"]) for r in ok_recs}
        if len(counts) > 1:
            detail = ", ".join(f"{t}={r['answer']}" for t, r in by_tool.items() if r["status"] == "ok")
            return False, f"DISAGREE({detail})"
        hashes = {r["answer"] for r in ok_recs if ",hash=" in r["answer"]}
        if len(hashes) > 1:
            detail = ", ".join(f"{t}={r['answer']}" for t, r in by_tool.items() if r["status"] == "ok" and ",hash=" in r["answer"])
            return False, f"HASH_MISMATCH({detail})"
        return True, "ok"

    if domain == "csp":
        solve_kind = "satisfy"
        for r in by_tool.values():
            sk = r.get("extra", {}).get("solve_kind")
            if sk:
                solve_kind = sk
                break
        unsats = [t for t, r in by_tool.items() if r["answer"] == "UNSAT"]
        sats = [t for t, r in by_tool.items() if r["answer"] == "SAT" or r["answer"].startswith(("SAT(", "OPTIMAL("))]
        if unsats and sats:
            detail = ", ".join(f"{t}={r['answer']}" for t, r in by_tool.items() if t in unsats or t in sats)
            return False, f"DISAGREE({detail})"
        opts = {
            t: int(r["objective"])
            for t, r in by_tool.items()
            if r["status"] == "ok" and r["answer"].startswith("OPTIMAL(") and r.get("objective") is not None
        }
        if len(set(opts.values())) > 1:
            detail = ", ".join(f"{t}={by_tool[t]['answer']}" for t in opts)
            return False, f"DISAGREE({detail})"
        if opts:
            opt_val = next(iter(opts.values()))
            for t, r in by_tool.items():
                if r["answer"].startswith("SAT(") and r.get("objective") is not None:
                    inc = int(r["objective"])
                    if (solve_kind == "minimize" and inc < opt_val) or (solve_kind == "maximize" and inc > opt_val):
                        return False, f"INCUMBENT_BETTER_THAN_OPT({t}={inc} vs opt={opt_val})"
        return True, "ok"

    answers = {r["answer"] for r in ok_recs}
    if len(answers) > 1:
        detail = ", ".join(f"{t}={r['answer']}" for t, r in by_tool.items() if r["status"] == "ok")
        return False, f"DISAGREE({detail})"
    return True, "ok"


# ---------------------------------------------------------------------------
# Domain runners
# ---------------------------------------------------------------------------
@dataclass
class DomainResult:
    domain: str
    tools: List[str]
    skipped_tools: Dict[str, str] = field(default_factory=dict)
    rows: List[Dict[str, Any]] = field(default_factory=list)
    records: List[Dict[str, Any]] = field(default_factory=list)
    disagreements: List[str] = field(default_factory=list)
    failures: List[str] = field(default_factory=list)


def run_sat_domain(args: argparse.Namespace, build_dir: Path, data_dir: Path) -> DomainResult:
    # The main suite (manifest.json) is the one reported; the held-out set validates tuning on families it never saw.
    sat_dir = data_dir / "sat"
    groups = {
        "main": ["manifest.json"],
        "holdout": ["manifest_holdout.json"],
        "competition": ["manifest_competition.json"],
        "all": ["manifest.json", "manifest_holdout.json", "manifest_competition.json"],
    }[args.sat_group]
    manifest = []
    for name in groups:
        manifest += json.loads((sat_dir / name).read_text(encoding="utf-8"))
    tools: List[Tuple[str, str]] = [("logical", str(build_dir / "sat_runner"))]
    skipped: Dict[str, str] = {}
    for name in ("kissat", "cadical", "minisat"):
        found = shutil.which(name)
        if found:
            tools.append((name, found))
        else:
            skipped[name] = "binary not found on PATH"

    res = DomainResult(domain="sat", tools=[t for t, _ in tools], skipped_tools=skipped)
    kept = 0
    for item in manifest:
        inst_id = item["id"]
        if args.match and args.match not in inst_id:
            continue
        if args.limit is not None and kept >= args.limit:
            break
        kept += 1
        cnf_path = data_dir / item["path"]
        by_tool: Dict[str, Dict[str, Any]] = {}
        for tname, tbin in tools:
            runs = run_repeated(
                lambda tn=tname, tb=tbin: run_sat_once(tn, tb, cnf_path, inst_id, args.timeout),
                args.repeats,
            )
            agg = aggregate_runs(tname, "sat", inst_id, runs)
            by_tool[tname] = agg
            res.records.append(agg)
            if agg["status"] in ("timeout", "error"):
                res.failures.append(f"[sat] {inst_id} / {tname}: {agg['answer']} {agg.get('detail', '')}".strip())

        ok, msg = check_agreement("sat", by_tool)
        if not ok:
            res.disagreements.append(f"[sat] {inst_id}: {msg}")
        res.rows.append({"instance": inst_id, "by_tool": by_tool, "agree": ok, "check": msg})
        print(f"  [sat] {inst_id:32s} " + "  ".join(f"{t}={fmt_cell(by_tool[t])}" for t, _ in tools) + f"  [{msg}]", flush=True)
    return res


def run_graph_domain(args: argparse.Namespace, build_dir: Path, data_dir: Path, oracle_python: str) -> DomainResult:
    groups = {
        "main": ["manifest.json"],
        "large": ["manifest_large.json"],
        "all": ["manifest.json", "manifest_large.json"],
    }[args.graph_group]
    manifest: List[Dict[str, Any]] = []
    for name in groups:
        manifest += json.loads((data_dir / "graphs" / name).read_text(encoding="utf-8"))
    runner_bin = str(build_dir / "graph_runner")
    tools: List[str] = ["logical"]
    binaries: Dict[str, str] = {"logical": runner_bin}
    skipped: Dict[str, str] = {}
    for tool, binary, reason in (
        ("boost", "graph_boost_runner",
         "graph_boost_runner not built (Boost Graph headers not found; install libboost-graph-dev)"),
        ("lemon", "graph_lemon_runner",
         "graph_lemon_runner not built (LEMON headers not found; install liblemon-dev)"),
    ):
        path = build_dir / binary
        if path.is_file() and os.access(path, os.X_OK):
            tools.append(tool)
            binaries[tool] = str(path)
        else:
            skipped[tool] = reason
    for mod in ("networkx", "igraph", "networkit"):
        ver = probe_python_module(oracle_python, mod)
        if ver is not None:
            tools.append(mod)
        else:
            skipped[mod] = f"not importable from {oracle_python}"

    res = DomainResult(domain="graph", tools=tools, skipped_tools=skipped)
    kept = 0
    stop = False
    for item in manifest:
        g_id = item["id"]
        g_path = data_dir / item["path"]
        for algo in item["algos"]:
            inst_id = f"{g_id}:{algo}"
            if args.match and args.match not in inst_id:
                continue
            if args.limit is not None and kept >= args.limit:
                stop = True
                break
            kept += 1
            by_tool: Dict[str, Dict[str, Any]] = {}
            for tname in tools:
                binary = binaries.get(tname, runner_bin)
                runs = run_repeated(
                    lambda tn=tname, tb=binary: run_graph_once(
                        tn, tb, oracle_python, g_path, algo, inst_id, args.timeout
                    ),
                    args.repeats,
                )
                agg = aggregate_runs(tname, "graph", inst_id, runs)
                by_tool[tname] = agg
                res.records.append(agg)
                if agg["status"] in ("timeout", "error"):
                    res.failures.append(f"[graph] {inst_id} / {tname}: {agg['answer']} {agg.get('detail', '')}".strip())

            ok, msg = check_agreement("graph", by_tool)
            if not ok:
                res.disagreements.append(f"[graph] {inst_id}: {msg}")
            res.rows.append({"instance": inst_id, "by_tool": by_tool, "agree": ok, "check": msg})
            print(f"  [graph] {inst_id:34s} " + "  ".join(f"{t}={fmt_cell(by_tool[t])}" for t in tools) + f"  [{msg}]", flush=True)
        if stop:
            break
    return res


def run_prolog_domain(args: argparse.Namespace, build_dir: Path, data_dir: Path) -> DomainResult:
    manifest = json.loads((data_dir / "prolog" / "manifest.json").read_text(encoding="utf-8"))
    tools: List[Tuple[str, str]] = [("logical", str(build_dir / "prolog_runner"))]
    skipped: Dict[str, str] = {}
    swipl_bin = shutil.which("swipl")
    if swipl_bin:
        tools.append(("swipl", swipl_bin))
    else:
        skipped["swipl"] = "binary not found on PATH"

    res = DomainResult(domain="prolog", tools=[t for t, _ in tools], skipped_tools=skipped)
    kept = 0
    for item in manifest:
        inst_id = item["id"]
        if args.match and args.match not in inst_id:
            continue
        if args.limit is not None and kept >= args.limit:
            break
        kept += 1
        pl_path = data_dir / item["path"]
        goal = item["goal"]
        verify_goal = item.get("verify_goal", goal)

        # 1. Verify solution counts on verify_goal across all available Prolog engines.
        verify_answers: Dict[str, str] = {}
        verify_ok = True
        verify_note = "ok"
        for tname, tbin in tools:
            vr = run_prolog_once(tname, tbin, pl_path, verify_goal, f"{inst_id}:verify", args.timeout)
            verify_answers[tname] = vr["answer"]
            if vr["status"] != "ok":
                verify_ok = False
                verify_note = f"VERIFY_FAIL({tname}:{vr['answer']})"
        if verify_ok and len(set(verify_answers.values())) > 1:
            verify_ok = False
            verify_note = "VERIFY_DISAGREE(" + ", ".join(f"{k}={v}" for k, v in verify_answers.items()) + ")"

        # 2. Timed runs on the calibrated benchmark goal.
        by_tool: Dict[str, Dict[str, Any]] = {}
        for tname, tbin in tools:
            runs = run_repeated(
                lambda tn=tname, tb=tbin: run_prolog_once(tn, tb, pl_path, goal, inst_id, args.timeout),
                args.repeats,
            )
            agg = aggregate_runs(tname, "prolog", inst_id, runs)
            agg["verify_goal"] = verify_goal
            agg["verify_answer"] = verify_answers.get(tname, "")
            by_tool[tname] = agg
            res.records.append(agg)
            if agg["status"] in ("timeout", "error"):
                res.failures.append(f"[prolog] {inst_id} / {tname}: {agg['answer']} {agg.get('detail', '')}".strip())

        ok, msg = check_agreement("prolog", by_tool)
        if not verify_ok:
            ok = False
            msg = verify_note
        if not ok:
            res.disagreements.append(f"[prolog] {inst_id}: {msg}")
        res.rows.append({"instance": inst_id, "by_tool": by_tool, "agree": ok, "check": msg})
        print(f"  [prolog] {inst_id:18s} " + "  ".join(f"{t}={fmt_cell(by_tool[t])}" for t, _ in tools) + f"  [{msg}]", flush=True)
    return res


def run_datalog_domain(args: argparse.Namespace, build_dir: Path, data_dir: Path, oracle_python: str) -> DomainResult:
    manifest = json.loads((data_dir / "datalog" / "manifest.json").read_text(encoding="utf-8"))
    tools: List[Tuple[str, str]] = [("logical", str(build_dir / "datalog_runner"))]
    skipped: Dict[str, str] = {}
    souffle_bin = shutil.which("souffle")
    if souffle_bin:
        tools.append(("souffle", souffle_bin))
        tools.append(("souffle-compiled", souffle_bin))
    else:
        skipped["souffle"] = "binary not found on PATH (using Python semi-naive baseline)"
    tools.append(("py-seminaive", oracle_python))

    res = DomainResult(domain="datalog", tools=[t for t, _ in tools], skipped_tools=skipped)
    kept = 0
    for item in manifest:
        inst_id = item["id"]
        if args.match and args.match not in inst_id:
            continue
        if args.limit is not None and kept >= args.limit:
            break
        kept += 1
        by_tool: Dict[str, Dict[str, Any]] = {}
        for tname, tbin in tools:
            runs = run_repeated(
                lambda tn=tname, tb=tbin: run_datalog_once(
                    tn, tb, oracle_python, item, data_dir, args.timeout, use_hash=True
                ),
                args.repeats,
            )
            agg = aggregate_runs(tname, "datalog", inst_id, runs)
            by_tool[tname] = agg
            res.records.append(agg)
            if agg["status"] in ("timeout", "error"):
                res.failures.append(f"[datalog] {inst_id} / {tname}: {agg['answer']} {agg.get('detail', '')}".strip())

        ok, msg = check_agreement("datalog", by_tool)
        if not ok:
            res.disagreements.append(f"[datalog] {inst_id}: {msg}")
        res.rows.append({"instance": inst_id, "by_tool": by_tool, "agree": ok, "check": msg})
        print(f"  [datalog] {inst_id:26s} " + "  ".join(f"{t}={fmt_cell(by_tool[t])}" for t, _ in tools) + f"  [{msg}]", flush=True)
    return res


def run_csp_domain(args: argparse.Namespace, build_dir: Path, data_dir: Path, mzn_bin: Optional[str]) -> DomainResult:
    manifest = json.loads((data_dir / "csp" / "manifest.json").read_text(encoding="utf-8"))
    logical_bin = str(build_dir / "csp_runner")
    logical_msc = str(REPO_ROOT / "share" / "minizinc" / "solvers" / "logical.msc")

    if not mzn_bin:
        return DomainResult(
            domain="csp",
            tools=["logical"],
            skipped_tools={"minizinc": "minizinc binary not found (required for flattening)"},
            failures=["[csp] minizinc binary not found on PATH or ~/.local/opt/minizinc/bin/minizinc"],
        )

    tools: List[Tuple[str, str, str]] = [("logical", logical_bin, logical_msc)]
    skipped: Dict[str, str] = {}
    for tname, exe_name, solver_spec in (
        ("gecode", "fzn-gecode", "gecode"),
        ("chuffed", "fzn-chuffed", "chuffed"),
        ("cp-sat", "fzn-cp-sat", "cp-sat"),
    ):
        found = detect_fzn_binary(mzn_bin, exe_name)
        if found:
            tools.append((tname, found, solver_spec))
        else:
            skipped[tname] = f"{exe_name} not found"

    fzn_cache = args.out_dir / "csp-fzn"
    res = DomainResult(domain="csp", tools=[t for t, _, _ in tools], skipped_tools=skipped)

    kept = 0
    for item in manifest:
        inst_id = str(item["id"])
        if args.match and args.match not in inst_id:
            continue
        if args.limit is not None and kept >= args.limit:
            break
        kept += 1
        mzn_path = data_dir / item["mzn_path"]
        data_path = (data_dir / item["data_path"]) if item.get("data_path") else None
        safe_id = inst_id.replace("/", "__")

        # 1. Flatten once per solver library (excluded from solver timings for every tool alike).
        flattened: Dict[str, Tuple[Optional[Path], Optional[Path], str, str]] = {}
        for tname, _, solver_spec in tools:
            fzn_out = fzn_cache / tname / f"{safe_id}.fzn"
            ozn_out = fzn_cache / tname / f"{safe_id}.ozn"
            ok_f, msg_f = flatten_for_solver(mzn_bin, solver_spec, mzn_path, data_path, fzn_out, ozn_out)
            if ok_f:
                sk = detect_fzn_solve_kind(fzn_out)
                flattened[tname] = (fzn_out, ozn_out, sk, "ok")
            else:
                flattened[tname] = (None, None, "satisfy", msg_f)

        # 2. Time each FlatZinc solver directly on its pre-flattened .fzn file.
        by_tool: Dict[str, Dict[str, Any]] = {}
        for tname, tbin, _ in tools:
            fzn_out, ozn_out, sk, fmsg = flattened[tname]
            if fzn_out is None or ozn_out is None:
                agg = {
                    "domain": "csp",
                    "tool": tname,
                    "instance": inst_id,
                    "status": "error",
                    "answer": "ERROR(flatten)",
                    "objective": None,
                    "seconds": 0.0,
                    "peak_rss_kb": -1,
                    "runs_seconds": [],
                    "verified": False,
                    "detail": fmsg,
                    "extra": {"solve_kind": sk},
                }
            else:
                runs = run_repeated(
                    lambda tn=tname, tb=tbin, fp=fzn_out, op=ozn_out, k=sk: run_csp_once(
                        tn, tb, mzn_bin, fp, op, k, inst_id, args.timeout
                    ),
                    args.repeats,
                )
                agg = aggregate_runs(tname, "csp", inst_id, runs)
            by_tool[tname] = agg
            res.records.append(agg)
            if agg["status"] in ("timeout", "error"):
                res.failures.append(f"[csp] {inst_id} / {tname}: {agg['answer']} {agg.get('detail', '')}".strip())

        ok, msg = check_agreement("csp", by_tool)
        if not ok:
            res.disagreements.append(f"[csp] {inst_id}: {msg}")
        res.rows.append({"instance": inst_id, "by_tool": by_tool, "agree": ok, "check": msg})
        print(f"  [csp] {inst_id:34s} " + "  ".join(f"{t}={fmt_cell(by_tool[t])}" for t, _, _ in tools) + f"  [{msg}]", flush=True)
    return res


# ---------------------------------------------------------------------------
# Formatting & Markdown report generation
# ---------------------------------------------------------------------------
def fmt_time(sec: float) -> str:
    if sec < 0.001:
        return f"{sec * 1e6:.0f} us"
    if sec < 1.0:
        return f"{sec * 1e3:.2f} ms"
    return f"{sec:.3f} s"


def fmt_cell(rec: Dict[str, Any]) -> str:
    st = rec["status"]
    if st == "timeout":
        ans = str(rec.get("answer", ""))
        if ans.startswith("SAT(") and ans.endswith(")"):
            return f"T/O ({ans[4:-1]})"
        return "TIMEOUT"
    if st == "unsupported":
        return "—"
    if st != "ok":
        return "ERROR"
    return fmt_time(float(rec["seconds"]))


def ratio_vs_best(by_tool: Dict[str, Dict[str, Any]], competitors: Sequence[str]) -> Optional[float]:
    lrec = by_tool.get("logical")
    if not lrec or lrec["status"] != "ok":
        return None
    comp_times = [float(by_tool[c]["seconds"]) for c in competitors if c in by_tool and by_tool[c]["status"] == "ok"]
    if not comp_times:
        return None
    best = min(comp_times)
    if best <= 0.0:
        return None
    return float(lrec["seconds"]) / best


def geomean(vals: Sequence[float]) -> Optional[float]:
    pos = [v for v in vals if v > 0.0]
    if not pos:
        return None
    return math.exp(sum(math.log(v) for v in pos) / len(pos))


def write_report(
    report_path: Path,
    results: Sequence[DomainResult],
    env: Dict[str, str],
    tool_versions: Dict[str, str],
    args: argparse.Namespace,
) -> None:
    lines: List[str] = []
    lines.append("# LogicAL Head-to-Head Benchmark Report\n")
    lines.append(f"- **Date:** {env.get('date', '')}")
    lines.append(f"- **Host:** {env.get('platform', '')} ({env.get('cpu', env.get('machine', ''))}, {env.get('cpu_count', '?')} CPUs, {env.get('memory', '?')})")
    lines.append(
        f"- **Settings:** timeout = {args.timeout:g} s, repetitions = {args.repeats} (median), "
        f"smoke = {args.smoke}, sat-group = {args.sat_group}, graph-group = {args.graph_group}"
    )
    if tool_versions:
        lines.append("- **Detected tools:**")
        for k, v in sorted(tool_versions.items()):
            lines.append(f"  - `{k}`: {v}")
    lines.append("")

    # Summary table
    lines.append("## Summary\n")
    lines.append("| Domain | Instances | LogicAL solved | Competitors | Geomean (LogicAL / best) | Disagreements | Timeouts/Errors |")
    lines.append("| --- | ---: | ---: | --- | ---: | ---: | ---: |")
    for dr in results:
        n_inst = len(dr.rows)
        l_ok = sum(1 for row in dr.rows if row["by_tool"]["logical"]["status"] == "ok")
        comps = [t for t in dr.tools if t != "logical"]
        ratios = [r for row in dr.rows if (r := ratio_vs_best(row["by_tool"], comps)) is not None]
        gm = geomean(ratios)
        gm_str = f"{gm:.2f}x" if gm is not None else "—"
        comp_str = ", ".join(comps) if comps else "*(none available)*"
        lines.append(
            f"| {dr.domain} | {n_inst} | {l_ok}/{n_inst} | {comp_str} | {gm_str} | {len(dr.disagreements)} | {len(dr.failures)} |"
        )
    lines.append("")

    # Per-domain tables
    titles = {
        "sat": "Satisfiability (SAT)",
        "graph": "Graphs (SNAP)",
        "prolog": "Prolog (van Roy / SWI bench)",
        "datalog": "Datalog (SNAP + Soufflé)",
        "csp": "Constraints (MiniZinc Challenge 2022–2025)",
    }
    for dr in results:
        lines.append(f"## {titles.get(dr.domain, dr.domain)}\n")
        if dr.domain == "csp":
            lines.append(
                "Flattening (`minizinc -c`) is excluded for every solver alike: each model is flattened once per "
                "solver library, then each FlatZinc executable is timed on its `.fzn`. `gecode` (`-p 1`) and `cp-sat` "
                "(`--threads=1`) run single-threaded. `T/O (<obj>)` records the best incumbent objective found before "
                "the timeout.\n"
            )
        if dr.skipped_tools:
            lines.append("**Skipped competitors:** " + "; ".join(f"`{k}` ({v})" for k, v in dr.skipped_tools.items()) + "\n")
        comps = [t for t in dr.tools if t != "logical"]
        header = ["Instance", "Answer"] + dr.tools + ["LogicAL / best", "Peak RSS (LogicAL)", "Check"]
        align = ["---", "---"] + ["---:" for _ in dr.tools] + ["---:", "---:", "---"]
        lines.append("| " + " | ".join(header) + " |")
        lines.append("| " + " | ".join(align) + " |")
        for row in dr.rows:
            bt = row["by_tool"]
            lrec = bt["logical"]
            ans = lrec["answer"]
            if dr.domain == "csp":
                # Prefer a proven answer from any solver for the reference Answer column.
                for t in dr.tools:
                    if bt[t]["status"] == "ok":
                        ans = bt[t]["answer"]
                        break
            if len(ans) > 28:
                ans = ans.split(",", 1)[0]
            cells = [f"`{row['instance']}`", f"`{ans}`"]
            for t in dr.tools:
                cells.append(fmt_cell(bt[t]))
            ratio = ratio_vs_best(bt, comps)
            cells.append(f"{ratio:.2f}x" if ratio is not None else "—")
            rss = int(lrec.get("peak_rss_kb", -1))
            cells.append(f"{rss / 1024:.1f} MiB" if rss >= 0 else "—")
            cells.append("ok" if row["agree"] else f"**{row['check']}**")
            lines.append("| " + " | ".join(cells) + " |")
        lines.append("")

    # Failures / Timeouts / Disagreements section
    all_disagree = [d for dr in results for d in dr.disagreements]
    all_fail = [f for dr in results for f in dr.failures]
    lines.append("## Failures, Timeouts, and Disagreements\n")
    if not all_disagree and not all_fail:
        lines.append("None — every run completed within the timeout and all tool answers/certificates agreed.\n")
    else:
        if all_disagree:
            lines.append("### Disagreements / Verification Failures\n")
            for item in all_disagree:
                lines.append(f"- {item}")
            lines.append("")
        if all_fail:
            lines.append("### Timeouts and Errors\n")
            for item in all_fail:
                lines.append(f"- {item}")
            lines.append("")

    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text("\n".join(lines), encoding="utf-8")


# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------
def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--domains", default="all", help="Comma-separated subset of sat,graph,prolog,datalog,csp or 'all'")
    ap.add_argument("--timeout", type=float, default=60.0, help="Per-instance timeout in seconds (default: 60)")
    ap.add_argument("--repeats", type=int, default=None, help="Repetitions per instance, median taken (default: 3, or 1 with --smoke)")
    ap.add_argument("--build-dir", type=Path, default=REPO_ROOT / "build" / "compete" / "compete", help="Directory containing *_runner executables")
    ap.add_argument("--data-dir", type=Path, default=None, help="Dataset directory (default: benchmarks/compete/data)")
    ap.add_argument("--out-dir", type=Path, default=SCRIPT_DIR / "results", help="Output directory for *.jsonl")
    ap.add_argument("--report", type=Path, default=SCRIPT_DIR / "report.md", help="Output Markdown report path")
    ap.add_argument("--python", default=None, help="Python executable for graph/datalog competitors (auto-detects /opt/oracles/bin/python)")
    ap.add_argument("--minizinc", default=None, help="Path to minizinc binary for the csp domain")
    ap.add_argument("--sat-group", choices=("main", "holdout", "competition", "all"), default="main",
                    help="SAT manifest group to run (default: main)")
    ap.add_argument("--graph-group", choices=("main", "large", "all"), default="main",
                    help="Graph manifest group to run (default: main)")
    ap.add_argument("--match", default=None, help="Run only instances whose id contains this substring")
    ap.add_argument("--limit", type=int, default=None, help="Run at most this many instances (graph tasks count per algorithm)")
    ap.add_argument("--smoke", action="store_true", help="Generate and run tiny offline smoke inputs (default repeats=1)")
    args = ap.parse_args()

    if args.repeats is None:
        args.repeats = 1 if args.smoke else 3

    oracle_python = detect_oracle_python(args.python)
    mzn_bin = detect_minizinc(args.minizinc)
    all_domains = ["sat", "graph", "prolog", "datalog", "csp"]
    domains = all_domains if args.domains == "all" else [d.strip() for d in args.domains.split(",") if d.strip()]
    for d in domains:
        if d not in all_domains:
            ap.error(f"unknown domain {d!r}")

    # Verify required LogicAL runners exist before launching.
    runner_map = {
        "sat": "sat_runner",
        "graph": "graph_runner",
        "prolog": "prolog_runner",
        "datalog": "datalog_runner",
        "csp": "csp_runner",
    }
    for d in domains:
        rb = args.build_dir / runner_map[d]
        if not rb.is_file() or not os.access(rb, os.X_OK):
            print(f"run.py: missing LogicAL runner {rb} (run `make compete-build` first)", file=sys.stderr)
            return 2

    tmp_smoke_dir: Optional[tempfile.TemporaryDirectory[str]] = None
    if args.data_dir is not None:
        data_dir = args.data_dir
    elif args.smoke:
        tmp_smoke_dir = tempfile.TemporaryDirectory(prefix="logical_compete_smoke_")
        data_dir = Path(tmp_smoke_dir.name)
        subprocess.run(
            [sys.executable, str(SCRIPT_DIR / "prepare_data.py"), "--smoke", "--data-dir", str(data_dir)],
            check=True,
        )
    else:
        data_dir = SCRIPT_DIR / "data"

    try:
        # Collect tool versions for the report header.
        tool_versions: Dict[str, str] = {"logical": f"runners in {args.build_dir}"}
        for b, flag in (("kissat", ("--version",)), ("cadical", ("--version",)), ("minisat", ("--help",)),
                        ("swipl", ("--version",)), ("souffle", ("--version",))):
            ver = probe_binary_version(b, flag)
            if ver:
                tool_versions[b] = ver
        for mod in ("networkx", "igraph", "networkit"):
            ver = probe_python_module(oracle_python, mod)
            if ver:
                tool_versions[mod] = f"{ver} ({oracle_python})"
        if (args.build_dir / "graph_boost_runner").is_file():
            tool_versions["boost"] = "Boost.Graph (graph_boost_runner)"
        if (args.build_dir / "graph_lemon_runner").is_file():
            tool_versions["lemon"] = "LEMON (graph_lemon_runner)"
        if mzn_bin:
            ver = probe_binary_version(mzn_bin, ("--version",))
            if ver:
                tool_versions["minizinc"] = ver
            for label, exe, flag in (
                ("gecode", "fzn-gecode", ("--help",)),
                ("chuffed", "fzn-chuffed", ("--help",)),
                ("cp-sat", "fzn-cp-sat", ("--version",)),
            ):
                bpath = detect_fzn_binary(mzn_bin, exe)
                if bpath:
                    note = " (1 thread)" if label in ("gecode", "cp-sat") else ""
                    tool_versions[label] = f"{bpath}{note}"

        env = system_info(oracle_python)
        args.out_dir.mkdir(parents=True, exist_ok=True)
        results: List[DomainResult] = []

        for d in domains:
            print(f"==> Domain: {d} (timeout={args.timeout:g}s, repeats={args.repeats})", flush=True)
            if d == "sat":
                dr = run_sat_domain(args, args.build_dir, data_dir)
            elif d == "graph":
                dr = run_graph_domain(args, args.build_dir, data_dir, oracle_python)
            elif d == "prolog":
                dr = run_prolog_domain(args, args.build_dir, data_dir)
            elif d == "datalog":
                dr = run_datalog_domain(args, args.build_dir, data_dir, oracle_python)
            else:
                dr = run_csp_domain(args, args.build_dir, data_dir, mzn_bin)
            results.append(dr)

            jsonl_path = args.out_dir / f"{d}.jsonl"
            with jsonl_path.open("w", encoding="utf-8") as fh:
                for rec in dr.records:
                    fh.write(json.dumps(rec) + "\n")
            print(f"    wrote {jsonl_path} ({len(dr.records)} records)", flush=True)

        write_report(args.report, results, env, tool_versions, args)
        print(f"==> Wrote report: {args.report}", flush=True)

        total_disagree = sum(len(dr.disagreements) for dr in results)
        if total_disagree > 0:
            print(f"run.py: FAILED with {total_disagree} answer/certificate disagreement(s)", file=sys.stderr)
            return 1
        return 0
    finally:
        if tmp_smoke_dir is not None:
            tmp_smoke_dir.cleanup()


if __name__ == "__main__":
    raise SystemExit(main())

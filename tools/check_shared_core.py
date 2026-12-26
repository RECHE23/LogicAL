#!/usr/bin/env python3
"""Checks that the core headers LogicAL shares with AlgebraicAL keep the same code.

usage: tools/check_shared_core.py [OTHER]
OTHER is AlgebraicAL's include/algebraical/core directory, or a URL prefix for its files; by default, the files of
AlgebraicAL's main branch on GitHub. Each project keeps its own copy, so neither depends on the other. Comments,
whitespace and the project's name are ignored: the documentation speaks of each library's own uses.
Exits 1 and prints the difference when the code has drifted apart.
"""
import difflib
import os
import re
import sys
import urllib.request

SHARED = ("random.hpp", "freeze.hpp")
HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "include", "logical", "core")
OTHER = sys.argv[1] if len(sys.argv) > 1 else (
    "https://raw.githubusercontent.com/RECHE23/AlgebraicAL/main/include/algebraical/core")
# A string or character literal (kept whole) or a comment (dropped).
LEXEME = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', re.S)


def read(base, name):
    if re.match(r"https?://", base):
        with urllib.request.urlopen(f"{base}/{name}", timeout=30) as response:
            return response.read().decode("utf-8")
    with open(os.path.join(base, name), encoding="utf-8") as handle:
        return handle.read()


def code(text, project):
    """The lines of code without comments, blank lines or the project's name."""
    bare = LEXEME.sub(lambda m: "" if m.group().startswith("/") else m.group(), text)
    lines = (re.sub(project, "PROJECT", " ".join(line.split()), flags=re.I) for line in bare.splitlines())
    return [line for line in lines if line]


drifted = False
for name in SHARED:
    mine = code(read(HERE, name), "logical")
    theirs = code(read(OTHER, name), "algebraical")
    if mine != theirs:
        drifted = True
        print(f"check_shared_core: {name} differs from AlgebraicAL's copy")
        sys.stdout.writelines(f"{d}\n" for d in difflib.unified_diff(mine, theirs, "LogicAL", "AlgebraicAL", lineterm=""))
    else:
        print(f"check_shared_core: {name} matches AlgebraicAL's copy ({len(mine)} lines of code)")
sys.exit(1 if drifted else 0)

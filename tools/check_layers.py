#!/usr/bin/env python3
"""Checks that the headers include only the layers below their own, as docs/design.md draws them.

usage: tools/check_layers.py
Each directory of include/logical/ is a layer; a header may include its own layer, the layers LAYERS lists for it,
and the standard library. The top-level headers (logical.hpp, version.hpp) may include anything. A new layer must be
added to LAYERS, and to the drawing in docs/design.md. Exits 1 and names each include that crosses the drawing.
"""
import os
import re
import sys

# docs/design.md, "Layers": what each layer stands on (directly or not).
LAYERS = {
    "core": set(),
    "sets": {"core"},
    "logic": {"core"},
    "sat": {"core"},
    "graph": {"core"},
    "asp": {"sat", "graph", "core"},
    "csp": {"graph", "core"},
}
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "include", "logical")
INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')


def layer_of(path, quote, header_dir):
    """The layer an include names, or None for the standard library and the top level."""
    if quote == "<":
        if not path.startswith("logical/"):
            return None
        parts = path.split("/")[1:]
    else:
        parts = os.path.normpath(os.path.join(header_dir, path)).split(os.sep)
    return parts[0] if len(parts) > 1 else None


def main():
    found = sorted(d for d in os.listdir(ROOT) if os.path.isdir(os.path.join(ROOT, d)))
    unknown = [d for d in found if d not in LAYERS]
    errors = [f"include/logical/{d}/: a layer that tools/check_layers.py does not know (add it to LAYERS)" for d in unknown]
    for layer in found:
        if layer in unknown:
            continue
        for name in sorted(os.listdir(os.path.join(ROOT, layer))):
            if not name.endswith(".hpp"):
                continue
            with open(os.path.join(ROOT, layer, name), encoding="utf-8") as f:
                for number, line in enumerate(f, 1):
                    m = INCLUDE.match(line)
                    if not m:
                        continue
                    target = layer_of(m.group(2), m.group(1), layer)
                    if target is not None and target != layer and target not in LAYERS[layer]:
                        errors.append(f"include/logical/{layer}/{name}:{number}: {layer} includes {m.group(2)} "
                                      f"(layer {target}), which docs/design.md does not put below it")
    for e in errors:
        print("check-layers:", e)
    if errors:
        return 1
    print(f"check-layers: {len(found)} layers, every include below its own layer")
    return 0


if __name__ == "__main__":
    sys.exit(main())

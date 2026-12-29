r"""LogicAL — discrete and logical problems, exposed to Python.

LogicAL is a header-only C++20 library whose every algorithm also runs during compilation: satisfiability (CDCL),
graphs, finite sets and relations, first-order terms and resolution, finite-domain constraints, and answer set
programming. This package
carries the headers (:func:`get_include`) and the compiled extension, ``logical._logical``, under six modules:

* :mod:`logical.sat` — the CDCL solver (PySAT's interface), DIMACS, cardinality encodings;
* :mod:`logical.graph` — traversals, paths, flows, matchings, colourings, cliques… (networkx's names and inputs);
* :mod:`logical.sets` — relations and their closures, partial orders, counting and enumerating;
* :mod:`logical.csp` — finite-domain constraint models (operators on variables), search, optimisation;
* :mod:`logical.logic` — Prolog, unification, Datalog, propositional formulas and their CNF;
* :mod:`logical.asp` — answer set programming (ASP): stable models, optimisation and grounding.

    import logical
    logical.__version__      # the package's version, the extension's too
    logical.get_include()    # the directory to add to a C++ include path
    logical.sat.solve([[1, 2], [-1]])   # [-1, 2]; the modules load on first use

Every exception LogicAL raises is an :class:`error`, and the built-in type that names its kind (``ValueError``,
``IndexError``, ...) as before, so that either handler takes it; only ``MemoryError`` passes as it is.
"""
import os as _os

from logical import _errors as _errors  # its classes: logical.error and a built-in type each
from logical import _logical
from logical._logical import error

__all__ = ["error", "get_include", "__version__"]

__version__ = "2026.12.6"

if _logical.version() != __version__:  # pragma: no cover - a stale in-place build
    raise ImportError(f"logical: the extension was built as {_logical.version()}, the package is {__version__}: "
                      "rebuild it (make python)")


_SUBMODULES = ("sat", "graph", "sets", "csp", "logic", "asp")


def __getattr__(name):
    """Loads logical.sat, logical.graph, logical.sets, logical.csp, logical.logic and logical.asp on first use, so that ``import logical`` stays light."""
    if name in _SUBMODULES:
        import importlib  # pylint: disable=import-outside-toplevel

        return importlib.import_module(f"logical.{name}")
    raise AttributeError(f"module 'logical' has no attribute {name!r}")


def __dir__():
    """The module's names, the submodules loaded on first use included."""
    return sorted(set(globals()) | set(_SUBMODULES))


def get_include():
    """Return the directory to add to a C++ include path for LogicAL's headers.

    ``#include <logical/logical.hpp>`` resolves against it. LogicAL is header-only and shipped inside the installed
    package, so a project can compile against it located through its Python install; it needs no other include
    path.

    Returns:
        str: The absolute path of LogicAL's include directory.
    """
    here = _os.path.dirname(_os.path.abspath(__file__))
    packaged = _os.path.join(here, "include")
    if _os.path.isdir(_os.path.join(packaged, "logical")):
        return packaged
    return _os.path.normpath(_os.path.join(here, _os.pardir, _os.pardir, "include"))

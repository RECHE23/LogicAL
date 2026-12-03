r"""LogicAL — discrete and logical problems, exposed to Python.

LogicAL is a header-only C++20 library whose every algorithm also runs during compilation: satisfiability (CDCL),
graphs, finite sets and relations, first-order terms and resolution, and finite-domain constraints. This package
carries the headers (:func:`get_include`) and the compiled extension, ``logical._logical``; the layers gain their
Python functions as they are bound.

    import logical
    logical.__version__      # the package's version, the extension's too
    logical.get_include()    # the directory to add to a C++ include path

A failure inside the extension raises :class:`error`.
"""
import os as _os

from logical import _logical
from logical._logical import error

__all__ = ["error", "get_include", "__version__"]

__version__ = "2026.12.0"

if _logical.version() != __version__:  # pragma: no cover - a stale in-place build
    raise ImportError(f"logical: the extension was built as {_logical.version()}, the package is {__version__}: "
                      "rebuild it (make python)")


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

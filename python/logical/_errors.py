"""The library's exceptions beside :class:`logical.error`.

Each class is a ``logical.error`` and the built-in type of its name, so that ``except logical.error`` takes everything
LogicAL raises while ``except ValueError`` still takes what it took. The extension raises them in place of the built-in
types once this module is imported, which ``import logical`` does. ``MemoryError`` passes as it is.
"""

import builtins as _builtins

from logical import _logical
from logical._logical import error

__all__ = ["ValueError", "TypeError", "IndexError", "KeyError", "OverflowError", "RuntimeError"]


class ValueError(error, _builtins.ValueError):
    """An argument outside what the function takes, or a size past a limit."""


class TypeError(error, _builtins.TypeError):
    """An argument of the wrong type."""


class IndexError(error, _builtins.IndexError):
    """An index past its sequence."""


class KeyError(error, _builtins.KeyError):
    """A key the mapping does not hold."""


class OverflowError(error, _builtins.OverflowError):
    """A result its type cannot hold."""


class RuntimeError(error, _builtins.RuntimeError):
    """A call out of order, or a failure no argument explains."""


_logical.set_error_types(ValueError, TypeError, IndexError, KeyError, OverflowError, RuntimeError)

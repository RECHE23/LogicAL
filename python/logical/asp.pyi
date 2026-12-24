from collections.abc import Iterator
from typing import NamedTuple

__all__ = ["ParseError", "GroundingError", "Stats", "Optimum", "Solver", "answer_sets", "optimum"]

class ParseError(SyntaxError):
    @property
    def line(self) -> int | None: ...
    @property
    def column(self) -> int | None: ...

class GroundingError(RuntimeError): ...

class Stats(NamedTuple):
    answers: int
    models: int
    loop_nogoods: int
    cores: int
    conflicts: int
    decisions: int

class Optimum(NamedTuple):
    answer: frozenset[str]
    costs: tuple[int, ...]
    priorities: tuple[int, ...]
    optimal: bool

class Solver:
    def __init__(self, text: str, *, max_size: int = 1 << 23) -> None: ...
    def answer_sets(self, *, limit: int | None = None,
                    max_conflicts: int | None = None) -> Iterator[frozenset[str]]: ...
    def optimum(self, *, strategy: str = "linear", max_conflicts: int | None = None) -> Optimum | None: ...
    @property
    def stats(self) -> Stats: ...

def answer_sets(text: str, *, max_size: int = 1 << 23, limit: int | None = None,
                max_conflicts: int | None = None) -> list[frozenset[str]]: ...
def optimum(text: str, *, max_size: int = 1 << 23, strategy: str = "linear",
            max_conflicts: int | None = None) -> Optimum | None: ...

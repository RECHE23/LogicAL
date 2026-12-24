from types import ModuleType

from logical._logical import error as error

__all__ = ["error", "get_include", "__version__"]

__version__: str
sat: ModuleType
graph: ModuleType
sets: ModuleType
csp: ModuleType
logic: ModuleType
asp: ModuleType

def get_include() -> str: ...

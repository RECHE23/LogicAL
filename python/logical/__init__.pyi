from logical._logical import error as error

__all__ = ["error", "get_include", "__version__"]

__version__: str

def get_include() -> str: ...

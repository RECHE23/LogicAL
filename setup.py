# Builds the abi3 C++ extension of the LogicAL Python binding. Run from the repository root (the sdist and wheel
# build entry); the metadata lives in pyproject.toml. LogicAL is header-only (its headers in include/) and a leaf: it
# depends on nothing beyond the C++ standard library.
import os
import shutil
import sys
import sysconfig
import tomllib

from setuptools import Extension, setup
from setuptools.command.build_py import build_py

try:  # setuptools >= 70.1 vendors bdist_wheel; older installs get it from wheel
    from setuptools.command.bdist_wheel import bdist_wheel
except ImportError:  # pragma: no cover
    from wheel.bdist_wheel import bdist_wheel

HERE = os.path.dirname(os.path.abspath(__file__))


def _sciforge_include():
    """SciForge's binding headers: an explicit SCIFORGE_INCLUDE, then a sibling checkout (local work wins over a
    possibly stale installed package), then the sciforge-build package."""
    header = os.path.join("sciforge", "binding", "error.hpp")
    env = os.environ.get("SCIFORGE_INCLUDE")
    if env and os.path.exists(os.path.join(env, header)):
        return env
    sibling = os.path.join(HERE, "..", "sciforge", "include")
    if os.path.exists(os.path.join(sibling, header)):
        return sibling
    try:
        import sciforge_build
    except ImportError:
        raise SystemExit("SciForge's binding headers not found: check out RECHE23/sciforge as a sibling, "
                         "pip install sciforge-build, or set SCIFORGE_INCLUDE")
    return sciforge_build.get_include()


def _version():
    """The project's version, from pyproject.toml: the one source CMake and the package read too."""
    with open(os.path.join(HERE, "pyproject.toml"), "rb") as f:
        return tomllib.load(f)["project"]["version"]


class build_py_with_headers(build_py):
    """Ships the header-only C++ library inside the package, so that logical.get_include() finds the headers of an
    installed wheel for C++ use."""

    def run(self):
        super().run()
        src = os.path.join(HERE, "include", "logical")
        dst = os.path.join(self.build_lib, "logical", "include", "logical")
        for root, _, files in os.walk(src):
            target = os.path.join(dst, os.path.relpath(root, src))
            os.makedirs(target, exist_ok=True)
            for name in sorted(files):
                if name.endswith(".hpp"):
                    shutil.copy2(os.path.join(root, name), os.path.join(target, name))


# A free-threaded CPython (3.14t, 3.15t) has no limited API: its wheel is built against its own version, the module
# declaring that it runs without the GIL (SciForge's binding). Every other CPython takes the one cp311-abi3 wheel.
FREE_THREADED = bool(sysconfig.get_config_var("Py_GIL_DISABLED"))


class abi3_wheel(bdist_wheel):
    """Forces the stable-ABI tag, so that one cp311-abi3 wheel serves CPython 3.11 and later (not a free-threaded
    one)."""

    def finalize_options(self):
        super().finalize_options()
        if not FREE_THREADED:
            self.py_limited_api = "cp311"


if sys.platform == "win32":
    compile_args = ["/std:c++20", "/O2", "/EHsc", "/Zc:__cplusplus", "/utf-8", "/constexpr:steps33554432"]
    link_args = []
else:
    # -g0 after the interpreter's own -g: a wheel carries no debug information. The warnings of the C++ build, which
    # the binding compiles clean of (narrowing included, for the 32-bit wheels).
    compile_args = ["-std=c++20", "-O2", "-g0", "-fvisibility=hidden",
                    "-Wall", "-Wextra", "-Wshadow", "-Wconversion", "-Wsign-conversion"]
    link_args = []
    # LOGICAL_SANITIZE=1: the extension under ASan and UBSan; -fno-sanitize-recover makes undefined behaviour stop
    # the run, where recovering prints a line and the test passes.
    if os.environ.get("LOGICAL_SANITIZE"):
        sanitizers = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
        compile_args = [arg for arg in compile_args if arg != "-g0"] + sanitizers + ["-g", "-fno-omit-frame-pointer"]
        link_args += sanitizers

# The version reaches the module as a bare preprocessing number (2026.12.0 is one), which the module turns into a
# string, so that logical._logical.version() names the build it is: a quoted value is quoted differently by each
# compiler driver's command line.
macros = [("LOGICAL_VERSION", _version())]
if not FREE_THREADED:
    macros.append(("Py_LIMITED_API", "0x030B0000"))

setup(
    cmdclass={"bdist_wheel": abi3_wheel, "build_py": build_py_with_headers},
    ext_modules=[
        Extension(
            "logical._logical",
            # One unit per layer beside the module's registration; binding.hpp is what they share.
            sources=[os.path.join("python", "src", name + ".cpp")
                     for name in ("_logical", "sat", "graph", "sets", "csp", "logic", "asp")],
            depends=[os.path.join("python", "src", "binding.hpp")],
            include_dirs=["include", _sciforge_include()],
            extra_compile_args=compile_args,
            extra_link_args=link_args,
            define_macros=macros,
            py_limited_api=not FREE_THREADED,
            language="c++",
        )
    ],
)

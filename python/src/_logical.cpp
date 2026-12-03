// LogicAL: the Python extension module (CPython Limited API, abi3), logical._logical. The layers are bound here as
// they gain their Python surface; for now the module names its version, which the package checks against its own
// at import.
#define PY_SSIZE_T_CLEAN
// Py_LIMITED_API (0x030B0000, abi3) comes from setup.py, which leaves it out for a free-threaded CPython: its headers
// refuse the limited API, and that build is a wheel of its own.
#include <Python.h>

#include <logical/logical.hpp>
#include <sciforge/binding/convert.hpp>
#include <sciforge/binding/dispatch.hpp>
#include <sciforge/binding/error.hpp>
#include <sciforge/binding/module.hpp>

#include <string>

// setup.py defines LOGICAL_VERSION from pyproject.toml, as a bare preprocessing number.
#ifndef LOGICAL_VERSION
#error "LOGICAL_VERSION must be defined by the build (setup.py reads it from pyproject.toml)"
#endif
#define LOGICAL_BINDING_STRING(x)  #x
#define LOGICAL_BINDING_EXPAND(x)  LOGICAL_BINDING_STRING(x)

SCIFORGE_BINDING_ERROR_GETTER;

namespace {
  // The version this extension was built as.
  std::string version()
  {
    return LOGICAL_BINDING_EXPAND(LOGICAL_VERSION);
  }
} // namespace

SCIFORGE_MODULE(_logical, "logical.error", m)
{
  m.def<&version>("version", "version() -> str\n\nThe version of LogicAL this extension was built as.");
}

// LogicAL: the Python extension module (CPython Limited API, abi3), logical._logical: its version and the
// registration of the layers, each in its own unit (sat.cpp, graph.cpp, sets.cpp, csp.cpp, logic.cpp, asp.cpp). The
// package's pure-Python modules (logical.sat, logical.graph, logical.sets, logical.csp, logical.logic, logical.asp)
// are the public surface; this module is their engine.
#include "binding.hpp"

#include <string>
#include <string_view>

#include <logical/version.hpp>

// A free-threaded CPython re-enables the GIL at import, with a warning alone, for a module that does not declare it
// unused: SciForge before 2026.10.7 (no SCIFORGE_BINDING_NO_GIL) never declares it.
#if defined(Py_GIL_DISABLED) && !defined(SCIFORGE_BINDING_NO_GIL)
#error "a free-threaded build needs SciForge 2026.10.7 or later (sciforge-build>=2026.10.7)"
#endif

// setup.py defines LOGICAL_VERSION from pyproject.toml, as a bare preprocessing number.
#ifndef LOGICAL_VERSION
#error "LOGICAL_VERSION must be defined by the build (setup.py reads it from pyproject.toml)"
#endif
#define LOGICAL_BINDING_STRING(x)  #x
#define LOGICAL_BINDING_EXPAND(x)  LOGICAL_BINDING_STRING(x)

static_assert(std::string_view {LOGICAL_BINDING_EXPAND(LOGICAL_VERSION)} == logical::version,
              "logical/version.hpp and pyproject.toml name different versions (make version-check)");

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
  logical_binding::register_sat(m);
  logical_binding::register_graph(m);
  logical_binding::register_sets(m);
  logical_binding::register_csp(m);
  logical_binding::register_logic(m);
  logical_binding::register_asp(m);
}

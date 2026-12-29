/*!
 * \file version.hpp
 * \brief The version of these headers: the macros `LOGICAL_VERSION_MAJOR`, `_MINOR`, `_PATCH` and `_STRING`, the same
 *        as constants (`logical::version` and its parts), and a clear error below C++20.
 *
 *        Calendar-based, `YEAR.MONTH.PATCH`, the patch resetting each month (see CHANGELOG.md and RELEASING.md).
 *        pyproject.toml is the one source: `make release` writes the version here too, and `make version-check` keeps
 *        the two equal.
 */
#ifndef LOGICAL_VERSION_HPP
#define LOGICAL_VERSION_HPP

#if defined(_MSVC_LANG) ? _MSVC_LANG < 202002L : __cplusplus < 202002L
#error "LogicAL needs C++20 or later (-std=c++20, /std:c++20)"
#endif

#include <string_view>

// NOLINTBEGIN(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum): the family's norm Q12 asks for these
// macros, which a preprocessor test can read; the constants below are defined from them.
//! \brief The year of the version.
#define LOGICAL_VERSION_MAJOR 2026
//! \brief The month of the version, 1 to 12.
#define LOGICAL_VERSION_MINOR 12
//! \brief The release of the month, from 0.
#define LOGICAL_VERSION_PATCH 6
//! \brief The version, `"YEAR.MONTH.PATCH"`.
#define LOGICAL_VERSION_STRING "2026.12.6"
// NOLINTEND(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum)

namespace logical {

  //! \brief The version of these headers, `"YEAR.MONTH.PATCH"` (`LOGICAL_VERSION_STRING`).
  inline constexpr std::string_view version {LOGICAL_VERSION_STRING};

  //! \brief The year of `version` (`LOGICAL_VERSION_MAJOR`).
  inline constexpr int version_year {LOGICAL_VERSION_MAJOR};

  //! \brief The month of `version`, 1 to 12 (`LOGICAL_VERSION_MINOR`).
  inline constexpr int version_month {LOGICAL_VERSION_MINOR};

  //! \brief The release of the month of `version`, from 0 (`LOGICAL_VERSION_PATCH`).
  inline constexpr int version_patch {LOGICAL_VERSION_PATCH};
} // namespace logical

#endif // LOGICAL_VERSION_HPP

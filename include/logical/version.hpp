/*!
 * \file version.hpp
 * \brief The version of these headers, as constants: `logical::version` (`"YEAR.MONTH.PATCH"`) and its three parts.
 *
 *        Calendar-based, the patch resetting each month (see CHANGELOG.md). pyproject.toml is the one source:
 *        `make release` writes the version here too, and `make version-check` keeps the two equal.
 */
#ifndef LOGICAL_VERSION_HPP
#define LOGICAL_VERSION_HPP

#include <string_view>

namespace logical {

  //! \brief The version of these headers, `"YEAR.MONTH.PATCH"`.
  inline constexpr std::string_view version {"2026.12.6"};

  //! \brief The year of `version`.
  inline constexpr int version_year {2026};

  //! \brief The month of `version`, 1 to 12.
  inline constexpr int version_month {12};

  //! \brief The release of the month of `version`, from 0.
  inline constexpr int version_patch {6};
} // namespace logical

#endif // LOGICAL_VERSION_HPP

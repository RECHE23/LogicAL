/*!
 * \file core.hpp
 * \brief The foundations every layer of LogicAL shares: the run-time-sized bitset, the deterministic generator,
 *        `freeze`, which carries a compile-time result into the program, the stop flag and the `unlimited` budget, the
 *        common `parse_error`, FNV-1a and strongly connected components. `race.hpp`, which runs searches in parallel
 *        (run time only, with `<thread>`), is not included: the portfolios include it.
 */
#ifndef LOGICAL_CORE_CORE_HPP
#define LOGICAL_CORE_CORE_HPP

#include "bitset.hpp"
#include "budget.hpp"
#include "components.hpp"
#include "error.hpp"
#include "parse_error.hpp"
#include "freeze.hpp"
#include "hash.hpp"
#include "random.hpp"
#include "stop.hpp"
#include "text.hpp"

#endif // LOGICAL_CORE_CORE_HPP

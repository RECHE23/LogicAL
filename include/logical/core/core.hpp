/*!
 * \file core.hpp
 * \brief The foundations every layer of LogicAL shares: the run-time-sized bitset, the deterministic generator,
 *        `freeze`, which carries a compile-time result into the program, the stop flag and the `unlimited` budget, the
 *        common `parse_error`, FNV-1a, strongly connected components, and `race`, which runs searches in parallel (run
 *        time only).
 */
#ifndef LOGICAL_CORE_CORE_HPP
#define LOGICAL_CORE_CORE_HPP

#include "bitset.hpp"
#include "budget.hpp"
#include "components.hpp"
#include "error.hpp"
#include "freeze.hpp"
#include "hash.hpp"
#include "race.hpp"
#include "random.hpp"
#include "stop.hpp"
#include "text.hpp"

#endif // LOGICAL_CORE_CORE_HPP

/*!
 * \file csp.hpp
 * \brief The umbrella header of the `logical::csp` layer: finite-domain constraint models (`model.hpp`), their
 *        domains and trail (`domain.hpp`), the propagation engine (`engine.hpp`), the search (`search.hpp`), the
 *        FlatZinc 1.6 front-end (`flatzinc.hpp`) and a parallel portfolio of searches sharing the best objective
 *        (`portfolio.hpp`, run time only).
 */
#ifndef LOGICAL_CSP_CSP_HPP
#define LOGICAL_CSP_CSP_HPP

#include "../core/core.hpp"
#include "domain.hpp"
#include "engine.hpp"
#include "flatzinc.hpp"
#include "model.hpp"
#include "portfolio.hpp"
#include "search.hpp"

#endif // LOGICAL_CSP_CSP_HPP

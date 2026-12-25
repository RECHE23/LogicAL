/*!
 * \file sat.hpp
 * \brief The umbrella header of the `logical::sat` layer: literals and CNF formulas, DIMACS input and output, the CDCL
 *        solver with assumptions, cores and DRAT proofs, cardinality encodings, pseudo-Boolean constraints and OPB
 *        (`pb_solver`), MaxSAT and WCNF (`maxsat_solver`), formula generators, and a parallel portfolio of solvers
 *        sharing learnt clauses (`portfolio`, run time only).
 */
#ifndef LOGICAL_SAT_SAT_HPP
#define LOGICAL_SAT_SAT_HPP

#include "../core/core.hpp"
#include "cnf.hpp"
#include "dimacs.hpp"
#include "encodings.hpp"
#include "generators.hpp"
#include "literal.hpp"
#include "maxsat.hpp"
#include "pb.hpp"
#include "portfolio.hpp"
#include "proof.hpp"
#include "solver.hpp"

#endif // LOGICAL_SAT_SAT_HPP

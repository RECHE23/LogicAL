/*!
 * \file graph.hpp
 * \brief The umbrella header of the `logical::graph` layer: immutable graphs in compressed sparse rows, and the
 *        algorithms over them — traversals and components, shortest paths, spanning forests, flows and cuts,
 *        matchings, colourings, cliques, cut vertices and bridges, Euler walks and transitive closure.
 *
 *        Its one key idea: every algorithm reads the same `basic_graph`, returns plain vectors indexed by vertex or by
 *        edge, and runs unchanged during compilation.
 */
#ifndef LOGICAL_GRAPH_GRAPH_HPP
#define LOGICAL_GRAPH_GRAPH_HPP

#include "../core/core.hpp"
#include "basic_graph.hpp"
#include "clique.hpp"
#include "closure.hpp"
#include "coloring.hpp"
#include "connectivity.hpp"
#include "euler.hpp"
#include "flow.hpp"
#include "matching.hpp"
#include "shortest_paths.hpp"
#include "spanning_tree.hpp"
#include "traversal.hpp"
#include "union_find.hpp"

#endif // LOGICAL_GRAPH_GRAPH_HPP

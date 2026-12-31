#pragma once
/**
 * @file
 * @brief Flat-router support for bus-based muxes (<mux bus="true">).
 *
 * These helpers maintain per-set and per-edge occupancy, compute control congestion
 * costs, update edge history costs, and identify muxes using multiple input sets.
 *
 * @section bus_mux_congestion Control Congestion and Cost Formulation
 * A bus multiplexer is **control congested** whenever its routed output bits
 * use more than one input set. A legal routing contains no control-congested
 * multiplexers. Similar to Pathfinder wire congestion, control congestion is
 * resolved iteratively using present and historical cost terms:
 *
 * - **Occupancy and present cost**: `t_bus_mux_route_inf::set_occ` tracks the
 *   number of routed output bits currently using each input set. The present
 *   cost of a bus-mux edge scales with the combined occupancy of all *other*
 *   input sets—representing the number of bits that must reroute for the mux
 *   to converge on that edge's input set.
 * - **Historical cost (`t_bus_mux_route_inf::edge_acc_cost`)**: Present cost
 *   alone can stall when a majority of bits occupy one input set (keeping its
 *   present cost low) while a minority of bits on another set cannot reroute.
 *   Each bus-mux edge therefore maintains a multiplicative history factor.
 *   While a mux is control congested, `edge_acc_cost` increases every routing
 *   iteration on occupied edges and remains unchanged on unoccupied edges. This
 *   progressively penalizes bits for remaining on their current edges until the
 *   movable bits switch input sets.
 * - **Per-edge granularity**: History must be tracked per edge rather than per
 *   input set. A set-level history penalty would grow on every input set the
 *   mux uses, including the minority's set, so the majority bits' alternative
 *   would get more expensive as fast as their current edges and they would not move.
 * - **History decay**: Once a mux uses at most one input set, `edge_acc_cost`
 *   decays back toward 1.0. Unlike RR-node history, which reflects persistent
 *   physical routing demand, bus-mux history reflects a transient select
 *   conflict and must decay so it does not bias future input-set selection.
 */
#include <cstddef>

#include "bus_mux_route_types.h"
#include "route_tree_fwd.h"
#include "rr_graph_fwd.h"
#include "vtr_vector.h"

/// @brief Reset each bus mux's occupancy to zero and edge history costs to 1.
void reset_bus_mux_route_inf(const vtr::vector<BusMuxId, t_rr_bus_mux>& rr_bus_muxes,
                             vtr::vector<BusMuxId, t_bus_mux_route_inf>& bus_mux_route_inf);

/**
 * @brief Return the control congestion cost of the edge from_node -> to_node.
 *
 * For a bus-mux edge, scale the number of routed bits on other input sets by pres_fac,
 * to_node's base and accumulated costs, and the edge's history cost. Return zero for
 * other edges.
 */
float get_bus_mux_cong_cost(RRNodeId from_node, RRNodeId to_node, float pres_fac);

/**
 * @brief Add add_or_sub (+1 or -1) to the use counts of the bus-mux edge into rt_node and of its input set.
 *
 * No effect if rt_node has no parent or the edge is not part of a bus mux.
 */
void pathfinder_update_bus_mux_occupancy(vtr::vector<BusMuxId, t_bus_mux_route_inf>& bus_mux_route_inf,
                                         const RouteTreeNode& rt_node,
                                         int add_or_sub);

/**
 * @brief Update the history cost of bus-mux edges after each routing iteration.
 *
 * The history cost grows while a mux uses multiple input sets and decays once it uses a single one.
 */
void pathfinder_update_bus_mux_acc_cost(vtr::vector<BusMuxId, t_bus_mux_route_inf>& bus_mux_route_inf,
                                        float acc_fac);

/// @brief Whether the edge into rt_node belongs to a bus mux using more than one input set.
bool is_bus_mux_edge_control_congested(const RouteTreeNode& rt_node);

/// @brief Count bus muxes using more than one input set.
size_t count_control_congested_bus_muxes(const vtr::vector<BusMuxId, t_bus_mux_route_inf>& bus_mux_route_inf);

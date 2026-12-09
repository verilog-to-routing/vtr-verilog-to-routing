#pragma once

#include <cstdint>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "bus_mux_route_types.h"
#include "context.h"
#include "physical_types.h"
#include "route_tree.h"
#include "router_lookahead.h"
#include "routing_netlist_fwd.h"
#include "rr_graph_fwd.h"
#include "user_route_constraints.h"
#include "vpr_types.h"
#include "vtr_cache.h"
#include "vtr_dynamic_bitset.h"
#include "vtr_optional.h"
#include "vtr_vector.h"

struct t_rr_node_route_inf;

/**
 * @brief State relating to routing
 *
 * This should contain only data structures that describe the current routing implementation,
 * or related router algorithmic state.
 */
struct RoutingContext : public Context {
    /* [0..num_nets-1] of linked list start pointers.  Defines the routing.  */
    vtr::vector<RoutingNetId, vtr::optional<RouteTree>> route_trees;

    vtr::vector<RoutingNetId, std::unordered_set<int>> trace_nodes;

    vtr::vector<RoutingNetId, std::vector<RRNodeId>> net_rr_terminals; /* [0..num_nets-1][0..num_pins-1] */

    vtr::vector<RoutingNetId, uint8_t> is_clock_net; /* [0..num_nets-1] */

    vtr::vector<RoutingBlockId, std::vector<RRNodeId>> rr_blk_source; /* [0..num_blocks-1][0..num_class-1] */

    vtr::vector<RRNodeId, t_rr_node_route_inf> rr_node_route_inf; /* [0..device_ctx.num_rr_nodes-1] */

    vtr::vector<BusMuxId, t_bus_mux_route_inf> bus_mux_route_inf; ///< Current routing state of each DeviceContext::rr_bus_muxes entry.

    /**
     * @brief Information about whether a node is part of a non-configurable set
     *
     * (i.e. connected to others with non-configurable edges like metal shorts that can't be disabled)
     * Stored in a single bit per rr_node for efficiency
     * bit value 0: node is not part of a non-configurable set
     * bit value 1: node is part of a non-configurable set
     * Initialized once when RoutingContext is initialized, static throughout invocation of router
     */
    vtr::dynamic_bitset<RRNodeId> non_configurable_bitset; /*[0...device_ctx.num_rr_nodes] */

    ///@brief Information about current routing status of each net
    t_net_routing_status net_status;

    ///@brief Limits area within which each net must be routed.
    vtr::vector<RoutingNetId, t_bb> route_bb; /* [0..cluster_ctx.clb_nlist.nets().size()-1]*/

    t_clb_opins_used clb_opins_used_locally; //[0..cluster_ctx.clb_nlist.blocks().size()-1][0..num_class-1]

    /**
     * @brief SHA256 digest of the .route file
     *
     * Used for unique identification and consistency checking
     */
    std::string routing_id;

    // Cache key used to create router lookahead
    std::tuple<e_router_lookahead, std::string, std::vector<t_segment_inf>> router_lookahead_cache_key_;

    /**
     * @brief Cache of router lookahead object.
     *
     * Cache key: (lookahead type, read lookahead (if any), segment definitions).
     */
    vtr::Cache<std::tuple<e_router_lookahead, std::string, std::vector<t_segment_inf>>,
               RouterLookahead>
        cached_router_lookahead_;

    /// @brief User specified routing constraints
    UserRouteConstraints constraints;

    /** Is flat routing enabled? */
    bool is_flat;
};

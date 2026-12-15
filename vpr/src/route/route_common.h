#pragma once

/** @file Misc. router utils: some used by the connection router, some by other
 * router files and some used globally. */

#include <vector>
#include "routing_netlist_fwd.h"
#include "router_stats.h"
#include "globals.h"
#include "route_tree_fwd.h"
#include "rr_graph_fwd.h"
#include "rr_graph_mp.h"
#include "rr_graph_view.h"
#include "vtr_assert.h"

/**
 * @brief Extra information about each rr_node needed only during routing
 *        (i.e. during the maze expansion).
 */
struct t_rr_node_route_inf {
    /** ID of the edge (globally unique edge ID in the RR Graph)
     *  that was used to reach this node from the previous node.
     *  If there is no predecessor, prev_edge = NO_PREVIOUS.
     */
    RREdgeId prev_edge;

    /** Accumulated cost term from previous Pathfinder iterations. */
    float acc_cost;

    /** Total cost of the path up to and including this node +
     *  the expected cost to the target if the timing_driven router
     *  is being used.
     */
    float path_cost;

    /** Total cost of the path up to and including this node. */
    float backward_path_cost;

    /** Upstream resistance to ground from this node in the current
     *  path search (connection routing), including the resistance
     *  of the node itself (device_ctx.rr_nodes[index].R).
     */
    float R_upstream;

  public: // Accessors
    /** @return The current occupancy of the associated rr node. */
    short occ() const { return occ_; }

  public: // Mutators
    /** @param new_occ The new occupancy to set. */
    void set_occ(int new_occ) { occ_ = new_occ; }

  private: // Data
    /** The current occupancy of the associated rr node. */
    short occ_ = 0;
};

/** This routine checks to see if this is a resource-feasible routing.
 * That is, are all rr_node capacity limitations respected?  It assumes
 * that the occupancy arrays are up to date when it is called. */
bool feasible_routing();

/** Is \p inode inside this bounding box?
 * In the context of the parallel router, an inode is inside a bounding box
 * if its reference point is inside it, which is the drive point for a CHAN and
 * (xlow, ylow, z) of anything else.
 * \p rr_graph is either an RRGraphView or a t_rr_graph_view. */
template<typename RRGraphType>
inline bool inside_bb(const RRGraphType& rr_graph, RRNodeId inode, const t_bb& bb) {
    int x, y;
    Direction dir = rr_graph.node_direction(inode);
    if (dir == Direction::DEC) {
        x = rr_graph.node_xhigh(inode);
        y = rr_graph.node_yhigh(inode);
    } else {
        x = rr_graph.node_xlow(inode);
        y = rr_graph.node_ylow(inode);
    }

    if (x < bb.xmin || x > bb.xmax || y < bb.ymin || y > bb.ymax) {
        return false;
    }

    // A box that spans every layer of the device contains the node's layer,
    // so the layer array does not need to be read. This always holds on a single-layer device.
    int num_layers = g_vpr_ctx.device().grid.get_num_layers();
    if (bb.layer_min == 0 && bb.layer_max == num_layers - 1) {
        return true;
    }

    int z = (dir == Direction::DEC) ? rr_graph.node_layer_high(inode) : rr_graph.node_layer_low(inode);
    return z >= bb.layer_min && z <= bb.layer_max;
}

/// @brief Same as inside_bb(rr_graph, inode, bb), reading the RR graph from the device context.
inline bool inside_bb(RRNodeId inode, const t_bb& bb) {
    return inside_bb(g_vpr_ctx.device().rr_graph, inode, bb);
}

vtr::vector<RoutingNetId, t_bb> load_route_bb(const RoutingNetlist& net_list,
                                              int bb_factor);

t_bb load_net_route_bb(const RoutingNetlist& net_list,
                       RoutingNetId net_id,
                       int bb_factor);

void pathfinder_update_single_node_occupancy(RRNodeId inode, int add_or_sub);

void pathfinder_update_acc_cost_and_overuse_info(float acc_fac, OveruseInfo& overuse_info);

/** Update pathfinder cost of all nodes under root (including root) */
void pathfinder_update_cost_from_route_tree(const RouteTreeNode& root, int add_or_sub);

void reset_path_costs(const std::vector<RRNodeId>& visited_rr_nodes);

float get_rr_cong_cost(RRNodeId inode, float pres_fac);

/* Returns the base cost of using this rr_node */
inline float get_single_rr_cong_base_cost(RRNodeId inode) {
    auto& device_ctx = g_vpr_ctx.device();
    auto cost_index = device_ctx.rr_graph.node_cost_index(inode);

    return device_ctx.rr_indexed_data[cost_index].base_cost;
}

/* Returns the accumulated congestion cost of using this rr_node */
inline float get_single_rr_cong_acc_cost(RRNodeId inode) {
    auto& route_ctx = g_vpr_ctx.routing();

    return route_ctx.rr_node_route_inf[inode].acc_cost;
}

/* Returns the present congestion cost of using this rr_node */
inline float get_single_rr_cong_pres_cost(RRNodeId inode, float pres_fac) {
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;
    auto& route_ctx = g_vpr_ctx.routing();

    int occ = route_ctx.rr_node_route_inf[inode].occ();
    int capacity = rr_graph.node_capacity(inode);

    if (occ >= capacity) {
        return (1. + pres_fac * (occ + 1 - capacity));
    } else {
        return 1.;
    }
}

/* Returns the congestion cost of using this rr_node,
 * *ignoring* non-configurable edges */
inline float get_single_rr_cong_cost(RRNodeId inode, float pres_fac) {
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;
    auto& route_ctx = g_vpr_ctx.routing();

    float pres_cost;
    int overuse = route_ctx.rr_node_route_inf[inode].occ() - rr_graph.node_capacity(inode);

    if (overuse >= 0) {
        pres_cost = (1. + pres_fac * (overuse + 1));
    } else {
        pres_cost = 1.;
    }

    auto cost_index = rr_graph.node_cost_index(inode);

    float cost = device_ctx.rr_indexed_data[cost_index].base_cost * route_ctx.rr_node_route_inf[inode].acc_cost * pres_cost;

    VTR_ASSERT_DEBUG_MSG(
        cost == get_single_rr_cong_base_cost(inode) * get_single_rr_cong_acc_cost(inode) * get_single_rr_cong_pres_cost(inode, pres_fac),
        "Single rr node congestion cost is inaccurate");

    return cost;
}

/**
 * @brief Calculate delay of a single RR Node using 'connecting_edge' as it's driver/switch
 * This function ignores all upstream and downstream effects on the delay values.
 */
float get_rr_node_delay_cost(RRNodeId to_node, RREdgeId connecting_edge);

void add_to_mod_list(RRNodeId inode, std::vector<RRNodeId>& modified_rr_node_inf);

void init_route_structs(const RoutingNetlist& net_list,
                        int bb_factor);

/**
 * @brief Allocate and initialize per-node routing state and non-configurable flags.
 */
void alloc_and_load_rr_node_route_structs(const t_router_opts& router_opts);

void reset_rr_node_route_structs(const t_router_opts& route_opts);

void reserve_locally_used_opins(const RoutingNetlist& net_list, HeapInterface* heap, float pres_fac, float acc_fac, bool rip_up_local_opins);

/**
 * @brief Returns true if inode is an OPIN that drives color MUX nodes, i.e. a tile-level
 *        output queue pin of the fabric.
 *
 * An output queue sends on exactly one color, so within one net's route tree such an OPIN may
 * have at most one (MUX) child. A net that needs a second color must branch upstream of it
 * (at the intra-cluster pin or the SOURCE) and go through a different output queue pin.
 * To enforce this, these OPINs are never re-expanded (RouteTreeNode::re_expand is false) and
 * the connection router is not allowed to route through them once they are in the route tree
 * (see ConnectionRouter::add_route_tree_to_heap). Intra-cluster OPINs have no MUX edges and
 * are not affected.
 *
 * The pins of the message-passing output queue are not affected either: they drive the INJ node
 * of the packet network, not a color MUX, and the queue sends one message per sink. Such an OPIN
 * stays usable for the next sink of the net that is reached by a message.
 */
inline bool is_color_mux_driver_opin(const RRGraphView& rr_graph, RRNodeId inode) {
    if (rr_graph.node_type(inode) != e_rr_type::OPIN) {
        return false;
    }
    for (t_edge_size iedge = 0; iedge < rr_graph.num_edges(inode); ++iedge) {
        if (is_color_mux_rr_node(rr_graph, rr_graph.edge_sink_node(inode, iedge))) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Returns true if a route tree node of @p inode must not be used as a free starting point
 *        when the next sink of its net is routed, because of what the node stands for in the
 *        fabric (RouteTreeNode::re_expand must be false).
 *
 * This holds for
 *  - output queue pins that drive a color MUX (see is_color_mux_driver_opin()), which the router
 *    additionally blocks, and
 *  - the nodes of the packet network (see rr_graph_mp.h). Every message is paid for separately:
 *    a sink that is reached by a message must pay for INJ, for every link on its way and for EJ,
 *    even where an earlier sink of the net used the same nodes. Hence these nodes are never put
 *    on the heap at no cost. They are not blocked: the path search may run through them again,
 *    starting at the pin of the message output queue and paying their cost, and the new branch
 *    is then attached below the last node it shares with the route tree.
 */
inline bool is_no_re_expand_rr_node(const RRGraphView& rr_graph, RRNodeId inode) {
    return is_mp_rr_node(rr_graph, inode) || is_color_mux_driver_opin(rr_graph, inode);
}

void print_rr_node_route_inf();
void print_rr_node_route_inf_dot();
void print_invalid_routing_info(const RoutingNetlist& net_list);

std::string describe_unrouteable_connection(RRNodeId source_node, RRNodeId sink_node, bool is_flat);

/* If flat_routing isn't enabled, this function would simply pass from_node and to_node to the router_lookahead.
 * However, if flat_routing is enabled, we can not do the same. For the time being, router lookahead is not aware
 * of internal nodes, thus if we pass an intra-cluster node to it, it would raise an error. Thus, we choose one
 * node on the same tile of that internal node and pass it to the router lookahead.
 */
float get_cost_from_lookahead(const RouterLookahead& router_lookahead,
                              const RRGraphView& rr_graph_view,
                              RRNodeId from_node,
                              RRNodeId to_node,
                              float R_upstream,
                              const t_conn_cost_params& cost_params,
                              bool is_flat);

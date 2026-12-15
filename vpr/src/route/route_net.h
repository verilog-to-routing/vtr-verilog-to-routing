#pragma once

/** @file Net and sink routing functions, and other utils used by them. */

#include <span>
#include <vector>

#include "routing_netlist.h"
#include "route_budgets.h"
#include "timing_info_fwd.h"
#include "vpr_types.h"
#include "vpr_utils.h"

#include "NetPinTimingInvalidator.h"
#include "connection_based_routing_fwd.h"
#include "route_tree.h"

/** Results from attempting to route a net.
 * success: Could we route it?
 * was_rerouted: Is the routing different from the last one? (set by try_* functions)
 * retry_with_full_bb: Should we retry this net with a full-device bounding box? (used in the parallel router)
 *
 * I'm fine with returning 3 bytes from a fn: consider an enum class if this becomes too big */
struct NetResultFlags {
    bool success = false;
    bool was_rerouted = false;
    bool retry_with_full_bb = false;
};

/** When RCV is enabled, it's necessary to be able to completely ripup high fanout nets
 * if there is still negative hold slack. Normally the router will prune the illegal branches
 * of high fanout nets, this will bypass that */
bool check_hold(const t_router_opts& router_opts, float worst_neg_slack);

/** Return a full-device bounding box */
inline t_bb full_device_bb(void) {
    const auto& grid = g_vpr_ctx.device().grid;
    return {0, (int)grid.width() - 1, 0, (int)grid.height() - 1, 0, (int)grid.get_num_layers() - 1};
}

/** Get criticality of \p pin_id in net \p net_id from 0 to 1 */
float get_net_pin_criticality(const SetupHoldTimingInfo* timing_info,
                              const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                              float max_criticality,
                              float criticality_exp,
                              const RoutingNetlist& net_list,
                              RoutingNetId net_id,
                              RoutingPinId pin_id);

/** Returns true if the specified net fanout is classified as high fanout */
constexpr bool is_high_fanout(int fanout, int fanout_threshold) {
    if (fanout_threshold < 0 || fanout < fanout_threshold)
        return false;
    return true;
}

/** Setup the current route tree for this net.
 * Depending on # of fanouts, this fn either resets or prunes the route tree
 * and updates other global data structures to match its state. */
void setup_net(int itry,
               RoutingNetId net_id,
               const RoutingNetlist& net_list,
               CBRR& connections_inf,
               const t_router_opts& router_opts,
               float worst_neg_slack,
               const route_budgets& budgeting_inf);

/** Detect if \p net_id should be routed or not */
bool should_route_net(const RoutingNetlist& net_list,
                      RoutingNetId net_id,
                      CBRR& connections_inf,
                      route_budgets& budgeting_inf,
                      float worst_negative_slack,
                      bool if_force_reroute);

/** Update net_delay value for a single sink in a RouteTree. */
inline void update_net_delay_from_isink(float* net_delay,
                                        const RouteTree& tree,
                                        int isink,
                                        const RoutingNetlist& net_list,
                                        RoutingNetId inet,
                                        TimingInfo* timing_info,
                                        RoutingPinTimingInvalidator* pin_timing_invalidator) {
    float new_delay = tree.find_by_isink(isink)->Tdel;

    if (pin_timing_invalidator && new_delay != net_delay[isink]) {
        //Delay changed, invalidate for incremental timing update
        VTR_ASSERT_SAFE(timing_info);
        RoutingPinId pin = net_list.net_pin(inet, isink);
        pin_timing_invalidator->invalidate_connection(pin);
    }

    net_delay[isink] = new_delay;
}

/** Goes through all the sinks of this net and copies their delay values from
 * the route_tree to the net_delay array. */
void update_net_delays_from_route_tree(float* net_delay,
                                       const RoutingNetlist& net_list,
                                       RoutingNetId inet,
                                       TimingInfo* timing_info,
                                       RoutingPinTimingInvalidator* pin_timing_invalidator);

/**
 * @brief Loads the min delay of each reached sink of a net from its route tree.
 *
 * The router only tracks the max delays while it routes a net, so this is called once the
 * routing of the net is finished.
 *
 * @param net_delay_min          The net's row of min net delays, indexed by net pin index.
 * @param net_list               The netlist being routed.
 * @param inet                   The routed net.
 * @param pin_timing_invalidator Invalidates the timing of the connections whose min delay
 *                               changed. May be nullptr.
 */
void update_net_min_delays_from_route_tree(std::span<float> net_delay_min,
                                           const RoutingNetlist& net_list,
                                           RoutingNetId inet,
                                           RoutingPinTimingInvalidator* pin_timing_invalidator);

/** Change the base costs of rr_nodes globally according to # of fanouts
 * TODO: is this even thread safe? */
void update_rr_base_costs(int fanout);

/** Traverses down a route tree and updates rr_node_inf for all nodes
 * to reflect that these nodes have already been routed to */
void update_rr_route_inf_from_tree(const RouteTreeNode& rt_node);

/** Convert sink mask to a vector of net pin indices
 * (return a vector with indices of set bits) */
inline std::vector<size_t> sink_mask_to_vector(const vtr::dynamic_bitset<>& mask, size_t num_sinks) {
    std::vector<size_t> out;
    for (size_t i = 1; i < num_sinks + 1; i++)
        if (mask.get(i))
            out.push_back(i);
    return out;
}

#include "route_net.tpp"

#pragma once

/** @file Utility functions used in the top-level router (route.cpp). */

#include "routing_netlist_fwd.h"
#include "clustered_netlist_utils.h"
#include "router_stats.h"
#include "timing_info.h"
#include "vpr_net_pins_matrix.h"

#include "RoutingDelayCalculator.h"

/** Identifies the two breakpoint types in routing */
typedef enum router_breakpoint_type {
    BP_ROUTE_ITER,
    BP_NET_ID
} bp_router_type;

/** Per-iteration congestion mode for the router: focus more on routability after a certain threshold */
enum class RouterCongestionMode {
    NORMAL,
    CONFLICTED
};

struct RoutingMetrics {
    size_t used_wirelength = 0;

    float sWNS = std::numeric_limits<float>::quiet_NaN();
    float sTNS = std::numeric_limits<float>::quiet_NaN();
    float hWNS = std::numeric_limits<float>::quiet_NaN();
    float hTNS = std::numeric_limits<float>::quiet_NaN();
    tatum::TimingPathInfo critical_path;
};

/** Returns the bounding box of a net's used routing resources */
t_bb calc_current_bb(const RouteTree& tree);

/** Get available wirelength for the current RR graph */
size_t calculate_wirelength_available();

/** Calculate wirelength for the current routing and populate a WirelengthInfo */
WirelengthInfo calculate_wirelength_info(const RoutingNetlist& net_list, size_t available_wirelength);

/** Checks that the net delays computed incrementally during timing driven
 * routing match those computed from scratch by the net_delay.cpp module. */
bool check_net_delays(const RoutingNetlist& net_list, NetPinsMatrix<float>& net_delay);

/**
 * @brief Checks that the min and max net delays loaded during timing driven routing match
 *        those computed from scratch by the net_delay.cpp module.
 *
 * Errors out on a mismatch. Copies every route tree, so it is only meant for debug checks.
 *
 * @param net_list   The netlist being routed.
 * @param net_delays The net delays loaded during routing.
 * @return True (so it can be used in an assertion).
 */
bool check_net_delays(const RoutingNetlist& net_list, const t_net_delays& net_delays);

/**
 * @brief Grow the bounding box of each rerouted net whose routing touches its boundary.
 * @param rerouted_nets Nets rerouted in this iteration.
 * @param out_bb_updated_nets Nets whose bounding box grew are appended to this list.
 */
void dynamic_update_bounding_boxes(const std::vector<RoutingNetId>& rerouted_nets, std::vector<RoutingNetId>& out_bb_updated_nets);

/** Early exit code for cases where it is obvious that a successful route will not be found
 * Heuristic: If total wirelength used in first routing iteration is X% of total available wirelength, exit */
bool early_exit_heuristic(const t_router_opts& router_opts, const WirelengthInfo& wirelength_info);

/** Give-up on reconvergent routing if the CPD improvement after the
 * first iteration since convergence is small, compared to the best
 * CPD seen so far */
bool early_reconvergence_exit_heuristic(const t_router_opts& router_opts,
                                        int itry_since_last_convergence,
                                        std::shared_ptr<const SetupHoldTimingInfo> timing_info,
                                        const RoutingMetrics& best_routing_metrics);

void generate_route_timing_reports(const t_router_opts& router_opts,
                                   const t_analysis_opts& analysis_opts,
                                   const SetupTimingInfo& timing_info,
                                   const RoutingDelayCalculator& delay_calc);

/** Get the maximum number of pins used in the netlist (used to allocate things) */
int get_max_pins_per_net(const RoutingNetlist& net_list);

/** Get the net of the current routing which routes a clustered net. Only valid without flat routing, where
 * the clustered nets are routed. This is for code which has no RoutingNetlist at hand (otherwise use
 * RoutingNetlist::routing_net()); it relies on the routing context to know if the routing is flat. */
inline RoutingNetId get_routing_net_id(ClusterNetId net_id) {
    VTR_ASSERT_SAFE(!g_vpr_ctx.routing().is_flat);
    return RoutingNetId(size_t(net_id));
}

/** Get the net of the current routing which routes an atom net. Only valid with flat routing, where the
 * atom nets are routed. Like the overload for clustered nets, this is for code without a RoutingNetlist. */
inline RoutingNetId get_routing_net_id(AtomNetId net_id) {
    VTR_ASSERT_SAFE(g_vpr_ctx.routing().is_flat);
    return RoutingNetId(size_t(net_id));
}

/** Get the RouteTree associated with the ClusterNetId.
 * Flat routing maps AtomNetIds to RouteTrees instead, so we need to first look up the associated AtomNetId. */
inline const vtr::optional<RouteTree>& get_route_tree_from_cluster_net_id(ClusterNetId net_id) {
    const RoutingContext& route_ctx = g_vpr_ctx.routing();
    if (!route_ctx.is_flat) {
        return route_ctx.route_trees[get_routing_net_id(net_id)];
    } else {
        AtomNetId atom_net_id = g_vpr_ctx.atom().lookup().atom_net(net_id);
        VTR_ASSERT(atom_net_id != AtomNetId::INVALID());
        return route_ctx.route_trees[get_routing_net_id(atom_net_id)];
    }
}

/** Get the RouteTree associated with the AtomNetId. Only valid with flat routing, where the atom nets are routed. */
inline const vtr::optional<RouteTree>& get_route_tree_from_atom_net_id(AtomNetId net_id) {
    VTR_ASSERT_SAFE(g_vpr_ctx.routing().is_flat);
    return g_vpr_ctx.routing().route_trees[get_routing_net_id(net_id)];
}

/** Initialize net_delay based on best-case delay estimates from the router lookahead. */
void init_net_delay_from_lookahead(const RouterLookahead& router_lookahead,
                                   const RoutingNetlist& net_list,
                                   const vtr::vector<RoutingNetId, std::vector<RRNodeId>>& net_rr_terminals,
                                   NetPinsMatrix<float>& net_delay,
                                   const RRGraphView& rr_graph);

/**
 * @brief Returns true if the current routing is better than the best routing so far.
 *
 * Routings are ranked by setup WNS and TNS, then hold WNS and TNS, then wirelength.
 *
 * @param best_routing         The best routing so far (empty if there is none).
 * @param best_routing_metrics The metrics of the best routing so far.
 * @param wirelength_info      The wirelength of the current routing.
 * @param timing_info          The timing analysis of the current routing.
 * @param hold_analysis        False if \p timing_info has no hold results; hold is then not compared.
 */
bool is_better_quality_routing(const vtr::vector<RoutingNetId, vtr::optional<RouteTree>>& best_routing,
                               const RoutingMetrics& best_routing_metrics,
                               const WirelengthInfo& wirelength_info,
                               std::shared_ptr<const SetupHoldTimingInfo> timing_info,
                               bool hold_analysis);

/** This function checks if a routing iteration has completed.
 * When VPR is run normally, we check if routing_budgets_algorithm is disabled, and if the routing is legal
 * With the introduction of yoyo budgeting algorithm, we must check if there are no hold violations
 * in addition to routing being legal and the correct budgeting algorithm being set. */
bool is_iteration_complete(bool routing_is_feasible, const t_router_opts& router_opts, int itry, std::shared_ptr<const SetupHoldTimingInfo> timing_info, bool rcv_finished);

void print_overused_nodes_status(const t_router_opts& router_opts, const OveruseInfo& overuse_info);

/**
 * @brief Prints the line of the routing status table of a routing iteration.
 *
 * @param itry                  The routing iteration.
 * @param elapsed_sec           The run-time of the iteration.
 * @param pres_fac              The present congestion cost factor of the iteration.
 * @param num_bb_updated        The number of net bounding boxes updated before the iteration.
 * @param router_stats          The router statistics of the iteration.
 * @param overuse_info          The routing resource overuse after the iteration.
 * @param wirelength_info       The wirelength after the iteration.
 * @param timing_info           The timing analysis after the iteration (nullptr without timing analysis).
 * @param hold_analysis         False if \p timing_info has no hold results; the hold columns then print N/A.
 * @param est_success_iteration The iteration at which routing is predicted to succeed.
 */
void print_route_status(int itry,
                        double elapsed_sec,
                        float pres_fac,
                        int num_bb_updated,
                        const RouterStats& router_stats,
                        const OveruseInfo& overuse_info,
                        const WirelengthInfo& wirelength_info,
                        std::shared_ptr<const SetupHoldTimingInfo> timing_info,
                        bool hold_analysis,
                        float est_success_iteration);

void print_route_status_header();

void print_router_criticality_histogram(const RoutingNetlist& net_list,
                                        const SetupTimingInfo& timing_info,
                                        const ClusteredPinAtomPinsLookup& netlist_pin_lookup);

/** Prune stubs of non-config nodes from route_ctx.route_trees.
 * If a route is ripped up during routing, non-configurable sets are left
 * behind. As a result, the final routing may have stubs at
 * non-configurable sets. This function tracks non-configurable set usage,
 * and if the sets are unused, prunes them. */
void prune_unused_non_configurable_nets(CBRR& connections_inf,
                                        const RoutingNetlist& net_list);

/** Wrapper for create_rr_graph() with extra checks */
void try_graph(int width_fac,
               const t_router_opts& router_opts,
               const t_crr_opts& crr_opts,
               t_det_routing_arch& det_routing_arch,
               const std::vector<t_segment_inf>& segment_inf,
               const t_chan_width_dist& chan_width_dist,
               const std::vector<t_direct_inf>& directs,
               bool is_flat);

/* This routine updates the pres_fac used by the drawing functions */
void update_draw_pres_fac(const float new_pres_fac);

#ifndef NO_GRAPHICS
/** Updates router iteration information and checks for router iteration and net id breakpoints
 * Stops after the specified router iteration or net id is encountered */
void update_router_info_and_check_bp(bp_router_type type, int net_id);
#endif

/**
 * @brief Checks whether a given net has been routed.
 *
 * This function determines if the specified net (identified by `net_id`)
 * has routing information associated with it in the current routing context.
 *
 * @param net_id The identifier of the net to check.
 * @return true if the net is routed; false otherwise.
 */
bool is_net_routed(RoutingNetId net_id);

/**
 * @brief Checks whether a given net is fully absorbed within sink nodes.
 *
 * This function inspects the route tree of the specified net and determines
 * whether it is fully absorbed into non-routing resources (i.e., it does not
 * occupy any routing channels such as CHANX or CHANY).
 *
 * A net is considered fully absorbed if all its route tree nodes are of types
 * other than CHANX or CHANY (e.g., IPIN, SINK, OPIN).
 *
 * @param net_id The identifier of the net to be checked.
 * @return true if the net is fully absorbed (uses no routing channels); false otherwise.
 */
bool is_net_fully_absorbed(RoutingNetId net_id);

#pragma once
/** @file Interface for a netlist router.
 *
 * A NetlistRouter manages the required bits of state to complete the netlist routing process,
 * which requires finding a path for every connection in the netlist using a SerialConnectionRouter.
 * This needs to be an interface because there may be different netlist routing schedules,
 * i.e. parallel or net-decomposing routers.
 *
 * Includes derived classes of NetlistRouter and a fn to provide the correct NetlistRouter
 * for given router options.
 *
 * NetlistRouter impls are typically templated by HeapType, since the single implementation
 * of ConnectionRouterInterface is templated by a heap type at the moment. Any templated
 * NetlistRouter-derived class is still a NetlistRouter, so that is transparent to the user
 * of this interface. */

#include <unordered_map>
#include <vector>
#include "routing_netlist.h"
#include "NetPinTimingInvalidator.h"
#include "choke_points.h"
#include "clustered_netlist_utils.h"
#include "connection_based_routing_fwd.h"
#include "d_ary_heap.h"
#include "heap_type.h"
#include "routing_predictor.h"
#include "route_budgets.h"
#include "vtr_dynamic_bitset.h"
#include "router_stats.h"
#include "timing_info.h"
#include "vpr_net_pins_matrix.h"
#include "vpr_types.h"

/** Results for a single netlist routing run inside a routing iteration. */
struct RouteIterResults {
    /** Are there any connections impossible to route due to a disconnected rr_graph? */
    bool is_routable = true;
    /** Net IDs with changed routing */
    std::vector<RoutingNetId> rerouted_nets;
    /** Net IDs with changed bounding box for this iteration.
     * Used by the parallel router to update the \ref PartitionTree */
    std::vector<RoutingNetId> bb_updated_nets;
    /** RouterStats for this iteration */
    RouterStats stats;
};

/** Route a given netlist. Takes a big context and passes it around to net & sink routing fns.
 * route_netlist only needs to call the functions in route_net.h/tpp: they handle the global
 * bookkeeping. */
class NetlistRouter {
  public:
    virtual ~NetlistRouter() {}

    /** Run a single iteration of netlist routing for this->_net_list. This usually means calling
     * route_net for each net, which will handle other global updates.
     * \return RouteIterResults for this iteration. */
    virtual RouteIterResults route_netlist(int itry, float pres_fac, float worst_neg_slack) = 0;

    /** Handle net bounding box updates by passing them to the PartitionTree.
     * No-op for the serial router */
    virtual void handle_bb_updated_nets(const std::vector<RoutingNetId>& nets) = 0;

    /** Set this NetlistRouter's timing_info ptr. We sometimes change timing_info
     * throughout iterations, but not frequently enough to make it a public member. */
    virtual void set_timing_info(std::shared_ptr<SetupHoldTimingInfo> timing_info) = 0;
};

/* Include the derived classes here to get the HeapType-templated impls */
#include "SerialNetlistRouter.h"
#include "NestedNetlistRouter.h"
#ifdef VPR_USE_TBB
#include "ParallelNetlistRouter.h"
#include "DecompNetlistRouter.h"
#endif

/**
 * @brief Create the selected netlist router using HeapType.
 * @param choking_spots Choke points indexed by net ID.
 */
template<typename HeapType>
inline std::unique_ptr<NetlistRouter> make_netlist_router_with_heap(
    const RoutingNetlist& net_list,
    const RouterLookahead* router_lookahead,
    const t_router_opts& router_opts,
    CBRR& connections_inf,
    NetPinsMatrix<float>& net_delay,
    const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
    std::shared_ptr<SetupHoldTimingInfo> timing_info,
    RoutingPinTimingInvalidator* pin_timing_invalidator,
    route_budgets& budgeting_inf,
    const RoutingPredictor& routing_predictor,
    const vtr::vector<RoutingNetId, t_net_choke_points>& choking_spots,
    const std::unordered_map<RoutingNetId, vtr::dynamic_bitset<>>& net_ignored_sinks,
    int route_verbosity) {
    if (router_opts.router_algorithm == e_router_algorithm::TIMING_DRIVEN) {
        return std::make_unique<SerialNetlistRouter<HeapType>>(
            net_list,
            router_lookahead,
            router_opts,
            connections_inf,
            net_delay,
            netlist_pin_lookup,
            timing_info,
            pin_timing_invalidator,
            budgeting_inf,
            routing_predictor,
            choking_spots,
            route_verbosity);
    } else if (router_opts.router_algorithm == e_router_algorithm::NESTED) {
        return std::make_unique<NestedNetlistRouter<HeapType>>(
            net_list,
            router_lookahead,
            router_opts,
            connections_inf,
            net_delay,
            netlist_pin_lookup,
            timing_info,
            pin_timing_invalidator,
            budgeting_inf,
            routing_predictor,
            choking_spots,
            route_verbosity);
    } else if (router_opts.router_algorithm == e_router_algorithm::PARALLEL) {
#ifdef VPR_USE_TBB
        return std::make_unique<ParallelNetlistRouter<HeapType>>(
            net_list,
            router_lookahead,
            router_opts,
            connections_inf,
            net_delay,
            netlist_pin_lookup,
            timing_info,
            pin_timing_invalidator,
            budgeting_inf,
            routing_predictor,
            choking_spots,
            route_verbosity);
#else
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE, "VPR isn't compiled with TBB support required for parallel routing");
#endif
    } else if (router_opts.router_algorithm == e_router_algorithm::PARALLEL_DECOMP) {
#ifdef VPR_USE_TBB
        return std::make_unique<DecompNetlistRouter<HeapType>>(
            net_list,
            router_lookahead,
            router_opts,
            connections_inf,
            net_delay,
            netlist_pin_lookup,
            timing_info,
            pin_timing_invalidator,
            budgeting_inf,
            routing_predictor,
            choking_spots,
            net_ignored_sinks,
            route_verbosity);
#else
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE, "VPR isn't compiled with TBB support required for parallel routing");
#endif
    } else {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE, "Unknown router algorithm %d", router_opts.router_algorithm);
    }
}

/**
 * @brief Create a netlist router using the algorithm and heap in router_opts.
 * @param choking_spots Choke points indexed by net ID.
 */
inline std::unique_ptr<NetlistRouter> make_netlist_router(
    const RoutingNetlist& net_list,
    const RouterLookahead* router_lookahead,
    const t_router_opts& router_opts,
    CBRR& connections_inf,
    NetPinsMatrix<float>& net_delay,
    const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
    std::shared_ptr<SetupHoldTimingInfo> timing_info,
    RoutingPinTimingInvalidator* pin_timing_invalidator,
    route_budgets& budgeting_inf,
    const RoutingPredictor& routing_predictor,
    const vtr::vector<RoutingNetId, t_net_choke_points>& choking_spots,
    const std::unordered_map<RoutingNetId, vtr::dynamic_bitset<>>& net_ignored_sinks,
    int route_verbosity) {
    if (router_opts.router_heap == e_heap_type::BINARY_HEAP) {
        return make_netlist_router_with_heap<BinaryHeap>(
            net_list,
            router_lookahead,
            router_opts,
            connections_inf,
            net_delay,
            netlist_pin_lookup,
            timing_info,
            pin_timing_invalidator,
            budgeting_inf,
            routing_predictor,
            choking_spots,
            net_ignored_sinks,
            route_verbosity);
    } else if (router_opts.router_heap == e_heap_type::FOUR_ARY_HEAP) {
        return make_netlist_router_with_heap<FourAryHeap>(
            net_list,
            router_lookahead,
            router_opts,
            connections_inf,
            net_delay,
            netlist_pin_lookup,
            timing_info,
            pin_timing_invalidator,
            budgeting_inf,
            routing_predictor,
            choking_spots,
            net_ignored_sinks,
            route_verbosity);
    } else {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE, "Unknown heap type %d", router_opts.router_heap);
    }
}

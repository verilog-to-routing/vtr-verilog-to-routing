#pragma once

/** @file Parallel and net-decomposing case for NetlistRouter. Works like
 * \see ParallelNetlistRouter, but tries to "decompose" nets and assign them to
 * the next level of the partition tree where possible.
 * See "Parallel FPGA Routing with On-the-Fly Net Decomposition", FPT'24 */
#include "routing_netlist.h"
#include "netlist_routers.h"

#include <tbb/enumerable_thread_specific.h>
#include <tbb/task_group.h>

/** Maximum number of iterations for net decomposition
 * 5 is found experimentally: higher values get more speedup on initial iters but # of iters increases */
const int MAX_DECOMP_ITER = 5;

/** Maximum # of decomposition for a net: 2 means one net gets divided down to <4 virtual nets.
 * Higher values are more aggressive: better thread utilization but worse congestion resolving */
const int MAX_DECOMP_DEPTH = 2;

/** Minimum # of fanouts of a net to consider decomp. */
const int MIN_DECOMP_SINKS = 8;

/** Minimum # of fanouts of a virtual net to consider decomp. */
const int MIN_DECOMP_SINKS_VNET = 8;

template<typename HeapType>
class DecompNetlistRouter : public NetlistRouter {
  public:
    DecompNetlistRouter(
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
        int route_verbosity)
        : _routers_th(_make_router(router_lookahead, net_list.is_flat()))
        , _net_list(net_list)
        , _router_opts(router_opts)
        , _connections_inf(connections_inf)
        , _net_delay(net_delay)
        , _netlist_pin_lookup(netlist_pin_lookup)
        , _timing_info(timing_info)
        , _pin_timing_invalidator(pin_timing_invalidator)
        , _budgeting_inf(budgeting_inf)
        , _routing_predictor(routing_predictor)
        , _choking_spots(choking_spots)
        , net_ignored_sinks_(net_ignored_sinks)
        , _route_verbosity(route_verbosity)
        , _net_known_samples(net_list.nets().size())
        , _is_decomp_disabled(net_list.nets().size()) {}
    ~DecompNetlistRouter() {}

    /** Run a single iteration of netlist routing for this->_net_list. This usually means calling
     * \ref route_net for each net, which will handle other global updates.
     * \return RouteIterResults for this iteration. */
    RouteIterResults route_netlist(int itry, float pres_fac, float worst_neg_slack);
    /** Inform the PartitionTree of the nets with updated bounding boxes */
    void handle_bb_updated_nets(const std::vector<RoutingNetId>& nets);
    void set_timing_info(std::shared_ptr<SetupHoldTimingInfo> timing_info);

  private:
    /** Should we decompose this net? */
    bool should_decompose_net(RoutingNetId net_id, const PartitionTreeNode& node);
    /** Get a bitset of sinks to route before net decomposition. Output bitset is 
     * [1..num_sinks] where the corresponding index is set to 1 if the sink needs to
     * be routed */
    vtr::dynamic_bitset<> get_decomposition_mask(RoutingNetId net_id, const PartitionTreeNode& node);
    /** Get a bitset of sinks to route before virtual net decomposition. Output bitset is 
     * [1..num_sinks] where the corresponding index is set to 1 if the sink needs to
     * be routed */
    vtr::dynamic_bitset<> get_decomposition_mask_vnet(const VirtualNet& vnet, const PartitionTreeNode& node);
    /** Decompose and route a regular net. Output the resulting vnets to \p left and \p right.
     * \return Success status: true if routing is successful and left and right now contain valid virtual nets: false otherwise. */
    bool decompose_and_route_net(RoutingNetId net_id, const PartitionTreeNode& node, VirtualNet& left, VirtualNet& right);
    /** Decompose and route a virtual net. Output the resulting vnets to \p left and \p right.
     * \return Success status: true if routing is successful and left and right now contain valid virtual nets: false otherwise. */
    bool decompose_and_route_vnet(VirtualNet& vnet, const PartitionTreeNode& node, VirtualNet& left, VirtualNet& right);
    /** A single task to route nets inside a PartitionTree node and add tasks for its child nodes to task group \p g. */
    void route_partition_tree_node(tbb::task_group& g, PartitionTreeNode& node);

    SerialConnectionRouter<HeapType> _make_router(const RouterLookahead* router_lookahead, bool is_flat) {
        auto& device_ctx = g_vpr_ctx.device();
        auto& route_ctx = g_vpr_ctx.mutable_routing();

        return SerialConnectionRouter<HeapType>(
            device_ctx.grid,
            *router_lookahead,
            device_ctx.rr_graph.rr_nodes(),
            &device_ctx.rr_graph,
            device_ctx.rr_rc_data,
            device_ctx.rr_graph.rr_switch(),
            route_ctx.rr_node_route_inf,
            is_flat,
            _route_verbosity);
    }

    /* Context fields. Most of them will be forwarded to route_net (see route_net.tpp) */
    /** Per-thread storage for SerialConnectionRouter. */
    tbb::enumerable_thread_specific<SerialConnectionRouter<HeapType>> _routers_th;
    const RoutingNetlist& _net_list;
    const t_router_opts& _router_opts;
    CBRR& _connections_inf;
    /** Per-thread storage for RouteIterResults. */
    tbb::enumerable_thread_specific<RouteIterResults> _results_th;
    NetPinsMatrix<float>& _net_delay;
    const ClusteredPinAtomPinsLookup& _netlist_pin_lookup;
    std::shared_ptr<SetupHoldTimingInfo> _timing_info;
    RoutingPinTimingInvalidator* _pin_timing_invalidator;
    route_budgets& _budgeting_inf;
    const RoutingPredictor& _routing_predictor;
    const vtr::vector<RoutingNetId, t_net_choke_points>& _choking_spots;               ///< Choke points indexed by net ID.
    const std::unordered_map<RoutingNetId, vtr::dynamic_bitset<>>& net_ignored_sinks_; ///< Ignored sinks of routed nets (RoutingContext::net_ignored_sinks).
    int _route_verbosity;

    /** Cached routing parameters for current iteration (inputs to \see route_netlist()) */
    int _itry;
    float _pres_fac;
    float _worst_neg_slack;

    /** The partition tree. Holds the groups of nets for each partition */
    vtr::optional<PartitionTree> _tree;

    /** Sinks to be always sampled for decomposition for each net: [0.._net_list.size()-1]
     * (i.e. when routing fails after decomposition for a sink, sample it on next iteration) */
    vtr::vector<RoutingNetId, vtr::dynamic_bitset<>> _net_known_samples;

    /** Is decomposition disabled for this net? [0.._net_list.size()-1] */
    vtr::vector<RoutingNetId, bool> _is_decomp_disabled;
};

#include "DecompNetlistRouter.tpp"

#pragma once

/** @file Serial case for \ref NetlistRouter: just loop through nets */

#include "routing_netlist.h"
#include "netlist_routers.h"
#include "serial_connection_router.h"
#include "parallel_connection_router.h"
#include "device_context.h"
#include "routing_context.h"

template<typename HeapType>
class SerialNetlistRouter : public NetlistRouter {
  public:
    SerialNetlistRouter(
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
        int route_verbosity)
        : _router(_make_router(router_lookahead, router_opts, net_list.is_flat(), route_verbosity))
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
        , _route_verbosity(route_verbosity) {}
    ~SerialNetlistRouter() {}

    RouteIterResults route_netlist(int itry, float pres_fac, float worst_neg_slack);
    void handle_bb_updated_nets(const std::vector<RoutingNetId>& nets);
    void set_timing_info(std::shared_ptr<SetupHoldTimingInfo> timing_info);

  private:
    std::unique_ptr<ConnectionRouterInterface> _make_router(const RouterLookahead* router_lookahead,
                                                            const t_router_opts& router_opts,
                                                            bool is_flat,
                                                            int route_verbosity) {
        auto& device_ctx = g_vpr_ctx.device();
        auto& route_ctx = g_vpr_ctx.mutable_routing();

        if (!router_opts.enable_parallel_connection_router) {
            // Serial Connection Router
            return std::make_unique<SerialConnectionRouter<HeapType>>(
                device_ctx.grid,
                *router_lookahead,
                device_ctx.rr_graph.rr_nodes(),
                &device_ctx.rr_graph,
                device_ctx.rr_rc_data,
                device_ctx.rr_graph.rr_switch(),
                route_ctx.rr_node_route_inf,
                is_flat,
                route_verbosity);
        } else {
            // Parallel Connection Router
            return std::make_unique<ParallelConnectionRouter<HeapType>>(
                device_ctx.grid,
                *router_lookahead,
                device_ctx.rr_graph.rr_nodes(),
                &device_ctx.rr_graph,
                device_ctx.rr_rc_data,
                device_ctx.rr_graph.rr_switch(),
                route_ctx.rr_node_route_inf,
                is_flat,
                route_verbosity,
                router_opts.multi_queue_num_threads,
                router_opts.multi_queue_num_queues,
                router_opts.multi_queue_direct_draining);
        }
    }
    /* Context fields */
    std::unique_ptr<ConnectionRouterInterface> _router;
    const RoutingNetlist& _net_list;
    const t_router_opts& _router_opts;
    CBRR& _connections_inf;
    NetPinsMatrix<float>& _net_delay;
    const ClusteredPinAtomPinsLookup& _netlist_pin_lookup;
    std::shared_ptr<SetupHoldTimingInfo> _timing_info;
    RoutingPinTimingInvalidator* _pin_timing_invalidator;
    route_budgets& _budgeting_inf;
    const RoutingPredictor& _routing_predictor;
    const vtr::vector<RoutingNetId, t_net_choke_points>& _choking_spots; ///< Choke points indexed by net ID.
    int _route_verbosity;
};

#include "SerialNetlistRouter.tpp"

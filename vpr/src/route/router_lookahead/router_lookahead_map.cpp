/*
 * The router lookahead provides an estimate of the cost from an intermediate node to the target node
 * during directed (A*-like) routing.
 *
 * The VPR 7.0 lookahead (route/route_timing.c ==> get_timing_driven_expected_cost) lower-bounds the remaining delay and
 * congestion by assuming that a minimum number of wires, of the same type as the current node being expanded, can be used
 * to complete the route. While this method is efficient, it can run into trouble with architectures that use
 * multiple interconnected wire types.
 *
 * The lookahead in this file performs undirected Dijkstra searches to evaluate many paths through the routing network,
 * starting from all the different wire types in the routing architecture. This ensures the lookahead captures the
 * effect of inter-wire connectivity. This information is then reduced into a delta_x delta_y based lookup table for
 * reach source wire type (f_cost_map). This is used for estimates from CHANX/CHANY -> SINK nodes. See Section 3.2.4
 * in Oleg Petelin's MASc thesis (2016) for more discussion.
 *
 * To handle estimates starting from SOURCE/OPIN's the lookahead also creates a small side look-up table of the wire types
 * which are reachable from each physical tile type's SOURCEs/OPINs (f_src_opin_delays). This is used for
 * SRC/OPIN -> CHANX/CHANY estimates.
 *
 * In the case of SRC/OPIN -> SINK estimates the results from the two look-ups are added together (and the minimum taken
 * if there are multiple possibilities).
 */

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <utility>
#include <vector>
#include "connection_router_interface.h"
#include "describe_rr_node.h"
#include "device_grid.h"
#include "physical_types_util.h"
#include "router_lookahead_interposer.h"
#include "rr_graph_fwd.h"
#include "rr_graph_view.h"
#include "rr_node_types.h"
#include "vpr_types.h"
#include "vpr_utils.h"
#include "globals.h"
#include "vtr_math.h"
#include "vtr_assert.h"
#include "vtr_ndmatrix.h"
#include "vtr_time.h"
#include "router_lookahead_map.h"
#include "router_lookahead_map_utils.h"
#include "rr_graph.h"

#ifdef VTR_ENABLE_CAPNPROTO
#include "capnp/serialize.h"
#include "map_lookahead.capnp.h"
#include "ndmatrix_serdes.h"
#include "intra_cluster_serdes.h"
#include "mmap_file.h"
#include "serdes_utils.h"
#endif /* VTR_ENABLE_CAPNPROTO */

static constexpr int VALID_NEIGHBOR_NUMBER = 3;

/******** File-Scope Variables ********/

//Look-up table from CHANX/CHANY (to SINKs) for various distances
t_wire_cost_map f_wire_cost_map;

/******** File-Scope Functions ********/

/***
 * @brief Fill f_wire_cost_map. It is a look-up table from CHANX/CHANY (to SINKs) for various distances
 * @param segment_inf
 */
static util::Cost_Entry get_wire_cost_entry(e_rr_type rr_type,
                                            int seg_index,
                                            int from_layer_num,
                                            int delta_x,
                                            int delta_y,
                                            int to_layer_num);

static void compute_router_wire_lookahead(const std::vector<t_segment_inf>& segment_inf, int route_verbosity, bool device_model_warnings);

/***
 * @brief Compute the cost from pin to sinks of tiles - Compute the minimum cost to get to each tile sink from pins on the cluster
 * @param intra_tile_pin_primitive_pin_delay
 * @param tile_min_cost
 * @param det_routing_arch
 * @param device_ctx
 */
static void compute_tiles_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                    std::vector<std::vector<util::Cost_Entry>>& tile_min_cost,
                                    const t_det_routing_arch& det_routing_arch,
                                    const DeviceContext& device_ctx);
/***
 * @brief Compute the cost from tile pins to tile sinks
 * @param intra_tile_pin_primitive_pin_delay [physical_tile_type_idx][from_pin_ptc_num][sink_ptc_num] -> cost
 * @param physical_tile
 * @param det_routing_arch
 * @param delayless_switch
 */
static void compute_tile_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                   t_physical_tile_type_ptr physical_tile,
                                   const t_det_routing_arch& det_routing_arch,
                                   const int delayless_switch);

/***
 * @brief Compute the minimum cost to get to the sinks from pins on the cluster
 * @param tile_min_cost [physical_tile_idx][sink_ptc_num] -> min_cost
 * @param physical_tile
 * @param intra_tile_pin_primitive_pin_delay [physical_tile_type_idx][from_pin_ptc_num][sink_ptc_num] -> cost
 */
static void store_min_cost_to_sinks(std::vector<std::vector<util::Cost_Entry>>& tile_min_cost,
                                    t_physical_tile_type_ptr physical_tile,
                                    const std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay);

/**
 * @brief Iterate over the first (channel type) and second (segment type) dimensions of f_wire_cost_map to get the minimum cost for each dx and dy_
 * @param internal_opin_global_cost_map This map is populated in this function. [dx][dy] -> cost
 */
static void min_chann_global_cost_map(vtr::NdMatrix<util::Cost_Entry, 4>& distance_min_cost);

/**
 * @brief Given the src/opin map of each physical tile type, iterate over all OPINs/sources of a type and create
 * the minimum cost map across all of them for each tile type.
 */
static void min_opin_distance_cost_map(const util::t_src_opin_delays& src_opin_delays, vtr::NdMatrix<util::Cost_Entry, 5>& distance_min_cost);

/**
 * @brief Read the file and fill intra_tile_pin_primitive_pin_delay (tile_min_cost is derived from it afterwards)
 */
static void read_intra_cluster_router_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                                const std::string& file);

/**
 * @brief Write intra_tile_pin_primitive_pin_delay to the file (tile_min_cost is not serialized)
 */
static void write_intra_cluster_router_lookahead(const std::string& file,
                                                 const std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay);

/// @brief Sets the lookahead cost map entries from the smallest-delay cost entries in routing_cost_map.
static void set_lookahead_map_costs(unsigned from_layer_num,
                                    int segment_index,
                                    e_rr_type chan_type,
                                    util::t_routing_cost_map& routing_cost_map);

/// @brief Fills in missing lookahead map entries by copying the cost of the closest valid entry
static void fill_in_missing_lookahead_entries(int segment_index, e_rr_type chan_type);

/// @brief Returns a cost entry in the f_wire_cost_map that is near the specified coordinates (and preferably towards (0,0))
static util::Cost_Entry get_nearby_cost_entry(int from_layer_num, int x, int y, int to_layer_num, int segment_index, int chan_index);

/**
 * @brief Fill in the missing entry in router lookahead map
 * If there is a missing entry in the router lookahead, search among its neighbors in a 3x3 window. If there are `VALID_NEIGHBOR_NUMBER` valid entries,
 * take the average of them and fill in the missing entry.
 * @param from_layer_num The layer num of the source node
 * @param missing_dx Dx of the missing input
 * @param missing_dy Dy of the missing input
 * @param to_layer_num The layer num of the destination point
 * @param segment_index The segment index of the source node
 * @param chan_index The channel index of the source node
 * @return The cost for the missing entry
 */
static util::Cost_Entry get_nearby_cost_entry_average_neighbour(int from_layer_num,
                                                                int missing_dx,
                                                                int missing_dy,
                                                                int to_layer_num,
                                                                int segment_index,
                                                                int chan_index);

/******** Interface class member function definitions ********/
MapLookahead::MapLookahead(const t_det_routing_arch& det_routing_arch, bool is_flat, int route_verbosity, bool device_model_warnings, float interposer_base_cost_multiplier)
    : det_routing_arch_(det_routing_arch)
    , is_flat_(is_flat)
    , route_verbosity_(route_verbosity)
    , device_model_warnings_(device_model_warnings)
    , interposer_base_cost_multiplier_(interposer_base_cost_multiplier) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;
    has_interposer_cuts_ = grid.has_interposer_cuts();
    is_single_layer_ = (grid.get_num_layers() == 1);
}

float MapLookahead::get_expected_cost(RRNodeId current_node, RRNodeId target_node, const t_conn_cost_params& params, float R_upstream) const {
    const auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    e_rr_type from_rr_type = rr_graph.node_type(current_node);

    VTR_ASSERT_SAFE(rr_graph.node_type(target_node) == e_rr_type::SINK);

    if (is_flat_) {
        return get_expected_cost_flat_router(current_node, target_node, params, R_upstream);
    } else {
        if (from_rr_type == e_rr_type::CHANX || from_rr_type == e_rr_type::CHANY || from_rr_type == e_rr_type::CHANZ
            || from_rr_type == e_rr_type::SOURCE || from_rr_type == e_rr_type::OPIN) {
            // Get the total cost using the combined delay and congestion costs
            auto [delay_cost, cong_cost] = get_expected_delay_and_cong(current_node, target_node, params, R_upstream);
            return delay_cost + cong_cost;
        } else if (from_rr_type == e_rr_type::IPIN) { // Change if you're allowing route-throughs
            return (device_ctx.rr_indexed_data[RRIndexedDataId(SINK_COST_INDEX)].base_cost);
        } else if (from_rr_type == e_rr_type::MUX) {
            auto [delay_cost, cong_cost] = get_expected_delay_and_cong_mux(current_node, target_node, params, R_upstream);
            return delay_cost + cong_cost;
        } else { // Change this if you want to investigate route-throughs
            return 0.f;
        }
    }
}

/**
 * @brief Physical tile type of the tile that holds an RR node.
 */
static t_physical_tile_type_ptr node_tile_type(const DeviceGrid& grid, const RRGraphView& rr_graph, RRNodeId node) {
    return grid.get_physical_type({rr_graph.node_xlow(node),
                                   rr_graph.node_ylow(node),
                                   rr_graph.node_layer_low(node)});
}

/**
 * @brief Minimum intra-cluster cost from the target tile's root-level IPINs to the target SINK.
 *
 * target_node must be a primitive (intra-cluster) SINK: only primitive classes have a valid entry;
 * the entries at the ptc numbers of root-level classes hold ROUTER_LOOKAHEAD_NO_PATH_SENTINEL.
 */
static const util::Cost_Entry& target_sink_min_cost(const std::vector<std::vector<util::Cost_Entry>>& tile_min_cost,
                                                    const DeviceGrid& grid,
                                                    const RRGraphView& rr_graph,
                                                    RRNodeId target_node) {
    t_physical_tile_type_ptr tile = node_tile_type(grid, rr_graph, target_node);
    int ptc_num = rr_graph.node_ptc_num(target_node);
    VTR_ASSERT_SAFE(!is_class_on_tile(tile, ptc_num));
    VTR_ASSERT_SAFE(tile->index < (int)tile_min_cost.size() && ptc_num < (int)tile_min_cost[tile->index].size());
    return tile_min_cost[tile->index][ptc_num];
}

/**
 * @brief Intra-cluster costs from pin_node (an IPIN or intra-cluster OPIN) to the primitive sinks it reaches.
 */
static const std::unordered_map<int, util::Cost_Entry>& pin_to_sink_costs(const std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                                                          const DeviceGrid& grid,
                                                                          const RRGraphView& rr_graph,
                                                                          RRNodeId pin_node) {
    int tile_index = node_tile_type(grid, rr_graph, pin_node)->index;
    int ptc_num = rr_graph.node_ptc_num(pin_node);
    VTR_ASSERT_SAFE(tile_index < (int)intra_tile_pin_primitive_pin_delay.size() && ptc_num < (int)intra_tile_pin_primitive_pin_delay[tile_index].size());
    return intra_tile_pin_primitive_pin_delay[tile_index][ptc_num];
}

/**
 * @brief Weight a cost entry by criticality: {criticality * delay, (1 - criticality) * congestion}.
 */
static std::pair<float, float> criticality_weighted_cost(const t_conn_cost_params& params,
                                                         const util::Cost_Entry& cost_entry) {
    float delay_cost = params.criticality * cost_entry.delay;
    float cong_cost = (1. - params.criticality) * cost_entry.congestion;
    return {delay_cost, cong_cost};
}

float MapLookahead::get_expected_cost_flat_router(RRNodeId current_node, RRNodeId target_node, const t_conn_cost_params& params, float R_upstream) const {
    auto [delay_cost, cong_cost] = get_expected_delay_and_cong_flat_router(current_node, target_node, params, R_upstream);
    return delay_cost + cong_cost;
}

std::pair<float, float> MapLookahead::add_target_sink_cost(std::pair<float, float> root_pin_cost,
                                                           RRNodeId target_node,
                                                           const t_conn_cost_params& params) const {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    auto [delay_offset_cost, cong_offset_cost] = criticality_weighted_cost(params, target_sink_min_cost(tile_min_cost, device_ctx.grid, device_ctx.rr_graph, target_node));
    return {root_pin_cost.first + delay_offset_cost, root_pin_cost.second + cong_offset_cost};
}

std::pair<float, float> MapLookahead::cost_to_sink_in_other_tile(RRNodeId current_node,
                                                                 RRNodeId target_node,
                                                                 const t_conn_cost_params& params) const {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    auto [delta_x, delta_y] = util::get_xy_deltas(current_node, target_node);
    delta_x = abs(delta_x);
    delta_y = abs(delta_y);
    int from_layer_num = rr_graph.node_layer_low(current_node);
    int to_layer_num = rr_graph.node_layer_low(target_node);
    std::pair<float, float> wire_cost = criticality_weighted_cost(params, chann_distance_based_min_cost[from_layer_num][to_layer_num][delta_x][delta_y]);
    return add_target_sink_cost(wire_cost, target_node, params);
}

// RCV's ConnectionRouter::compute_node_cost_using_rcv() needs the delay and congestion costs to be kept separate.
// This function returns the two costs separately to allow flat routing to be compatible with RCV.
std::pair<float, float> MapLookahead::get_expected_delay_and_cong_flat_router(RRNodeId current_node, RRNodeId target_node, const t_conn_cost_params& params, float R_upstream) const {
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;
    const DeviceGrid& grid = device_ctx.grid;

    e_rr_type from_rr_type = rr_graph.node_type(current_node);

    VTR_ASSERT_SAFE(rr_graph.node_type(target_node) == e_rr_type::SINK);
    // We have not checked the multi-layer FPGA for flat routing
    VTR_ASSERT(rr_graph.node_layer_low(current_node) == rr_graph.node_layer_low(target_node));

    if (from_rr_type == e_rr_type::CHANX || from_rr_type == e_rr_type::CHANY
        || (from_rr_type == e_rr_type::OPIN && is_inter_cluster_node(rr_graph, current_node))) {
        // CHANX/CHANY and root-level OPINs: the wire lookahead only reaches the target tile's root-level pins;
        // add the intra-cluster cost to the sink
        return add_target_sink_cost(get_expected_delay_and_cong_global(current_node, target_node, params, R_upstream), target_node, params);
    } else if (from_rr_type == e_rr_type::OPIN) {
        // Intra-cluster OPIN
        if (node_in_same_physical_tile(current_node, target_node)) {
            const std::unordered_map<int, util::Cost_Entry>& pin_delays = pin_to_sink_costs(intra_tile_pin_primitive_pin_delay, grid, rr_graph, current_node);
            auto pin_delay_itr = pin_delays.find(rr_graph.node_ptc_num(target_node));
            if (pin_delay_itr == pin_delays.end()) {
                // There isn't any intra-cluster path to connect the current OPIN to the SINK, thus it has to outside.
                // The best estimation we have now, it the minimum intra-cluster delay to the sink. However, this cost is incomplete,
                // since it does not consider the cost of going outside of the cluster and, then, returning to it.
                return criticality_weighted_cost(params, target_sink_min_cost(tile_min_cost, grid, rr_graph, target_node));
            }
            return criticality_weighted_cost(params, pin_delay_itr->second);
        }
        // Since we don't know which type of wires are accessible from an OPIN inside the cluster, we use
        // distance_based_min_cost to get an estimation of the global cost, and then, add this cost to the tile_min_cost
        // to have an estimation of the cost of getting into a cluster - We don't have any estimation of the cost to get out of the cluster
        return cost_to_sink_in_other_tile(current_node, target_node, params);
    } else if (from_rr_type == e_rr_type::IPIN) {
        // Route-through is not supported and the router only pushes IPINs of the target tile (target_bb prune in
        // timing_driven_expand_neighbour, relevant_node_to_target when seeding), so the current tile's pin table
        // is the one that holds the target SINK.
        VTR_ASSERT(node_in_same_physical_tile(current_node, target_node));
        const std::unordered_map<int, util::Cost_Entry>& pin_delays = pin_to_sink_costs(intra_tile_pin_primitive_pin_delay, grid, rr_graph, current_node);
        auto pin_delay_itr = pin_delays.find(rr_graph.node_ptc_num(target_node));
        if (pin_delay_itr == pin_delays.end()) {
            return {ROUTER_LOOKAHEAD_NO_PATH_SENTINEL, ROUTER_LOOKAHEAD_NO_PATH_SENTINEL};
        }
        return criticality_weighted_cost(params, pin_delay_itr->second);
    } else if (from_rr_type == e_rr_type::SOURCE) {
        if (node_in_same_physical_tile(current_node, target_node)) {
            return {0., 0.};
        }
        return cost_to_sink_in_other_tile(current_node, target_node, params);
    } else if (from_rr_type == e_rr_type::MUX) {
        return get_expected_delay_and_cong_mux(current_node, target_node, params, R_upstream);
    } else {
        VTR_ASSERT(from_rr_type == e_rr_type::SINK);
        return {0., 0.};
    }
}

/// A node where a path leaves a group of MUX nodes (a wire or an IPIN), with the cost of reaching it.
struct t_mux_exit {
    RRNodeId node;    ///< The first non-MUX node of the path.
    float delay;      ///< Sum of the switch delays along the path, weighted by criticality.
    float congestion; ///< Sum of the base costs of the nodes after the starting mux up to `node`, weighted by (1 - criticality).
};

/**
 * @brief Finds the nodes where paths from start_mux leave the MUX nodes, with the lowest cost to reach each.
 *
 * This is a Dijkstra search that only expands MUX nodes. Local muxes are inside one tile and can feed
 * each other (also in cycles), so the search covers every chain of muxes. Every non-MUX fan-out of an
 * expanded mux is an exit. An exit can be listed several times with different costs.
 *
 * @param start_mux The MUX node where the paths start.
 * @param params Criticality used to weight the delay and congestion costs.
 */
static std::vector<t_mux_exit> find_mux_exits(RRNodeId start_mux, const t_conn_cost_params& params) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;

    struct t_mux_path {
        RRNodeId mux;
        float delay;
        float congestion;

        bool operator>(const t_mux_path& rhs) const {
            return delay + congestion > rhs.delay + rhs.congestion;
        }
    };

    std::priority_queue<t_mux_path, std::vector<t_mux_path>, std::greater<t_mux_path>> mux_queue;
    // Few muxes are reached (those of one tile), so a vector is enough
    std::vector<RRNodeId> expanded_muxes;
    std::vector<t_mux_exit> exits;

    mux_queue.push({start_mux, 0., 0.});
    while (!mux_queue.empty()) {
        t_mux_path path = mux_queue.top();
        mux_queue.pop();

        if (std::ranges::find(expanded_muxes, path.mux) != expanded_muxes.end()) {
            continue;
        }
        expanded_muxes.push_back(path.mux);

        for (t_edge_size edge : rr_graph.edges(path.mux)) {
            RRNodeId next_node = rr_graph.edge_sink_node(path.mux, edge);
            RRSwitchId switch_id = RRSwitchId(rr_graph.edge_switch(path.mux, edge));

            float delay = path.delay + params.criticality * rr_graph.rr_switch_inf(switch_id).Tdel_max;
            float congestion = path.congestion + (1. - params.criticality) * device_ctx.rr_indexed_data[rr_graph.node_cost_index(next_node)].base_cost;

            if (rr_graph.node_type(next_node) == e_rr_type::MUX) {
                mux_queue.push({next_node, delay, congestion});
            } else {
                exits.push_back({next_node, delay, congestion});
            }
        }
    }

    return exits;
}

std::pair<float, float> MapLookahead::get_expected_delay_and_cong_mux(RRNodeId mux_node,
                                                                      RRNodeId target_node,
                                                                      const t_conn_cost_params& params,
                                                                      float R_upstream) const {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

    float best_delay_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
    float best_cong_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;

    for (const t_mux_exit& exit : find_mux_exits(mux_node, params)) {
        e_rr_type exit_type = rr_graph.node_type(exit.node);

        if (exit_type == e_rr_type::IPIN) {
            // Route-through is not supported, so only the pins of the target's tile lead to the target
            if (!node_in_same_physical_tile(exit.node, target_node)) {
                continue;
            }
        } else if (exit_type != e_rr_type::CHANX && exit_type != e_rr_type::CHANY && exit_type != e_rr_type::CHANZ) {
            continue;
        }

        // The estimate from the exit node starts after the exit node; the cost of reaching it is in `exit`
        auto [exit_delay_cost, exit_cong_cost] = get_expected_delay_and_cong(exit.node, target_node, params, R_upstream);
        if (exit_delay_cost == ROUTER_LOOKAHEAD_NO_PATH_SENTINEL || exit_cong_cost == ROUTER_LOOKAHEAD_NO_PATH_SENTINEL) {
            continue;
        }

        float delay_cost = exit.delay + exit_delay_cost;
        float cong_cost = exit.congestion + exit_cong_cost;
        if (delay_cost + cong_cost < best_delay_cost + best_cong_cost) {
            best_delay_cost = delay_cost;
            best_cong_cost = cong_cost;
        }
    }

    return {best_delay_cost, best_cong_cost};
}

/******** Function Definitions ********/
/* queries the lookahead_map (should have been computed prior to routing) to get the expected cost
 * from the specified source to the specified target */
std::pair<float, float> MapLookahead::get_expected_delay_and_cong(RRNodeId from_node, RRNodeId to_node, const t_conn_cost_params& params, float R_upstream) const {
    if (is_flat_) {
        return get_expected_delay_and_cong_flat_router(from_node, to_node, params, R_upstream);
    }
    return get_expected_delay_and_cong_global(from_node, to_node, params, R_upstream);
}

std::pair<float, float> MapLookahead::get_expected_delay_and_cong_global(RRNodeId from_node, RRNodeId to_node, const t_conn_cost_params& params, float R_upstream) const {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;

    // The layer array is separate from the node data, so skip reading it when every node is on layer 0.
    int from_layer_num = 0;
    int to_layer_num = 0;
    if (!is_single_layer_) {
        from_layer_num = rr_graph.node_layer_low(from_node);
        to_layer_num = rr_graph.node_layer_low(to_node);
    }
    auto [delta_x, delta_y] = util::get_xy_deltas(from_node, to_node);
    delta_x = abs(delta_x);
    delta_y = abs(delta_y);

    float expected_delay_cost = std::numeric_limits<float>::infinity();
    float expected_cong_cost = std::numeric_limits<float>::infinity();

    e_rr_type from_type = rr_graph.node_type(from_node);
    if (from_type == e_rr_type::SOURCE || from_type == e_rr_type::OPIN) {
        // When estimating costs from a SOURCE/OPIN we look-up to find which wire types (and the
        // cost to reach them) in src_opin_delays. Once we know what wire types are
        // reachable, we query the f_wire_cost_map (i.e. the wire lookahead) to get the final
        // delay to reach the sink.

        t_physical_tile_type_ptr from_tile_type = device_ctx.grid.get_physical_type({rr_graph.node_xlow(from_node),
                                                                                     rr_graph.node_ylow(from_node),
                                                                                     from_layer_num});

        auto from_tile_index = std::distance(&device_ctx.physical_tile_types[0], from_tile_type);
        int from_ptc = rr_graph.node_ptc_num(from_node);

        // We could reach the sink by using an intermediate wire on any reachable layer. We consider all these options and return the minimum cost one.
        // get_cost_from_src_opin iterates over all routing segments passed to it (the first argument) and returns
        // the minimum cost among them. In the following for loop, we iterate over each layer and pass it the
        // routing segments on that layer reachable from the OPIN/SOURCE to segments on that layer. This for loop then calculates and returns
        // the minimum cost from the given OPIN/SOURCE to the specified SINK considering routing options across all layers.
        for (size_t layer_num = 0; layer_num < device_ctx.grid.get_num_layers(); layer_num++) {
            const auto [this_delay_cost, this_cong_cost] = util::get_cost_from_src_opin(src_opin_delays[from_layer_num][from_tile_index][from_ptc][layer_num],
                                                                                        delta_x,
                                                                                        delta_y,
                                                                                        to_layer_num,
                                                                                        get_wire_cost_entry);
            expected_delay_cost = std::min(expected_delay_cost, this_delay_cost);
            expected_cong_cost = std::min(expected_cong_cost, this_cong_cost);
        }
    } else if (from_type == e_rr_type::CHANX || from_type == e_rr_type::CHANY || from_type == e_rr_type::CHANZ) {
        // When estimating costs from a wire, we directly look-up the result in the wire lookahead (f_wire_cost_map)

        // For CHANZ nodes, if the direction is
        // 1) Incremental --> `chanz_node` now drives other nodes on node_layer_high(chanz_node).
        // 2) Decremental --> `chanz_node` now drives other nodes on node_layer_low(chanz_node).
        // 3) Bidirectional --> `chanz_node` now drives other nodes on both layers, so we choose the target layer
        if (from_type == e_rr_type::CHANZ) {
            Direction chanz_node_dir = rr_graph.node_direction(from_node);
            if (chanz_node_dir == Direction::INC) {
                from_layer_num = rr_graph.node_layer_high(from_node);
            } else if (chanz_node_dir == Direction::BIDIR) {
                from_layer_num = to_layer_num;
            }
        }

        RRIndexedDataId from_cost_index = rr_graph.node_cost_index(from_node);
        int from_seg_index = device_ctx.rr_indexed_data[from_cost_index].seg_index;

        VTR_ASSERT(from_seg_index >= 0);

        // Now get the expected cost from our lookahead map
        util::Cost_Entry cost_entry = get_wire_cost_entry(from_type,
                                                          from_seg_index,
                                                          from_layer_num,
                                                          delta_x,
                                                          delta_y,
                                                          to_layer_num);

        expected_delay_cost = cost_entry.delay;
        expected_cong_cost = cost_entry.congestion;
    } else if (from_type == e_rr_type::IPIN) { // Change if you're allowing route-throughs
        return std::make_pair(0., device_ctx.rr_indexed_data[RRIndexedDataId(SINK_COST_INDEX)].base_cost);
    } else if (from_type == e_rr_type::MUX) {
        // The estimate is built from the mux's fan-out nodes, whose estimates already include the interposer cost
        return get_expected_delay_and_cong_mux(from_node, to_node, params, R_upstream);
    } else { // Change this if you want to investigate route-throughs
        return std::make_pair(0., 0.);
    }

    if (has_interposer_cuts_) {
        VTR_ASSERT_SAFE(interposer_lookahead_);
        auto [interposer_delay, interposer_cong_cost] = interposer_lookahead_->get_interposer_lookahead_cost(from_node, to_node);
        expected_delay_cost += interposer_delay;
        expected_cong_cost += interposer_cong_cost;
    }

    VTR_ASSERT_SAFE_MSG(std::isfinite(expected_delay_cost),
                        vtr::string_fmt("Lookahead failed to estimate cost from %s: %s",
                                        rr_node_arch_name(from_node, is_flat_).c_str(),
                                        describe_rr_node(rr_graph,
                                                         device_ctx.grid,
                                                         device_ctx.rr_indexed_data,
                                                         from_node,
                                                         is_flat_)
                                            .c_str())
                            .c_str());

    expected_delay_cost *= params.criticality;
    expected_cong_cost *= (1.0f - params.criticality);

    return std::make_pair(expected_delay_cost, expected_cong_cost);
}

void MapLookahead::compute(const std::vector<t_segment_inf>& segment_inf) {
    vtr::ScopedStartFinishTimer timer("Computing router lookahead map");

    // First compute the delay map when starting from the various wire types
    // (CHANX/CHANY/CHANZ) in the routing architecture
    compute_router_wire_lookahead(segment_inf, route_verbosity_, device_model_warnings_);

    //Next, compute which wire types are accessible (and the cost to reach them)
    //from the different physical tile type's SOURCEs & OPINs
    this->src_opin_delays = util::compute_router_src_opin_lookahead(is_flat_, route_verbosity_, device_model_warnings_);

    min_chann_global_cost_map(chann_distance_based_min_cost);
    min_opin_distance_cost_map(src_opin_delays, opin_distance_based_min_cost);

    const DeviceGrid& grid = g_vpr_ctx.device().grid;
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

    if (has_interposer_cuts_) {
        interposer_lookahead_.emplace(rr_graph, grid, g_vpr_ctx.device(), interposer_base_cost_multiplier_);
    }
}

void MapLookahead::compute_intra_tile() {
    is_flat_ = true;
    vtr::ScopedStartFinishTimer timer("Computing tile lookahead");
    VTR_ASSERT(intra_tile_pin_primitive_pin_delay.empty());
    VTR_ASSERT(tile_min_cost.empty());

    compute_tiles_lookahead(intra_tile_pin_primitive_pin_delay,
                            tile_min_cost,
                            det_routing_arch_,
                            g_vpr_ctx.device());
}

void MapLookahead::read(const std::string& file) {
    read_router_lookahead(file);

    //Next, compute which wire types are accessible (and the cost to reach them)
    //from the different physical tile type's SOURCEs & OPINs
    this->src_opin_delays = util::compute_router_src_opin_lookahead(is_flat_, route_verbosity_, device_model_warnings_);

    min_chann_global_cost_map(chann_distance_based_min_cost);
    min_opin_distance_cost_map(src_opin_delays, opin_distance_based_min_cost);
}

void MapLookahead::read_intra_cluster(const std::string& file) {
    vtr::ScopedStartFinishTimer timer("Loading router intra cluster lookahead map");
    is_flat_ = true;
    // Maps related to global resources should not be empty
    VTR_ASSERT(!f_wire_cost_map.empty());
    read_intra_cluster_router_lookahead(intra_tile_pin_primitive_pin_delay,
                                        file);

    const auto& tiles = g_vpr_ctx.device().physical_tile_types;
    tile_min_cost.resize(tiles.size());
    for (const auto& tile : tiles) {
        if (is_empty_type(&tile)) {
            continue;
        }
        store_min_cost_to_sinks(tile_min_cost,
                                &tile,
                                intra_tile_pin_primitive_pin_delay);
    }
}

void MapLookahead::write(const std::string& file_name) const {
    if (vtr::check_file_name_extension(file_name, ".csv")) {
        std::vector<int> wire_cost_map_size(f_wire_cost_map.ndims());
        for (size_t i = 0; i < f_wire_cost_map.ndims(); ++i) {
            wire_cost_map_size[i] = static_cast<int>(f_wire_cost_map.dim_size(i));
        }
        dump_readable_router_lookahead_map(file_name, wire_cost_map_size, get_wire_cost_entry);
    } else {
        VTR_ASSERT(vtr::check_file_name_extension(file_name, ".capnp") || vtr::check_file_name_extension(file_name, ".bin"));
        write_router_lookahead(file_name);
    }
}

void MapLookahead::write_intra_cluster(const std::string& file) const {
    write_intra_cluster_router_lookahead(file,
                                         intra_tile_pin_primitive_pin_delay);
}

/******** Function Definitions ********/

static util::Cost_Entry get_wire_cost_entry(e_rr_type rr_type, int seg_index, int from_layer_num, int delta_x, int delta_y, int to_layer_num) {
    VTR_ASSERT_SAFE(rr_type == e_rr_type::CHANX || rr_type == e_rr_type::CHANY || rr_type == e_rr_type::CHANZ);
    VTR_ASSERT_SAFE(from_layer_num < static_cast<int>(f_wire_cost_map.dim_size(0)));
    VTR_ASSERT_SAFE(to_layer_num < static_cast<int>(f_wire_cost_map.dim_size(1)));
    VTR_ASSERT_SAFE(seg_index < static_cast<int>(f_wire_cost_map.dim_size(3)));
    VTR_ASSERT_SAFE(delta_x < static_cast<int>(f_wire_cost_map.dim_size(4)));
    VTR_ASSERT_SAFE(delta_y < static_cast<int>(f_wire_cost_map.dim_size(5)));

    const int chan_index = util::chan_type_to_index(rr_type);
    return f_wire_cost_map[from_layer_num][to_layer_num][chan_index][seg_index][delta_x][delta_y];
}

static void compute_router_wire_lookahead(const std::vector<t_segment_inf>& segment_inf_vec,
                                          int route_verbosity,
                                          bool device_model_warnings) {
    vtr::ScopedStartFinishTimer timer("Computing wire lookahead");

    const auto& device_ctx = g_vpr_ctx.device();
    const auto& grid = device_ctx.grid;

    const size_t num_layers = grid.get_num_layers();
    // The wire look-ahead table has dimension for channel type.
    // In 3-d architectures we have three channel types: CHANX, CHANY, and CHANZ.
    // In 2-d architectures we only have two channel types: CHANX and CHANY.
    // The size of this dimension is determined based on how many layers are available
    // in the architecture.
    const size_t chan_type_dim_size = (num_layers == 1) ? 2 : 3;

    //Re-allocate
    f_wire_cost_map = t_wire_cost_map({num_layers,
                                       num_layers,
                                       chan_type_dim_size,
                                       segment_inf_vec.size(),
                                       device_ctx.grid.width(),
                                       device_ctx.grid.height()});

    int longest_seg_length = 0;
    for (const t_segment_inf& seg_inf : segment_inf_vec) {
        // longest_seg_length only cares about segments that exist in normal routing wires
        // Exclude segment types with 0 frequency e.g. scatter gather segments and unused segments
        // these wires can be long, and including them can move us too far from the edge of the die
        // and lead to missing data for long distance connections in the lookahead.
        if (seg_inf.frequency != 0) {
            longest_seg_length = std::max(longest_seg_length, seg_inf.length);
        }
    }

    // Profile each wire segment type
    for (size_t from_layer_num = 0; from_layer_num < num_layers; from_layer_num++) {
        for (const t_segment_inf& segment_inf : segment_inf_vec) {
            std::vector<e_rr_type> chan_types;
            if (segment_inf.parallel_axis == e_parallel_axis::X_AXIS) {
                chan_types.push_back(e_rr_type::CHANX);
            } else if (segment_inf.parallel_axis == e_parallel_axis::Y_AXIS) {
                chan_types.push_back(e_rr_type::CHANY);
            } else if (segment_inf.parallel_axis == e_parallel_axis::Z_AXIS) {
                chan_types.push_back(e_rr_type::CHANZ);
            } else {
                VTR_ASSERT(segment_inf.parallel_axis == e_parallel_axis::BOTH_AXIS);
                // Both for BOTH_AXIS segments and special segments such as clock_networks we want to search in both directions.
                chan_types.insert(chan_types.end(), {e_rr_type::CHANX, e_rr_type::CHANY});
            }

            for (e_rr_type chan_type : chan_types) {
                util::t_routing_cost_map routing_cost_map = util::get_routing_cost_map(longest_seg_length,
                                                                                       from_layer_num,
                                                                                       chan_type,
                                                                                       segment_inf,
                                                                                       std::unordered_map<int, std::unordered_set<int>>(),
                                                                                       /*sample_all_locs=*/true,
                                                                                       route_verbosity,
                                                                                       device_model_warnings);
                if (routing_cost_map.empty()) {
                    continue;
                }

                // store the smallest-delay cost entry at each coordinate in the lookahead cost map
                set_lookahead_map_costs(from_layer_num, segment_inf.seg_index, chan_type, routing_cost_map);

                // Fill in missing entries in the lookahead cost map by copying the closest cost entries (cost map was computed based on
                // a reference coordinate > (0,0) so some entries that represent a cross-chip distance have not been computed)
                fill_in_missing_lookahead_entries(segment_inf.seg_index, chan_type);
            }
        }
    }
}

static void set_lookahead_map_costs(unsigned from_layer_num,
                                    int segment_index,
                                    e_rr_type chan_type,
                                    util::t_routing_cost_map& routing_cost_map) {
    const int chan_index = util::chan_type_to_index(chan_type);

    // copy the smallest-delay cost entries from routing_cost_map into the lookahead cost map
    for (unsigned to_layer = 0; to_layer < routing_cost_map.dim_size(0); to_layer++) {
        for (unsigned ix = 0; ix < routing_cost_map.dim_size(1); ix++) {
            for (unsigned iy = 0; iy < routing_cost_map.dim_size(2); iy++) {
                f_wire_cost_map[from_layer_num][to_layer][chan_index][segment_index][ix][iy] = routing_cost_map[to_layer][ix][iy];
            }
        }
    }
}

static void fill_in_missing_lookahead_entries(int segment_index, e_rr_type chan_type) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();

    const int chan_index = util::chan_type_to_index(chan_type);

    const int num_layers = device_ctx.grid.get_num_layers();
    const int grid_width = device_ctx.grid.width();
    const int grid_height = device_ctx.grid.height();

    // Find missing cost entries and fill them in by copying a nearby cost entry
    for (int from_layer_num = 0; from_layer_num < num_layers; from_layer_num++) {
        for (int to_layer_num = 0; to_layer_num < num_layers; ++to_layer_num) {
            for (int ix = 0; ix < grid_width; ix++) {
                for (int iy = 0; iy < grid_height; iy++) {
                    util::Cost_Entry cost_entry = f_wire_cost_map[from_layer_num][to_layer_num][chan_index][segment_index][ix][iy];

                    if (std::isnan(cost_entry.delay) && std::isnan(cost_entry.congestion)) {
                        util::Cost_Entry copied_entry = get_nearby_cost_entry_average_neighbour(from_layer_num,
                                                                                                ix,
                                                                                                iy,
                                                                                                to_layer_num,
                                                                                                segment_index,
                                                                                                chan_index);
                        f_wire_cost_map[from_layer_num][to_layer_num][chan_index][segment_index][ix][iy] = copied_entry;
                    }
                }
            }
        }
    }
}

/* returns a cost entry in the f_wire_cost_map that is near the specified coordinates (and preferably towards (0,0)) */
static util::Cost_Entry get_nearby_cost_entry(int from_layer_num, int x, int y, int to_layer_num, int segment_index, int chan_index) {
    /* compute the slope from x,y to 0,0 and then move towards 0,0 by one unit to get the coordinates
     * of the cost entry to be copied */

    //VTR_ASSERT(x > 0 || y > 0); //Assertion fails in practise. TODO: debug

    float slope;
    if (x == 0) {
        slope = 1e12; //just a really large number
    } else if (y == 0) {
        slope = 1e-12; //just a really small number
    } else {
        slope = (float)y / (float)x;
    }

    int copy_x, copy_y;
    if (slope >= 1.0) {
        copy_y = y - 1;
        copy_x = vtr::nint((float)y / slope);
    } else {
        copy_x = x - 1;
        copy_y = vtr::nint((float)x * slope);
    }

    copy_y = std::max(copy_y, 0); //Clip to zero
    copy_x = std::max(copy_x, 0); //Clip to zero

    util::Cost_Entry copy_entry = f_wire_cost_map[from_layer_num][to_layer_num][chan_index][segment_index][copy_x][copy_y];

    /* if the entry to be copied is also empty, recurse */
    if (std::isnan(copy_entry.delay) && std::isnan(copy_entry.congestion)) {
        if (copy_x == 0 && copy_y == 0) {
            copy_entry = util::Cost_Entry(0., 0.); //(0, 0) entry is invalid so set zero to terminate recursion
            // set zero if the source and sink nodes are on the same layer. If they are not, it means that there is no connection from the source node to
            // the other layer. This means that the connection should be set to a very large number
            if (from_layer_num == to_layer_num) {
                copy_entry = util::Cost_Entry(0., 0.);
            } else {
                copy_entry = util::Cost_Entry(ROUTER_LOOKAHEAD_NO_PATH_SENTINEL, ROUTER_LOOKAHEAD_NO_PATH_SENTINEL);
            }
        } else {
            copy_entry = get_nearby_cost_entry(from_layer_num, copy_x, copy_y, to_layer_num, segment_index, chan_index);
        }
    }

    return copy_entry;
}

static util::Cost_Entry get_nearby_cost_entry_average_neighbour(int from_layer_num,
                                                                int missing_dx,
                                                                int missing_dy,
                                                                int to_layer_num,
                                                                int segment_index,
                                                                int chan_index) {
    // Make sure that the given location doesn't have a valid entry
    VTR_ASSERT(std::isnan(f_wire_cost_map[from_layer_num][to_layer_num][chan_index][segment_index][missing_dx][missing_dy].delay));
    VTR_ASSERT(std::isnan(f_wire_cost_map[from_layer_num][to_layer_num][chan_index][segment_index][missing_dx][missing_dy].congestion));

    int neighbour_num = 0;                  // Number of neighbours with valid entry
    float neighbour_delay_sum = 0;          // Acc of valid delay costs
    float neighbour_cong_sum = 0;           // Acc of valid congestion costs
    std::array<int, 3> window = {-1, 0, 1}; // Average window size
    for (int dx : window) {
        int neighbour_x = missing_dx + dx;
        if (neighbour_x < 0 || neighbour_x >= (int)f_wire_cost_map.dim_size(4)) {
            continue;
        }
        for (int dy : window) {
            int neighbour_y = missing_dy + dy;
            if (neighbour_y < 0 || neighbour_y >= (int)f_wire_cost_map.dim_size(5)) {
                continue;
            }
            util::Cost_Entry copy_entry = f_wire_cost_map[from_layer_num][to_layer_num][chan_index][segment_index][neighbour_x][neighbour_y];
            if (std::isnan(copy_entry.delay) || std::isnan(copy_entry.congestion)) {
                continue;
            }
            neighbour_delay_sum += copy_entry.delay;
            neighbour_cong_sum += copy_entry.congestion;
            neighbour_num += 1;
        }
    }

    // Store the average only if there are enough number of neighbours with valid entry
    if (neighbour_num >= VALID_NEIGHBOR_NUMBER) {
        return {neighbour_delay_sum / static_cast<float>(neighbour_num),
                neighbour_cong_sum / static_cast<float>(neighbour_num)};
    } else {
        // If there are not enough neighbours with valid entry, retrieve to the previous way of getting the missing cost
        return get_nearby_cost_entry(from_layer_num, missing_dx, missing_dy, to_layer_num, segment_index, chan_index);
    }
}

static void compute_tiles_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                    std::vector<std::vector<util::Cost_Entry>>& tile_min_cost,
                                    const t_det_routing_arch& det_routing_arch,
                                    const DeviceContext& device_ctx) {
    const auto& tiles = device_ctx.physical_tile_types;

    intra_tile_pin_primitive_pin_delay.resize(tiles.size());
    tile_min_cost.resize(tiles.size());

    for (const auto& tile : tiles) {
        if (is_empty_type(&tile)) {
            continue;
        }

        compute_tile_lookahead(intra_tile_pin_primitive_pin_delay,
                               &tile,
                               det_routing_arch,
                               device_ctx.delayless_switch_idx);
        store_min_cost_to_sinks(tile_min_cost,
                                &tile,
                                intra_tile_pin_primitive_pin_delay);
    }
}

static void compute_tile_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                   t_physical_tile_type_ptr physical_tile,
                                   const t_det_routing_arch& det_routing_arch,
                                   const int delayless_switch) {
    RRGraphBuilder rr_graph_builder;

    t_physical_tile_loc tile_loc(1, 1, 0);

    build_tile_rr_graph(rr_graph_builder,
                        det_routing_arch,
                        physical_tile,
                        tile_loc,
                        delayless_switch);

    RRGraphView rr_graph{rr_graph_builder.rr_nodes(),
                         rr_graph_builder.node_lookup(),
                         rr_graph_builder.rr_node_metadata(),
                         rr_graph_builder.rr_edge_metadata(),
                         g_vpr_ctx.device().rr_indexed_data,
                         g_vpr_ctx.device().rr_rc_data,
                         rr_graph_builder.rr_segments(),
                         rr_graph_builder.rr_switch()};

    util::t_ipin_primitive_sink_delays pin_delays = util::compute_intra_tile_dijkstra(rr_graph,
                                                                                      physical_tile,
                                                                                      tile_loc);

    VTR_ASSERT(intra_tile_pin_primitive_pin_delay[physical_tile->index].empty());
    intra_tile_pin_primitive_pin_delay[physical_tile->index] = std::move(pin_delays);

    rr_graph_builder.clear();
}

static void store_min_cost_to_sinks(std::vector<std::vector<util::Cost_Entry>>& tile_min_cost,
                                    t_physical_tile_type_ptr physical_tile,
                                    const std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay) {
    const util::t_ipin_primitive_sink_delays& tile_pin_delays = intra_tile_pin_primitive_pin_delay[physical_tile->index];

    // Entries whose ptc number is not a primitive sink of the tile keep the no-path sentinel and are never queried
    std::vector<util::Cost_Entry>& min_cost_arr = tile_min_cost[physical_tile->index];
    VTR_ASSERT(min_cost_arr.empty());
    min_cost_arr.resize(get_tile_class_max_ptc(physical_tile, /*is_flat=*/true),
                        util::Cost_Entry(ROUTER_LOOKAHEAD_NO_PATH_SENTINEL,
                                         ROUTER_LOOKAHEAD_NO_PATH_SENTINEL));

    for (auto& primitive_sink_pair : physical_tile->primitive_class_inf) {
        int primitive_sink = primitive_sink_pair.first;
        auto min_cost = util::Cost_Entry(ROUTER_LOOKAHEAD_NO_PATH_SENTINEL,
                                         ROUTER_LOOKAHEAD_NO_PATH_SENTINEL);

        for (int pin_physical_num = 0; pin_physical_num < physical_tile->num_pins; pin_physical_num++) {
            if (get_pin_type_from_pin_physical_num(physical_tile, pin_physical_num) != e_pin_type::RECEIVER) {
                continue;
            }
            const auto& pin_delays = tile_pin_delays[pin_physical_num];
            if (pin_delays.find(primitive_sink) != pin_delays.end()) {
                auto pin_cost = pin_delays.at(primitive_sink);
                if (pin_cost.delay < min_cost.delay) {
                    min_cost = pin_cost;
                }
            }
        }
        VTR_ASSERT(primitive_sink < (int)min_cost_arr.size());
        min_cost_arr[primitive_sink] = min_cost;
    }
}

static void min_chann_global_cost_map(vtr::NdMatrix<util::Cost_Entry, 4>& distance_min_cost) {
    int num_layers = g_vpr_ctx.device().grid.get_num_layers();
    int width = (int)g_vpr_ctx.device().grid.width();
    int height = (int)g_vpr_ctx.device().grid.height();
    distance_min_cost.resize({static_cast<unsigned long>(num_layers),
                              static_cast<unsigned long>(num_layers),
                              static_cast<unsigned long>(width),
                              static_cast<unsigned long>(height)});

    for (int from_layer_num = 0; from_layer_num < num_layers; from_layer_num++) {
        for (int to_layer_num = 0; to_layer_num < num_layers; to_layer_num++) {
            for (int dx = 0; dx < width; dx++) {
                for (int dy = 0; dy < height; dy++) {
                    util::Cost_Entry min_cost(std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
                    for (int chan_idx = 0; chan_idx < (int)f_wire_cost_map.dim_size(2); chan_idx++) {
                        for (int seg_idx = 0; seg_idx < (int)f_wire_cost_map.dim_size(3); seg_idx++) {
                            auto cost = util::Cost_Entry(f_wire_cost_map[from_layer_num][to_layer_num][chan_idx][seg_idx][dx][dy].delay,
                                                         f_wire_cost_map[from_layer_num][to_layer_num][chan_idx][seg_idx][dx][dy].congestion);
                            if (cost.delay < min_cost.delay) {
                                min_cost.delay = cost.delay;
                                min_cost.congestion = cost.congestion;
                            }
                        }
                    }
                    distance_min_cost[from_layer_num][to_layer_num][dx][dy] = min_cost;
                }
            }
        }
    }
}

static void min_opin_distance_cost_map(const util::t_src_opin_delays& src_opin_delays, vtr::NdMatrix<util::Cost_Entry, 5>& distance_min_cost) {
    // This function calculates and stores the minimum cost to reach a point on layer `n_sink`, which is `dx` and `dy` further from the current point
    // on layer `n_source` and is located on physical tile type `t`. To compute this cost, the function iterates over all output pins of tile `t`,
    // and for each pin, iterates over all segment types accessible by it. It then determines and stores the minimum cost to the destination point.
    // "src_opin_delays" stores the routing segments accessible by each OPIN of each physical type on each layer. After getting the accessible segment types,
    // "get_wire_cost_entry" is called to get the cost from that segment type to the destination point.
    int num_tile_types = g_vpr_ctx.device().physical_tile_types.size();
    int num_layers = g_vpr_ctx.device().grid.get_num_layers();
    int width = (int)g_vpr_ctx.device().grid.width();
    int height = (int)g_vpr_ctx.device().grid.height();
    distance_min_cost.resize({static_cast<unsigned long>(num_tile_types),
                              static_cast<unsigned long>(num_layers),
                              static_cast<unsigned long>(num_layers),
                              static_cast<unsigned long>(width),
                              static_cast<unsigned long>(height)});

    for (int tile_type_idx = 0; tile_type_idx < num_tile_types; tile_type_idx++) {
        for (int from_layer_num = 0; from_layer_num < num_layers; from_layer_num++) {
            for (int to_layer_num = 0; to_layer_num < num_layers; to_layer_num++) {
                for (int dx = 0; dx < width; dx++) {
                    for (int dy = 0; dy < height; dy++) {
                        util::Cost_Entry min_cost(std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity());
                        for (const auto& tile_opin_map : src_opin_delays[from_layer_num][tile_type_idx]) {
                            float expected_delay_cost = std::numeric_limits<float>::infinity();
                            float expected_cong_cost = std::numeric_limits<float>::infinity();

                            for (const auto& layer_src_opin_delay_map : tile_opin_map) {
                                float layer_expected_delay_cost = std::numeric_limits<float>::infinity();
                                float layer_expected_cong_cost = std::numeric_limits<float>::infinity();
                                if (layer_src_opin_delay_map.empty()) {
                                    layer_expected_delay_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
                                    layer_expected_cong_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
                                } else {
                                    for (const auto& kv : layer_src_opin_delay_map) {
                                        const util::t_reachable_wire_inf& reachable_wire_inf = kv.second;
                                        if (reachable_wire_inf.wire_rr_type == e_rr_type::SINK) {
                                            continue;
                                        }

                                        util::Cost_Entry wire_cost_entry = get_wire_cost_entry(reachable_wire_inf.wire_rr_type,
                                                                                               reachable_wire_inf.wire_seg_index,
                                                                                               reachable_wire_inf.layer_number,
                                                                                               dx,
                                                                                               dy,
                                                                                               to_layer_num);

                                        float this_delay_cost = reachable_wire_inf.delay + wire_cost_entry.delay;
                                        float this_cong_cost = reachable_wire_inf.congestion + wire_cost_entry.congestion;

                                        layer_expected_delay_cost = std::min(layer_expected_delay_cost, this_delay_cost);
                                        layer_expected_cong_cost = std::min(layer_expected_cong_cost, this_cong_cost);
                                    }
                                }
                                expected_delay_cost = std::min(expected_delay_cost, layer_expected_delay_cost);
                                expected_cong_cost = std::min(expected_cong_cost, layer_expected_cong_cost);
                            }

                            if (expected_delay_cost < min_cost.delay) {
                                min_cost.delay = expected_delay_cost;
                                min_cost.congestion = expected_cong_cost;
                            }
                        }
                        distance_min_cost[tile_type_idx][from_layer_num][to_layer_num][dx][dy] = min_cost;
                    }
                }
            }
        }
    }
}

//
// When writing capnp targeted serialization, always allow compilation when
// VTR_ENABLE_CAPNPROTO=OFF.  Generally this means throwing an exception
// instead.
//
#ifndef VTR_ENABLE_CAPNPROTO

#define DISABLE_ERROR                               \
    "is disabled because VTR_ENABLE_CAPNPROTO=OFF." \
    "Re-compile with CMake option VTR_ENABLE_CAPNPROTO=ON to enable."

void read_router_lookahead(const std::string& /*file*/) {
    VPR_THROW(VPR_ERROR_PLACE, "MapLookahead::read_router_lookahead " DISABLE_ERROR);
}

void write_router_lookahead(const std::string& /*file*/) {
    VPR_THROW(VPR_ERROR_PLACE, "MapLookahead::write_router_lookahead " DISABLE_ERROR);
}

static void read_intra_cluster_router_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& /*intra_tile_pin_primitive_pin_delay*/,
                                                const std::string& /*file*/) {
    VPR_THROW(VPR_ERROR_PLACE, "MapLookahead::read_intra_cluster_router_lookahead " DISABLE_ERROR);
}

static void write_intra_cluster_router_lookahead(const std::string& /*file*/,
                                                 const std::vector<util::t_ipin_primitive_sink_delays>& /*intra_tile_pin_primitive_pin_delay*/) {
    VPR_THROW(VPR_ERROR_PLACE, "MapLookahead::write_intra_cluster_router_lookahead " DISABLE_ERROR);
}

#else /* VTR_ENABLE_CAPNPROTO */

static void ToCostEntry(util::Cost_Entry* out, const VprMapCostEntry::Reader& in) {
    out->delay = in.getDelay();
    out->congestion = in.getCongestion();
}

static void FromCostEntry(VprMapCostEntry::Builder* out, const util::Cost_Entry& in) {
    out->setDelay(in.delay);
    out->setCongestion(in.congestion);
}

static void toIntEntry(std::vector<int>& out,
                       int idx,
                       const int& cost) {
    out[idx] = cost;
}

static void fromIntEntry(::capnp::List<int64_t, ::capnp::Kind::PRIMITIVE>::Builder& out,
                         int idx,
                         const int& cost) {
    out.set(idx, cost);
}

static void toPairEntry(std::unordered_map<int, util::Cost_Entry>& map_out,
                        const int& key,
                        const VprMapCostEntry::Reader& cap_cost) {
    VTR_ASSERT(map_out.find(key) == map_out.end());
    util::Cost_Entry cost(cap_cost.getDelay(), cap_cost.getCongestion());
    map_out[key] = cost;
}

static void fromPairEntry(::capnp::List<int64_t, ::capnp::Kind::PRIMITIVE>::Builder& out_key,
                          ::capnp::List<::VprMapCostEntry, ::capnp::Kind::STRUCT>::Builder& out_val,
                          int flat_idx,
                          const int& key,
                          const util::Cost_Entry& cost) {
    out_key.set(flat_idx, key);
    out_val[flat_idx].setDelay(cost.delay);
    out_val[flat_idx].setCongestion(cost.congestion);
}

static void getIntraClusterArrayFlatSize(int& num_tile_types,
                                         int& num_pins,
                                         int& num_sinks,
                                         const std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay) {
    const auto& physical_tile_types = g_vpr_ctx.device().physical_tile_types;
    num_tile_types = (int)physical_tile_types.size();

    num_pins = 0;
    for (const util::t_ipin_primitive_sink_delays& tile_pin_delays : intra_tile_pin_primitive_pin_delay) {
        num_pins += (int)tile_pin_delays.size();
    }

    num_sinks = 0;
    for (const util::t_ipin_primitive_sink_delays& tile_pin_delays : intra_tile_pin_primitive_pin_delay) {
        for (const std::unordered_map<int, util::Cost_Entry>& pin_sink : tile_pin_delays) {
            num_sinks += (int)pin_sink.size();
        }
    }
}

/**
 * @brief Number of pins (rows) in a tile type's intra-cluster table (0 for the EMPTY type, which has no table).
 */
static int flat_tile_pin_count(t_physical_tile_type_ptr tile) {
    return is_empty_type(tile) ? 0 : get_tile_pin_max_ptc(tile, /*is_flat=*/true);
}

static void read_intra_cluster_router_lookahead(std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay,
                                                const std::string& file) {
    MmapFile f(file);

    /* Increase reader limit to 1G words to allow for large files. */
    ::capnp::ReaderOptions opts = default_large_capnp_opts();
    ::capnp::FlatArrayMessageReader reader(f.getData(), opts);

    auto map = reader.getRoot<VprIntraClusterLookahead>();

    std::vector<int> physical_tile_num_pin_arr;
    toVector<int64_t, int>(physical_tile_num_pin_arr,
                           map.getPhysicalTileNumPins(),
                           toIntEntry);

    // Validate against the current device to prevent invalid tile and pin indices
    // from causing out-of-bounds table accesses.
    const std::vector<t_physical_tile_type>& tiles = g_vpr_ctx.device().physical_tile_types;
    if (physical_tile_num_pin_arr.size() != tiles.size()) {
        VPR_THROW(VPR_ERROR_ROUTE,
                  "Intra-cluster router lookahead file (--read_intra_cluster_router_lookahead) describes %zu "
                  "physical tile types but the current architecture has %zu; the file was written for a "
                  "different architecture",
                  physical_tile_num_pin_arr.size(), tiles.size());
    }
    for (size_t tile_idx = 0; tile_idx < tiles.size(); tile_idx++) {
        int expected_num_pins = flat_tile_pin_count(&tiles[tile_idx]);
        if (physical_tile_num_pin_arr[tile_idx] != expected_num_pins) {
            VPR_THROW(VPR_ERROR_ROUTE,
                      "Intra-cluster router lookahead file (--read_intra_cluster_router_lookahead) describes %d "
                      "pins for physical tile type '%s' but the current architecture has %d; the file was "
                      "written for a different architecture",
                      physical_tile_num_pin_arr[tile_idx], tiles[tile_idx].name.c_str(), expected_num_pins);
        }
    }

    std::vector<int> pin_num_sink_arr;
    toVector<int64_t, int>(pin_num_sink_arr,
                           map.getPinNumSinks(),
                           toIntEntry);

    int num_file_pins = 0;
    for (int num_pins : physical_tile_num_pin_arr) {
        num_file_pins += num_pins;
    }
    if ((int)pin_num_sink_arr.size() != num_file_pins) {
        VPR_THROW(VPR_ERROR_ROUTE,
                  "Intra-cluster router lookahead file (--read_intra_cluster_router_lookahead) is truncated or corrupt: "
                  "%zu per-pin sink counts for %d pins",
                  pin_num_sink_arr.size(), num_file_pins);
    }
    int num_file_sinks = 0;
    for (int num_sinks : pin_num_sink_arr) {
        if (num_sinks < 0) {
            VPR_THROW(VPR_ERROR_ROUTE,
                      "Intra-cluster router lookahead file (--read_intra_cluster_router_lookahead) is corrupt: "
                      "negative sink count %d",
                      num_sinks);
        }
        num_file_sinks += num_sinks;
    }
    if ((int)map.getPinSinks().size() != num_file_sinks || (int)map.getPinSinkCosts().size() != num_file_sinks) {
        VPR_THROW(VPR_ERROR_ROUTE,
                  "Intra-cluster router lookahead file (--read_intra_cluster_router_lookahead) is truncated or corrupt: "
                  "%u sink ids and %u costs for %d expected entries",
                  map.getPinSinks().size(), map.getPinSinkCosts().size(), num_file_sinks);
    }

    int num_seen_pair = 0;
    int num_seen_pin = 0;
    intra_tile_pin_primitive_pin_delay.resize(physical_tile_num_pin_arr.size());
    for (int physical_tile_idx = 0; physical_tile_idx < (int)physical_tile_num_pin_arr.size(); physical_tile_idx++) {
        int num_pins = physical_tile_num_pin_arr[physical_tile_idx];
        util::t_ipin_primitive_sink_delays tile_pin_sink_cost_map(num_pins);

        for (int pin_num = 0; pin_num < num_pins; pin_num++) {
            std::unordered_map<int, util::Cost_Entry> pin_sink_cost_map;
            toUnorderedMap<int64_t, VprMapCostEntry, int, util::Cost_Entry>(pin_sink_cost_map,
                                                                            num_seen_pair,
                                                                            num_seen_pair + pin_num_sink_arr[num_seen_pin],
                                                                            map.getPinSinks(),
                                                                            map.getPinSinkCosts(),
                                                                            toPairEntry);
            num_seen_pair += (int)pin_sink_cost_map.size();
            VTR_ASSERT((int)pin_sink_cost_map.size() == pin_num_sink_arr[num_seen_pin]);
            tile_pin_sink_cost_map[pin_num] = std::move(pin_sink_cost_map);
            ++num_seen_pin;
        }
        intra_tile_pin_primitive_pin_delay[physical_tile_idx] = std::move(tile_pin_sink_cost_map);
    }
}

static void write_intra_cluster_router_lookahead(const std::string& file,
                                                 const std::vector<util::t_ipin_primitive_sink_delays>& intra_tile_pin_primitive_pin_delay) {
    ::capnp::MallocMessageBuilder builder;

    auto vpr_intra_cluster_lookahead_builder = builder.initRoot<VprIntraClusterLookahead>();

    int num_tile_types, num_pins, num_sinks;
    getIntraClusterArrayFlatSize(num_tile_types,
                                 num_pins,
                                 num_sinks,
                                 intra_tile_pin_primitive_pin_delay);

    const std::vector<t_physical_tile_type>& tiles = g_vpr_ctx.device().physical_tile_types;
    VTR_ASSERT(intra_tile_pin_primitive_pin_delay.size() == (size_t)num_tile_types);
    std::vector<int> physical_tile_num_pin_arr(num_tile_types, 0);
    {
        for (int physical_type_idx = 0; physical_type_idx < num_tile_types; physical_type_idx++) {
            VTR_ASSERT((int)intra_tile_pin_primitive_pin_delay[physical_type_idx].size() == flat_tile_pin_count(&tiles[physical_type_idx]));
            physical_tile_num_pin_arr[physical_type_idx] = (int)intra_tile_pin_primitive_pin_delay[physical_type_idx].size();
        }

        ::capnp::List<int64_t>::Builder physical_tile_num_pin_arr_builder = vpr_intra_cluster_lookahead_builder.initPhysicalTileNumPins(num_tile_types);
        fromVector<int64_t, int>(physical_tile_num_pin_arr_builder,
                                 physical_tile_num_pin_arr,
                                 fromIntEntry);
    }

    std::vector<int> pin_num_sink_arr(num_pins, 0);
    {
        int num_seen_pin = 0;
        for (int physical_tile_idx = 0; physical_tile_idx < num_tile_types; ++physical_tile_idx) {
            for (const std::unordered_map<int, util::Cost_Entry>& pin_sinks : intra_tile_pin_primitive_pin_delay[physical_tile_idx]) {
                pin_num_sink_arr[num_seen_pin] = (int)pin_sinks.size();
                ++num_seen_pin;
            }
        }
        ::capnp::List<int64_t>::Builder pin_num_sink_arr_builder = vpr_intra_cluster_lookahead_builder.initPinNumSinks(num_pins);
        fromVector<int64_t, int>(pin_num_sink_arr_builder,
                                 pin_num_sink_arr,
                                 fromIntEntry);
    }

    {
        ::capnp::List<int64_t>::Builder pin_sink_arr_builder = vpr_intra_cluster_lookahead_builder.initPinSinks(num_sinks);
        ::capnp::List<VprMapCostEntry>::Builder pin_sink_cost_builder = vpr_intra_cluster_lookahead_builder.initPinSinkCosts(num_sinks);

        int num_seen_pin = 0;
        for (int physical_tile_idx = 0; physical_tile_idx < num_tile_types; ++physical_tile_idx) {
            for (int pin_num = 0; pin_num < physical_tile_num_pin_arr[physical_tile_idx]; ++pin_num) {
                const std::unordered_map<int, util::Cost_Entry>& pin_sinks = intra_tile_pin_primitive_pin_delay[physical_tile_idx].at(pin_num);
                FromUnorderedMap<int64_t, VprMapCostEntry, int, util::Cost_Entry>(
                    pin_sink_arr_builder,
                    pin_sink_cost_builder,
                    num_seen_pin,
                    pin_sinks,
                    fromPairEntry);
                num_seen_pin += (int)pin_sinks.size();
            }
        }
    }

    writeMessageToFile(file, &builder);
}

void read_router_lookahead(const std::string& file) {
    vtr::ScopedStartFinishTimer timer("Loading router wire lookahead map");
    MmapFile f(file);

    /* Increase reader limit to 1G words to allow for large files. */
    ::capnp::ReaderOptions opts = default_large_capnp_opts();
    ::capnp::FlatArrayMessageReader reader(f.getData(), opts);

    auto map = reader.getRoot<VprMapLookahead>();

    ToNdMatrix<6, VprMapCostEntry, util::Cost_Entry>(&f_wire_cost_map, map.getCostMap(), ToCostEntry);
}

void write_router_lookahead(const std::string& file) {
    ::capnp::MallocMessageBuilder builder;

    auto map = builder.initRoot<VprMapLookahead>();

    auto cost_map = map.initCostMap();
    FromNdMatrix<6, VprMapCostEntry, util::Cost_Entry>(&cost_map, f_wire_cost_map, FromCostEntry);

    writeMessageToFile(file, &builder);
}

#endif

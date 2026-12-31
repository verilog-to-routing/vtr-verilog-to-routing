#include "router_lookahead_map_utils.h"

/** @file This file contains utility functions that can be shared among different
 * lookahead computation strategies.
 *
 * In general, this utility library contains:
 *
 * - Different dijkstra expansion algorithms used to perform specific tasks, such as computing the SOURCE/OPIN --> CHAN lookup tables
 * - Cost Entries definitions used when generating and querying the lookahead
 *
 * To access the utility functions, the util namespace needs to be used. */

#include <fstream>
#include <ranges>
#include <unordered_map>
#include "globals.h"
#include "physical_types.h"
#include "physical_types_util.h"
#include "rr_graph_cost.h"
#include "rr_graph_fwd.h"
#include "vpr_context.h"
#include "vpr_error.h"
#include "vpr_utils.h"
#include "vpr_types.h"
#include "vtr_assert.h"
#include "vtr_math.h"
#include "vtr_time.h"
#include "route_common.h"
#include "route_debug.h"
#include "vtr_util.h"

#include "router_lookahead_sampling_utils.h"

#ifdef VTR_ENABLE_CAPNPROTO
#include "capnp/serialize.h"
#include "map_lookahead.capnp.h"
#include "ndmatrix_serdes.h"
#include "mmap_file.h"
#include "serdes_utils.h"
#endif /* VTR_ENABLE_CAPNPROTO */

/**
 * We will profile delay/congestion using this many tracks for each wire type.
 * Larger values increase the time to compute the lookahead, but may give
 * more accurate lookahead estimates during routing.
 */
static constexpr int MAX_TRACK_OFFSET = 1;

static void dijkstra_flood_to_wires(int itile, RRNodeId inode, util::t_src_opin_delays& src_opin_delays);

static void dijkstra_flood_to_ipins(RRNodeId node, util::t_chan_ipins_delays& chan_ipins_delays);

/**
 * @return Return the maximum ptc number of the SOURCE/OPINs of a tile type
 */
static int get_tile_src_opin_max_ptc(int itile);

static t_physical_tile_loc pick_sample_tile(int layer_num, t_physical_tile_type_ptr tile_type, t_physical_tile_loc prev);

/**
 * @brief Run Dijkstra from starting_node_id over the intra-tile RR graph, recording the
 *        minimum delay/congestion to each reachable SINK in pin_delays[starting node's ptc].
 *
 * Scratch-vector contract: node_expanded must be all-false and node_seen_cost all -1 (with
 * touched_nodes empty) on entry, sized to the tile RR graph; the function restores that state
 * before returning, so the caller can reuse the same vectors across starting pins.
 */
static void run_intra_tile_dijkstra(const RRGraphView& rr_graph,
                                    util::t_ipin_primitive_sink_delays& pin_delays,
                                    RRNodeId starting_node_id,
                                    vtr::vector<RRNodeId, bool>& node_expanded,
                                    vtr::vector<RRNodeId, float>& node_seen_cost,
                                    std::vector<RRNodeId>& touched_nodes);

/**
 * @brief Computes the adjusted location of a pin to match the position of
 * the channel it can reach based on which side of the block it is at.
 * @param rr The corresponding node of a pin whose adjusted positions
 * is desired.
 * @return The adjusted position (x, y).
 */
static std::pair<int, int> get_adjusted_rr_pin_position(RRNodeId rr);

/**
 * @brief Computed the adjusted position of a node of type
 * CHANX or CHANY. For uni-directional wires, return the position
 * of the driver, and for bi-directional wires, compute the middle point.
 * @param rr The ID of the node whose adjusted position is desired.
 * @return The adjusted position (x, y).
 */
static std::pair<int, int> get_adjusted_rr_wire_position(RRNodeId rr);

/**
 * @brief Computes the adjusted position and source and sink nodes.
 * SOURCE/SINK nodes assume the full dimensions of their associated block/
 * This function computes the average position for the given node.
 * @param rr SOURCE or SINK node whose adjusted position is needed.
 * @return The adjusted position (x, y).
 */
static std::pair<int, int> get_adjusted_rr_src_sink_position(RRNodeId rr);

// Constants needed to reduce the bounding box when expanding CHAN wires to reach the IPINs.
// These are used when finding all the delays to get to the IPINs of all the different tile types
// of the device.
//
// The node expansions to get to the center of the bounding box (where the IPINs are located) start from
// the edge of the bounding box defined by these constants.
//
// E.g.: IPIN locations is found at (3,5). A bounding box around (3, 5) is generated with the following
//       corners.
//          x_min: 1 (x - X_OFFSET)
//          x_max: 5 (x + X_OFFSET)
//          y_min: 3 (y - Y_OFFSET)
//          y_max: 7 (y + Y_OFFSET)
static constexpr int X_OFFSET = 2;
static constexpr int Y_OFFSET = 2;

// Maximum dijkstra expansions when exploring the CHAN --> IPIN connections
// This sets a limit on the dijkstra expansions to reach an IPIN connection. Given that we
// want to have the data on the last delay to get to an IPIN, we do not want to have an unbounded
// number of hops to get to the IPIN, as this would result in high run-times.
//
// E.g.: if the constant value is set to 2, the following expansions are performed:
//          - CHANX --> CHANX --> exploration interrupted: Maximum expansion level reached
//          - CHANX --> IPIN --> exploration interrupted: IPIN found, no need to expand further
static constexpr int MAX_EXPANSION_LEVEL = 1;

// The special segment type index used to identify a direct connection between an OPIN to IPIN that
// does not go through the CHANX/CHANY nodes.
//
// This is used when building the SROURCE/OPIN --> CHAN lookup table that contains additional delay and
// congestion data to reach the CHANX/CHANY nodes which is not present in the lookahead cost map.
static constexpr int DIRECT_CONNECT_SPECIAL_SEG_TYPE = -1;

namespace util {

PQEntry::PQEntry(RRNodeId node, const PQEntry* parent)
    : rr_node(node)
    , delay(0.f)
    , congestion_upstream(0.f) {
    if (parent == nullptr) {
        return;
    }

    const DeviceContext& device_ctx = g_vpr_ctx.device();
    RRIndexedDataId cost_index = device_ctx.rr_graph.node_cost_index(node);

    // We use the delay data that the VPR 7 lookahead uses, neglecting the T_quadratic and C_load terms
    // and switch R. A more detailed RC calculation was found to give the same CPD with worse runtime,
    // but this lookahead is likely less accurate on unbuffered (e.g. pass-gate) architectures.
    delay = parent->delay + device_ctx.rr_indexed_data[cost_index].T_linear;
    congestion_upstream = parent->congestion_upstream + device_ctx.rr_indexed_data[cost_index].base_cost;

    if (delay < 0) {
        VTR_LOG("NEGATIVE DELAY!\n");
    }
}

t_src_opin_delays compute_router_src_opin_lookahead(bool is_flat,
                                                    int route_verbosity,
                                                    bool device_model_warnings) {
    vtr::ScopedStartFinishTimer timer("Computing src/opin lookahead");
    auto& device_ctx = g_vpr_ctx.device();
    auto& rr_graph = device_ctx.rr_graph;

    int num_layers = device_ctx.grid.get_num_layers();

    t_src_opin_delays src_opin_delays(num_layers);
    std::vector<int> tile_max_ptc(device_ctx.physical_tile_types.size(), UNDEFINED);

    // Get the maximum OPIN ptc for each tile type to reserve src_opin_delays
    for (int itile = 0; itile < (int)device_ctx.physical_tile_types.size(); itile++) {
        tile_max_ptc[itile] = get_tile_src_opin_max_ptc(itile);
    }

    // Resize src_opin_delays to accommodate enough ptc and layer
    for (int layer_num = 0; layer_num < num_layers; layer_num++) {
        src_opin_delays[layer_num].resize(device_ctx.physical_tile_types.size());
        for (int itile = 0; itile < (int)device_ctx.physical_tile_types.size(); itile++) {
            src_opin_delays[layer_num][itile].resize(tile_max_ptc[itile] + 1);
            for (int ptc_num = 0; ptc_num <= tile_max_ptc[itile]; ptc_num++) {
                src_opin_delays[layer_num][itile][ptc_num].resize(num_layers);
            }
        }
    }

    // We assume that the routing connectivity of each instance of a physical tile is the same,
    // and so only measure one instance of each type
    for (int from_layer_num = 0; from_layer_num < num_layers; from_layer_num++) {
        for (size_t itile = 0; itile < device_ctx.physical_tile_types.size(); ++itile) {
            if (device_ctx.grid.num_instances(&device_ctx.physical_tile_types[itile], from_layer_num) == 0) {
                continue;
            }
            for (e_rr_type rr_type : {e_rr_type::SOURCE, e_rr_type::OPIN}) {
                t_physical_tile_loc sample_loc(UNDEFINED, UNDEFINED, UNDEFINED);

                size_t num_sampled_locs = 0;
                bool ptcs_with_no_delays = true;
                while (ptcs_with_no_delays) { //Haven't found wire connected to ptc
                    ptcs_with_no_delays = false;

                    sample_loc = pick_sample_tile(from_layer_num,
                                                  &device_ctx.physical_tile_types[itile],
                                                  sample_loc);

                    if (sample_loc.x == UNDEFINED && sample_loc.y == UNDEFINED && sample_loc.layer_num == UNDEFINED) {
                        //No untried instances of the current tile type left
                        VTR_LOGV_WARN(route_verbosity > 1 || device_model_warnings,
                                      "Found no %ssample locations for %s in %s\n",
                                      (num_sampled_locs == 0) ? "" : "more ",
                                      rr_node_typename[rr_type],
                                      device_ctx.physical_tile_types[itile].name.c_str());
                        break;
                    }

                    const std::vector<RRNodeId>& rr_nodes_at_loc = device_ctx.rr_graph.node_lookup().find_grid_nodes_at_all_sides(sample_loc.layer_num, sample_loc.x, sample_loc.y, rr_type);
                    for (RRNodeId node_id : rr_nodes_at_loc) {
                        int ptc = rr_graph.node_ptc_num(node_id);
                        if (!is_inter_cluster_node(rr_graph, node_id)) {
                            continue;
                        }

                        VTR_ASSERT(ptc < int(src_opin_delays[from_layer_num][itile].size()));

                        // Find the wire types which are reachable from inode and record them and
                        // the cost to reach them
                        dijkstra_flood_to_wires(itile, node_id, src_opin_delays);

                        bool reachable_wire_found = false;
                        for (int to_layer_num = 0; to_layer_num < num_layers; to_layer_num++) {
                            if (!src_opin_delays[from_layer_num][itile][ptc][to_layer_num].empty()) {
                                reachable_wire_found = true;
                                break;
                            }
                        }
                        if (reachable_wire_found) {
                            VTR_LOGV_DEBUG(f_router_debug, "Found no reachable wires from %s (%s) at (%d,%d,%d)\n",
                                           rr_node_typename[rr_type],
                                           rr_node_arch_name(node_id, is_flat).c_str(),
                                           sample_loc.x,
                                           sample_loc.y,
                                           sample_loc.layer_num,
                                           is_flat);

                            ptcs_with_no_delays = true;
                        }
                    }

                    ++num_sampled_locs;
                }
                if (ptcs_with_no_delays) {
                    VPR_ERROR(VPR_ERROR_ROUTE, "Some SOURCE/OPINs have no reachable wires\n");
                }
            }
        }
    }

    return src_opin_delays;
}

t_chan_ipins_delays compute_router_chan_ipin_lookahead(int route_verbosity,
                                                       bool device_model_warnings) {
    vtr::ScopedStartFinishTimer timer("Computing chan/ipin lookahead");
    auto& device_ctx = g_vpr_ctx.device();
    const auto& node_lookup = device_ctx.rr_graph.node_lookup();

    t_chan_ipins_delays chan_ipins_delays;

    chan_ipins_delays.resize(device_ctx.grid.get_num_layers());
    for (size_t layer_num = 0; layer_num < device_ctx.grid.get_num_layers(); layer_num++) {
        chan_ipins_delays[layer_num].resize(device_ctx.physical_tile_types.size());
    }

    // We assume that the routing connectivity of each instance of a physical tile is the same,
    // and so only measure one instance of each type
    for (int layer_num = 0; layer_num < (int)device_ctx.grid.get_num_layers(); layer_num++) {
        for (const t_physical_tile_type& tile_type : device_ctx.physical_tile_types) {
            if (device_ctx.grid.num_instances(&tile_type, layer_num) == 0) {
                continue;
            }
            t_physical_tile_loc sample_loc(UNDEFINED, UNDEFINED, UNDEFINED);

            sample_loc = pick_sample_tile(layer_num, &tile_type, sample_loc);

            if (sample_loc.x == UNDEFINED && sample_loc.y == UNDEFINED && sample_loc.layer_num == UNDEFINED) {
                //No untried instances of the current tile type left
                VTR_LOGV_WARN(route_verbosity > 1 || device_model_warnings,
                              "Found no sample locations for %s\n",
                              tile_type.name.c_str());
                continue;
            }

            int min_x = std::max(0, sample_loc.x - X_OFFSET);
            int min_y = std::max(0, sample_loc.y - Y_OFFSET);
            int max_x = std::min(int(device_ctx.grid.width()), sample_loc.x + X_OFFSET);
            int max_y = std::min(int(device_ctx.grid.height()), sample_loc.y + Y_OFFSET);

            for (int ix = min_x; ix < max_x; ix++) {
                for (int iy = min_y; iy < max_y; iy++) {
                    for (auto rr_type : {e_rr_type::CHANX, e_rr_type::CHANY}) {
                        for (const RRNodeId node_id : node_lookup.find_channel_nodes(sample_loc.layer_num, ix, iy, rr_type)) {
                            //Find the IPINs which are reachable from the wires within the bounding box
                            //around the selected tile location
                            dijkstra_flood_to_ipins(node_id, chan_ipins_delays);
                        }
                    }
                }
            }
        }
    }

    return chan_ipins_delays;
}

t_ipin_primitive_sink_delays compute_intra_tile_dijkstra(const RRGraphView& rr_graph,
                                                         t_physical_tile_type_ptr physical_tile,
                                                         const t_physical_tile_loc& tile_loc) {
    std::vector<int> tile_pins_vec = get_flat_tile_pins(physical_tile);
    int max_ptc_num = get_tile_pin_max_ptc(physical_tile, true);

    t_ipin_primitive_sink_delays pin_delays;
    pin_delays.resize(max_ptc_num);

    // Scratch structures for run_intra_tile_dijkstra(), shared across all starting pins.
    // Invariant between calls: node_expanded all false, node_seen_cost all -1, touched_nodes empty
    // (run_intra_tile_dijkstra restores this before returning).
    vtr::vector<RRNodeId, bool> node_expanded(rr_graph.num_nodes(), false);
    vtr::vector<RRNodeId, float> node_seen_cost(rr_graph.num_nodes(), -1.f);
    std::vector<RRNodeId> touched_nodes;

    for (int pin_physical_num : tile_pins_vec) {
        RRNodeId pin_node_id = get_pin_rr_node_id(rr_graph.node_lookup(),
                                                  physical_tile,
                                                  tile_loc,
                                                  pin_physical_num);
        VTR_ASSERT(pin_node_id != RRNodeId::INVALID());

        run_intra_tile_dijkstra(rr_graph, pin_delays, pin_node_id, node_expanded, node_seen_cost, touched_nodes);
    }

    return pin_delays;
}

std::pair<int, int> get_adjusted_rr_position(const RRNodeId rr) {
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    e_rr_type rr_type = rr_graph.node_type(rr);

    if (is_chanxy(rr_type)) {
        return get_adjusted_rr_wire_position(rr);
    } else if (is_pin(rr_type)) {
        return get_adjusted_rr_pin_position(rr);
    } else if (is_src_sink(rr_type)) {
        return get_adjusted_rr_src_sink_position(rr);
    } else {
        // CHANZ and MUX nodes are at a single (x, y) location, so their position needs no adjustment
        VTR_ASSERT_SAFE(is_chanz(rr_type) || rr_type == e_rr_type::MUX);
        return {rr_graph.node_xlow(rr), rr_graph.node_ylow(rr)};
    }
}

RRNodeId get_chanxy_start_node(int layer, int start_x, int start_y, int target_x, int target_y, e_rr_type rr_type, int seg_index, int track_offset) {
    const auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;
    const auto& node_lookup = rr_graph.node_lookup();

    VTR_ASSERT(rr_type == e_rr_type::CHANX || rr_type == e_rr_type::CHANY);

    RRNodeId result = RRNodeId::INVALID();

    // Determine which direction the wire should go in based on the start & target coordinates
    Direction direction = Direction::INC;
    if ((rr_type == e_rr_type::CHANX && target_x < start_x) || (rr_type == e_rr_type::CHANY && target_y < start_y)) {
        direction = Direction::DEC;
    }

    // Find first node in channel that has specified segment index and goes in the desired direction
    for (const RRNodeId node_id : node_lookup.find_channel_nodes(layer, start_x, start_y, rr_type)) {
        VTR_ASSERT(rr_graph.node_type(node_id) == rr_type);

        Direction node_direction = rr_graph.node_direction(node_id);
        RRIndexedDataId node_cost_ind = rr_graph.node_cost_index(node_id);
        int node_seg_ind = device_ctx.rr_indexed_data[node_cost_ind].seg_index;

        if ((node_direction == direction || node_direction == Direction::BIDIR) && node_seg_ind == seg_index) {
            // Found first track that has the specified segment index and goes in the desired direction
            result = node_id;
            if (track_offset == 0) {
                break;
            }
            track_offset -= 2;
        }
    }

    return result;
}

RRNodeId get_chanz_start_node(int start_x, int start_y, int seg_index, int track_offset, Direction dir) {
    const auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;
    const auto& node_lookup = rr_graph.node_lookup();

    RRNodeId result = RRNodeId::INVALID();

    // CHANZ nodes currently span across all layers, so the value of layer is irrelevant.
    const int layer = 0;

    // Find first node in channel that has specified segment index and goes in the desired direction
    for (const RRNodeId node_id : node_lookup.find_channel_nodes(layer, start_x, start_y, e_rr_type::CHANZ)) {
        Direction node_direction = rr_graph.node_direction(node_id);
        RRIndexedDataId node_cost_ind = rr_graph.node_cost_index(node_id);
        int node_seg_ind = device_ctx.rr_indexed_data[node_cost_ind].seg_index;

        if ((node_direction == dir || node_direction == Direction::BIDIR) && node_seg_ind == seg_index) {
            // Found first track that has the specified segment index and goes in the desired direction
            result = node_id;
            if (track_offset == 0) {
                break;
            }
            track_offset -= 2;
        }
    }

    return result;
}

std::pair<int, int> get_xy_deltas(RRNodeId from_node, RRNodeId to_node) {
    const auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    e_rr_type from_type = rr_graph.node_type(from_node);
    e_rr_type to_type = rr_graph.node_type(to_node);

    int delta_x, delta_y;

    if (!is_chanxy(from_type) && !is_chanxy(to_type)) {
        //Alternate formulation for non-channel types
        auto [from_x, from_y] = util::get_adjusted_rr_position(from_node);
        auto [to_x, to_y] = util::get_adjusted_rr_position(to_node);

        delta_x = to_x - from_x;
        delta_y = to_y - from_y;
    } else {
        //Traditional formulation

        /* get chan/seg coordinates of the from/to nodes. seg coordinate is along the wire,
         * chan coordinate is orthogonal to the wire */
        int from_seg_low;
        int from_seg_high;
        int from_chan;
        int to_seg;
        int to_chan;
        if (from_type == e_rr_type::CHANY) {
            from_seg_low = rr_graph.node_ylow(from_node);
            from_seg_high = rr_graph.node_yhigh(from_node);
            from_chan = rr_graph.node_xlow(from_node);
            to_seg = rr_graph.node_ylow(to_node);
            to_chan = rr_graph.node_xlow(to_node);
        } else {
            from_seg_low = rr_graph.node_xlow(from_node);
            from_seg_high = rr_graph.node_xhigh(from_node);
            from_chan = rr_graph.node_ylow(from_node);
            to_seg = rr_graph.node_xlow(to_node);
            to_chan = rr_graph.node_ylow(to_node);
        }

        /* now we want to count the minimum number of *channel segments* between the from and to nodes */
        int delta_seg, delta_chan;

        /* orthogonal to wire */
        int no_need_to_pass_by_clb = 0; //if we need orthogonal wires then we don't need to pass by the target CLB along the current wire direction
        if (to_chan > from_chan + 1) {
            /* above */
            delta_chan = to_chan - from_chan;
            no_need_to_pass_by_clb = 1;
        } else if (to_chan < from_chan) {
            /* below */
            delta_chan = from_chan - to_chan + 1;
            no_need_to_pass_by_clb = 1;
        } else {
            /* adjacent to current channel */
            delta_chan = 0;
            no_need_to_pass_by_clb = 0;
        }

        /* along same direction as wire. */
        if (to_seg > from_seg_high) {
            /* ahead */
            delta_seg = to_seg - from_seg_high - no_need_to_pass_by_clb;
        } else if (to_seg < from_seg_low) {
            /* behind */
            delta_seg = from_seg_low - to_seg - no_need_to_pass_by_clb;
        } else {
            /* along the span of the wire */
            delta_seg = 0;
        }

        /* account for wire direction. lookahead map was computed by looking up and to the right starting at INC wires. for targets
         * that are opposite of the wire direction, let's add 1 to delta_seg */
        Direction from_dir = rr_graph.node_direction(from_node);
        if (is_chanxy(from_type)
            && ((to_seg < from_seg_low && from_dir == Direction::INC) || (to_seg > from_seg_high && from_dir == Direction::DEC))) {
            // If the routing channel starts from the perimeter of the grid,
            // and it is heading towards the outside of the grid, we should
            // not increment the delta_seg by 1.
            int max_seg_index = -1;
            if (from_type == e_rr_type::CHANX) {
                max_seg_index = static_cast<int>(device_ctx.grid.width()) - 1;
            } else {
                max_seg_index = static_cast<int>(device_ctx.grid.height()) - 1;
            }
            if (!((from_seg_low == 0 && from_dir == Direction::DEC) || (from_seg_low == max_seg_index && from_dir == Direction::INC))) {
                delta_seg++;
            }
        }

        if (from_type == e_rr_type::CHANY) {
            delta_x = delta_chan;
            delta_y = delta_seg;
        } else {
            delta_x = delta_seg;
            delta_y = delta_chan;
        }
    }

    VTR_ASSERT_SAFE(std::abs(delta_x) < (int)device_ctx.grid.width());
    VTR_ASSERT_SAFE(std::abs(delta_y) < (int)device_ctx.grid.height());

    return {delta_x, delta_y};
}

t_routing_cost_map get_routing_cost_map(int longest_seg_length,
                                        unsigned from_layer_num,
                                        const e_rr_type chan_type,
                                        const t_segment_inf& segment_inf,
                                        const std::unordered_map<int, std::unordered_set<int>>& sample_locs,
                                        bool sample_all_locs,
                                        int route_verbosity,
                                        bool device_model_warnings) {
    const auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;
    const auto& grid = device_ctx.grid;

    const t_bb full_device_bb(0, grid.width() - 1, 0, grid.height() - 1, 0, grid.get_num_layers() - 1);

    // Start sampling at the lower left non-corner
    int ref_x = 1;
    int ref_y = 1;

    // Sample from locations near the reference location (to capture maximum distance paths)
    // Also sample from locations at least the longest wire length away from the edge (to avoid
    // edge effects for shorter distances)
    std::vector<int> ref_increments{0, 1, longest_seg_length, longest_seg_length + 1};

    // Uniquify the increments to avoid sampling the same locations repeatedly if they happen to overlap
    vtr::uniquify(ref_increments);

    // Upper right non-corner
    const int target_x = device_ctx.grid.width() - 2;
    const int target_y = device_ctx.grid.height() - 2;

    // If arch file specifies die_number="layer_num" doesn't have inter-cluster
    // programmable routing resources, then we shouldn't profile wire segment types in
    // the current layer
    if (!device_ctx.inter_cluster_prog_routing_resources[from_layer_num]) {
        return t_routing_cost_map();
    }

    // First try to pick good representative sample locations for each type
    std::vector<RRNodeId> sample_nodes;

    for (int ref_inc : ref_increments) {
        int sample_x = ref_x + ref_inc;
        int sample_y = ref_y + ref_inc;

        if (sample_x >= int(grid.width())) continue;
        if (sample_y >= int(grid.height())) continue;

        for (int track_offset = 0; track_offset < MAX_TRACK_OFFSET; track_offset += 2) {
            // Get the rr node index from which to start routing

            RRNodeId start_node;
            if (is_chanxy(chan_type)) {
                start_node = get_chanxy_start_node(from_layer_num, sample_x, sample_y,
                                                   target_x, target_y,
                                                   chan_type, segment_inf.seg_index, track_offset);
            } else {
                VTR_ASSERT(is_chanz(chan_type));
                Direction direction = (from_layer_num == 0) ? Direction::DEC : Direction::INC;
                start_node = get_chanz_start_node(sample_x, sample_x, segment_inf.seg_index, track_offset, direction);
            }

            if (start_node) {
                sample_nodes.emplace_back(start_node);
            }
        }
    }

    // If we failed to find any representative sample locations, search exhaustively
    // This is to ensure we sample 'unusual' wire types which may not exist in all channels (e.g. clock routing)
    if (sample_nodes.empty()) {
        // Try an exhaustive search to find a suitable sample point
        for (RRNodeId rr_node : rr_graph.nodes()) {
            e_rr_type rr_type = rr_graph.node_type(rr_node);
            if (rr_type != chan_type) continue;
            if (is_chanxy(rr_type) && rr_graph.node_layer_low(rr_node) != (int)from_layer_num) continue;
            if (is_chanz(rr_type) && rr_graph.node_direction(rr_node) == Direction::INC && from_layer_num != 1) continue;
            if (is_chanz(rr_type) && rr_graph.node_direction(rr_node) == Direction::DEC && from_layer_num != 0) continue;

            RRIndexedDataId cost_index = rr_graph.node_cost_index(rr_node);
            VTR_ASSERT(cost_index != RRIndexedDataId(UNDEFINED));

            int seg_index = device_ctx.rr_indexed_data[cost_index].seg_index;

            if (seg_index == segment_inf.seg_index) {
                sample_nodes.push_back(rr_node);
            }

            if (sample_nodes.size() >= ref_increments.size()) {
                break;
            }
        }
    }

    // Finally, now that we have a list of sample locations, run a Dijkstra flood from
    // each sample location to profile the routing network from this type

    t_routing_cost_map routing_cost_map({device_ctx.grid.get_num_layers(), device_ctx.grid.width(), device_ctx.grid.height()});

    if (sample_nodes.empty()) {
        VTR_LOGV_WARN(route_verbosity > 1 || device_model_warnings,
                      "Unable to find any sample location for segment %s type '%s' (length %d)\n",
                      rr_node_typename[chan_type],
                      segment_inf.name.c_str(),
                      segment_inf.length);
    } else {
        // to avoid multiple memory allocation and de-allocations in run_dijkstra()
        // dijkstra_data is created outside the for loop and passed by reference to dijkstra_data()
        t_dijkstra_data dijkstra_data;

        for (RRNodeId sample_node : sample_nodes) {
            int sample_x = rr_graph.node_xlow(sample_node);
            int sample_y = rr_graph.node_ylow(sample_node);

            if (rr_graph.node_direction(sample_node) == Direction::DEC) {
                sample_x = rr_graph.node_xhigh(sample_node);
                sample_y = rr_graph.node_yhigh(sample_node);
            }

            auto map_lookahead_add_sample_route_to_table = [&](PQEntry current) {
                RRNodeId curr_node = current.rr_node;

                VTR_ASSERT_SAFE(rr_graph.node_xlow(curr_node) == rr_graph.node_xhigh(curr_node));
                VTR_ASSERT_SAFE(rr_graph.node_ylow(curr_node) == rr_graph.node_yhigh(curr_node));
                int ipin_x = rr_graph.node_xlow(curr_node);
                int ipin_y = rr_graph.node_ylow(curr_node);
                int ipin_layer = rr_graph.node_layer_low(curr_node);

                if (ipin_x >= sample_x && ipin_y >= sample_y) {
                    auto [delta_x, delta_y] = util::get_xy_deltas(sample_node, curr_node);
                    delta_x = std::abs(delta_x);
                    delta_y = std::abs(delta_y);

                    // CompressedMapLookahead records only the selected sample locations.
                    // We check if sample_locs contains (delta_x, delta_y) and don't save
                    // the sample route to the routing cost map table if not.
                    if (!sample_all_locs) {
                        auto it = sample_locs.find(delta_x);
                        if (it == sample_locs.end() || !it->second.contains(delta_y)) {
                            // This is inside a lambda, returning only means we don't save the sample route
                            // in the cost table
                            return;
                        }
                    }

                    // Keep the smallest-delay entry seen at this coordinate
                    Cost_Entry& cost_entry = routing_cost_map[ipin_layer][delta_x][delta_y];
                    if (!cost_entry.valid() || current.delay < cost_entry.delay) {
                        cost_entry = Cost_Entry(current.delay, current.congestion_upstream);
                    }
                }
            };

            run_dijkstra<false>(sample_node, dijkstra_data, full_device_bb, map_lookahead_add_sample_route_to_table);
        }
    }

    return routing_cost_map;
}

std::pair<float, float> get_cost_from_src_opin(const std::map<int, util::t_reachable_wire_inf>& src_opin_delay_map,
                                               int delta_x,
                                               int delta_y,
                                               int to_layer_num,
                                               WireCostFunc wire_cost_func) {
    float expected_delay_cost = std::numeric_limits<float>::infinity();
    float expected_cong_cost = std::numeric_limits<float>::infinity();
    if (src_opin_delay_map.empty()) {
        //During lookahead profiling we were unable to find any wires which connected
        //to this PTC.
        //
        //This can sometimes occur at very low channel widths (e.g. during min W search on
        //small designs) where W discretization combined with fraction Fc may cause some
        //pins/sources to be left disconnected.
        //
        //Such RR graphs are of course unroutable, but that should be determined by the
        //router. So just return an arbitrary value here rather than error.

        //We choose to return the largest (non-infinite) value possible, but scaled
        //down by a large factor to maintain some dynamic range in case this value ends
        //up being processed (e.g. by the timing analyzer).
        //
        //The cost estimate should still be *extremely* large compared to a typical delay, and
        //so should ensure that the router de-prioritizes exploring this path, but does not
        //forbid the router from trying.
        expected_delay_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
        expected_cong_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
    } else {
        //From the current SOURCE/OPIN we look-up the wiretypes which are reachable
        //and then add the estimates from those wire types for the distance of interest.
        //If there are multiple options we use the minimum value.
        for (const util::t_reachable_wire_inf& reachable_wire_inf : src_opin_delay_map | std::views::values) {

            util::Cost_Entry wire_cost_entry;
            if (reachable_wire_inf.wire_rr_type == e_rr_type::SINK) {
                // Skip a direct connection that does not land on the target. Keep it if there are no wires
                // to use instead, as for carry chains, since the cost would otherwise be infinite.
                bool has_wires = src_opin_delay_map.size() > 1;
                bool lands_on_target = reachable_wire_inf.layer_number == to_layer_num
                                       && reachable_wire_inf.direct_offsets.contains({delta_x, delta_y});
                if (has_wires && !lands_on_target) {
                    continue;
                }

                //Some pins maybe reachable via a direct (OPIN -> IPIN) connection.
                //In the lookahead, we treat such connections as 'special' wire types
                //with no delay/congestion cost
                wire_cost_entry.delay = 0;
                wire_cost_entry.congestion = 0;
            } else {
                //For an actual accessible wire, we query the wire look-up to get its
                //delay and congestion cost estimates
                wire_cost_entry = wire_cost_func(reachable_wire_inf.wire_rr_type,
                                                 reachable_wire_inf.wire_seg_index,
                                                 reachable_wire_inf.layer_number,
                                                 delta_x,
                                                 delta_y,
                                                 to_layer_num);
            }

            float this_delay_cost = reachable_wire_inf.delay + wire_cost_entry.delay;
            float this_cong_cost = reachable_wire_inf.congestion + wire_cost_entry.congestion;

            expected_delay_cost = std::min(expected_delay_cost, this_delay_cost);
            expected_cong_cost = std::min(expected_cong_cost, this_cong_cost);
        }
    }

    return std::make_pair(expected_delay_cost, expected_cong_cost);
}

void dump_readable_router_lookahead_map(const std::string& file_name, const std::vector<int>& dim_sizes, WireCostFunc wire_cost_func) {
    VTR_ASSERT(vtr::check_file_name_extension(file_name, ".csv"));
    const auto& grid = g_vpr_ctx.device().grid;

    int num_layers = grid.get_num_layers();
    int grid_width = static_cast<int>(grid.width());
    int grid_height = static_cast<int>(grid.height());

    std::ofstream ofs(file_name);
    if (!ofs.good()) {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE, "Unable to open file '%s' for writing\n", file_name.c_str());
    }

    const int chan_type_dim_size = (num_layers == 1) ? 2 : 3;
    VTR_ASSERT(dim_sizes[0] == num_layers);
    VTR_ASSERT(dim_sizes[1] == num_layers);
    VTR_ASSERT(dim_sizes[2] == chan_type_dim_size);
    VTR_ASSERT(dim_sizes.size() == 5 || (dim_sizes.size() == 6 && dim_sizes[4] == grid_width && dim_sizes[5] == grid_height));

    ofs << "from_layer,"
           "to_layer,"
           "chan_type,"
           "seg_type,"
           "delta_x,"
           "delta_y,"
           "cong_cost,"
           "delay_cost\n";

    std::vector<e_rr_type> chan_types{e_rr_type::CHANX, e_rr_type::CHANY};
    if (num_layers > 1) {
        chan_types.push_back(e_rr_type::CHANZ);
    }

    for (int from_layer_num = 0; from_layer_num < num_layers; from_layer_num++) {
        for (int to_layer_num = 0; to_layer_num < num_layers; to_layer_num++) {
            for (e_rr_type chan_type : chan_types) {
                for (int seg_index = 0; seg_index < dim_sizes[3]; seg_index++) {
                    for (int dx = 0; dx < grid_width; dx++) {
                        for (int dy = 0; dy < grid_height; dy++) {
                            auto cost = wire_cost_func(chan_type, seg_index, from_layer_num, dx, dy, to_layer_num);
                            ofs << from_layer_num << ","
                                << to_layer_num << ","
                                << rr_node_typename[chan_type] << ","
                                << seg_index << ","
                                << dx << ","
                                << dy << ","
                                << cost.congestion << ","
                                << cost.delay << "\n";
                        }
                    }
                }
            }
        }
    }
}

void WireSliceMap::clear() {
    slices_.clear();
    cost_index_to_slice_.clear();
    for (auto& vec : chan_seg_to_slice_) {
        vec.clear();
    }
    max_seg_index_ = -1;
}

void WireSliceMap::rebuild_chan_seg_lookup() {
    for (auto& vec : chan_seg_to_slice_) {
        vec.clear();
    }
    max_seg_index_ = -1;
    for (const t_wire_cost_slice& slice : slices_) {
        max_seg_index_ = std::max(max_seg_index_, slice.seg_index);
    }
    if (max_seg_index_ < 0) {
        return;
    }
    for (auto& vec : chan_seg_to_slice_) {
        vec.assign(static_cast<size_t>(max_seg_index_ + 1), -1);
    }
    for (size_t i = 0; i < slices_.size(); ++i) {
        const int chan_idx = chan_type_to_index(slices_[i].chan_type);
        VTR_ASSERT_SAFE(slices_[i].seg_index >= 0);
        chan_seg_to_slice_[chan_idx][slices_[i].seg_index] = static_cast<int>(i);
    }
}

void WireSliceMap::sync_cost_indices_from_rr_graph() {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    cost_index_to_slice_.assign(device_ctx.rr_indexed_data.size(), -1);
    if (rr_graph.empty()) {
        return;
    }

    for (const RRNodeId node : rr_graph.nodes()) {
        const e_rr_type rr_type = rr_graph.node_type(node);
        if (!is_chanxy(rr_type) && !is_chanz(rr_type)) {
            continue;
        }
        const RRIndexedDataId cost_index = rr_graph.node_cost_index(node);
        const size_t ci = static_cast<size_t>(cost_index);
        if (ci >= cost_index_to_slice_.size() || cost_index_to_slice_[ci] >= 0) {
            continue;
        }
        const int seg_index = device_ctx.rr_indexed_data[cost_index].seg_index;
        if (seg_index >= 0) {
            cost_index_to_slice_[ci] = slice_for_chan_seg(rr_type, seg_index);
        }
    }
}

void WireSliceMap::build_from_rr_graph() {
    clear();

    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;

    std::vector<e_rr_type> active_chan_type(device_ctx.rr_indexed_data.size(), e_rr_type::NUM_RR_TYPES);
    for (const RRNodeId node : rr_graph.nodes()) {
        const e_rr_type rr_type = rr_graph.node_type(node);
        if (!is_chanxy(rr_type) && !is_chanz(rr_type)) {
            continue;
        }
        const RRIndexedDataId cost_index = rr_graph.node_cost_index(node);
        const size_t ci = static_cast<size_t>(cost_index);
        VTR_ASSERT_SAFE(ci < active_chan_type.size());
        active_chan_type[ci] = rr_type;
    }

    cost_index_to_slice_.assign(device_ctx.rr_indexed_data.size(), -1);
    for (size_t ci = CHANX_COST_INDEX_START; ci < active_chan_type.size(); ++ci) {
        if (active_chan_type[ci] == e_rr_type::NUM_RR_TYPES) {
            continue;
        }
        const int seg_index = device_ctx.rr_indexed_data[RRIndexedDataId(ci)].seg_index;
        VTR_ASSERT_SAFE(seg_index >= 0);

        // Deduplicate in case multiple cost_index entries share (chan_type, seg_index).
        int existing = -1;
        for (size_t i = 0; i < slices_.size(); ++i) {
            if (slices_[i].chan_type == active_chan_type[ci] && slices_[i].seg_index == seg_index) {
                existing = static_cast<int>(i);
                break;
            }
        }
        if (existing >= 0) {
            cost_index_to_slice_[ci] = existing;
            continue;
        }

        const int slice_idx = static_cast<int>(slices_.size());
        slices_.push_back({active_chan_type[ci], seg_index, RRIndexedDataId(ci)});
        cost_index_to_slice_[ci] = slice_idx;
    }

    rebuild_chan_seg_lookup();
}

void WireSliceMap::build_from_slices(std::vector<t_wire_cost_slice> slices) {
    clear();
    slices_ = std::move(slices);
    rebuild_chan_seg_lookup();
    sync_cost_indices_from_rr_graph();
}

int WireSliceMap::slice_for_cost_index(RRIndexedDataId cost_index) const {
    const size_t ci = static_cast<size_t>(cost_index);
    if (ci >= cost_index_to_slice_.size()) {
        return -1;
    }
    return cost_index_to_slice_[ci];
}

int WireSliceMap::slice_for_chan_seg(e_rr_type chan_type, int seg_index) const {
    if (seg_index < 0 || seg_index > max_seg_index_) {
        return -1;
    }
    const int chan_idx = chan_type_to_index(chan_type);
    return chan_seg_to_slice_[chan_idx][seg_index];
}

void DirWireSliceMap::clear() {
    slices_.clear();
    cost_dir_to_slice_.clear();
    for (auto& vec : chan_seg_to_slices_) {
        vec.clear();
    }
    max_seg_index_ = -1;
}

void DirWireSliceMap::build_from_rr_graph() {
    clear();

    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    const size_t num_cost_indices = device_ctx.rr_indexed_data.size();

    std::vector<e_rr_type> active_chan_type(num_cost_indices * kNumWireDirections, e_rr_type::NUM_RR_TYPES);
    for (const RRNodeId node : rr_graph.nodes()) {
        const e_rr_type rr_type = rr_graph.node_type(node);
        if (!is_chanxy(rr_type) && !is_chanz(rr_type)) {
            continue;
        }
        const Direction dir = rr_graph.node_direction(node);
        const size_t dir_idx = static_cast<size_t>(dir);
        VTR_ASSERT_SAFE(dir_idx < kNumWireDirections);

        const size_t ci = static_cast<size_t>(rr_graph.node_cost_index(node));
        VTR_ASSERT_SAFE(ci < num_cost_indices);
        active_chan_type[ci * kNumWireDirections + dir_idx] = rr_type;
    }

    cost_dir_to_slice_.assign(num_cost_indices * kNumWireDirections, -1);
    for (size_t ci = CHANX_COST_INDEX_START; ci < num_cost_indices; ++ci) {
        const int seg_index = device_ctx.rr_indexed_data[RRIndexedDataId(ci)].seg_index;
        for (size_t d = 0; d < kNumWireDirections; ++d) {
            const e_rr_type rr_type = active_chan_type[ci * kNumWireDirections + d];
            if (rr_type == e_rr_type::NUM_RR_TYPES) {
                continue;
            }
            VTR_ASSERT_SAFE(seg_index >= 0);
            const Direction dir = static_cast<Direction>(d);

            int existing = -1;
            for (size_t i = 0; i < slices_.size(); ++i) {
                if (slices_[i].chan_type == rr_type && slices_[i].seg_index == seg_index && slices_[i].direction == dir) {
                    existing = static_cast<int>(i);
                    break;
                }
            }
            if (existing >= 0) {
                cost_dir_to_slice_[ci * kNumWireDirections + d] = existing;
                continue;
            }

            const int slice_idx = static_cast<int>(slices_.size());
            slices_.push_back({rr_type, seg_index, dir, RRIndexedDataId(ci)});
            cost_dir_to_slice_[ci * kNumWireDirections + d] = slice_idx;
            max_seg_index_ = std::max(max_seg_index_, seg_index);
        }
    }

    if (max_seg_index_ >= 0) {
        for (auto& vec : chan_seg_to_slices_) {
            vec.resize(static_cast<size_t>(max_seg_index_ + 1));
        }
        for (size_t i = 0; i < slices_.size(); ++i) {
            const int chan_idx = chan_type_to_index(slices_[i].chan_type);
            chan_seg_to_slices_[chan_idx][slices_[i].seg_index].push_back(static_cast<int>(i));
        }
    }
}

int DirWireSliceMap::slice_for_cost_dir(RRIndexedDataId cost_index, Direction dir) const {
    const size_t ci = static_cast<size_t>(cost_index);
    const size_t dir_idx = static_cast<size_t>(dir);
    if (dir_idx >= kNumWireDirections) {
        return -1;
    }
    const size_t flat_idx = ci * kNumWireDirections + dir_idx;
    if (flat_idx >= cost_dir_to_slice_.size()) {
        return -1;
    }
    return cost_dir_to_slice_[flat_idx];
}

const std::vector<int>& DirWireSliceMap::slices_for_chan_seg(int chan_index, int seg_index) const {
    static const std::vector<int> kEmptySlices;
    if (chan_index < 0 || chan_index >= 3 || seg_index < 0 || seg_index > max_seg_index_) {
        return kEmptySlices;
    }
    return chan_seg_to_slices_[chan_index][seg_index];
}

#ifndef VTR_ENABLE_CAPNPROTO

#define LOOKAHEAD_CAPNP_DISABLED_ERROR              \
    "is disabled because VTR_ENABLE_CAPNPROTO=OFF." \
    "Re-compile with CMake option VTR_ENABLE_CAPNPROTO=ON to enable."

void read_wire_cost_map_capnp(const std::string& /*file*/,
                              vtr::NdMatrix<Cost_Entry, 5>& /*wire_cost_map*/,
                              WireSliceMap& /*slice_map*/) {
    VPR_THROW(VPR_ERROR_PLACE, "read_wire_cost_map_capnp " LOOKAHEAD_CAPNP_DISABLED_ERROR);
}

void write_wire_cost_map_capnp(const std::string& /*file*/,
                               const vtr::NdMatrix<Cost_Entry, 5>& /*wire_cost_map*/,
                               const WireSliceMap& /*slice_map*/) {
    VPR_THROW(VPR_ERROR_PLACE, "write_wire_cost_map_capnp " LOOKAHEAD_CAPNP_DISABLED_ERROR);
}

#else /* VTR_ENABLE_CAPNPROTO */

static void ToCostEntry(Cost_Entry* out, const VprMapCostEntry::Reader& in) {
    out->delay = in.getDelay();
    out->congestion = in.getCongestion();
}

static void FromCostEntry(VprMapCostEntry::Builder* out, const Cost_Entry& in) {
    out->setDelay(in.delay);
    out->setCongestion(in.congestion);
}

void read_wire_cost_map_capnp(const std::string& file,
                              vtr::NdMatrix<Cost_Entry, 5>& wire_cost_map,
                              WireSliceMap& slice_map) {
    MmapFile f(file);

    /* Increase reader limit to 1G words to allow for large files. */
    ::capnp::ReaderOptions opts = default_large_capnp_opts();
    ::capnp::FlatArrayMessageReader reader(f.getData(), opts);

    auto map = reader.getRoot<VprMapLookahead>();
    auto cost_map_reader = map.getCostMap();
    const size_t ndims = cost_map_reader.getDims().size();

    if (ndims == 5) {
        ToNdMatrix<5, VprMapCostEntry, Cost_Entry>(&wire_cost_map, cost_map_reader, ToCostEntry);
        const auto wire_slices_reader = map.getWireSlices();
        if (wire_slices_reader.size() != wire_cost_map.dim_size(2)) {
            VPR_THROW(VPR_ERROR_ROUTE,
                      "Router lookahead file '%s' has %u wire slice descriptors for %zu slices",
                      file.c_str(), wire_slices_reader.size(), wire_cost_map.dim_size(2));
        }

        std::vector<t_wire_cost_slice> slices;
        slices.reserve(wire_slices_reader.size());
        for (const auto& slice_reader : wire_slices_reader) {
            t_wire_cost_slice slice;
            slice.chan_type = index_to_chan_type(slice_reader.getChanType());
            slice.seg_index = slice_reader.getSegIndex();
            slices.push_back(slice);
        }
        slice_map.build_from_slices(std::move(slices));
    } else if (ndims == 6) {
        // Legacy 6D format: [from_layer][to_layer][chan_type][seg_index][dx][dy].
        // Compact out unused (all-invalid) (chan_type, seg_index) slices into 5D.
        vtr::NdMatrix<Cost_Entry, 6> legacy_map;
        ToNdMatrix<6, VprMapCostEntry, Cost_Entry>(&legacy_map, cost_map_reader, ToCostEntry);

        const size_t from_layers = legacy_map.dim_size(0);
        const size_t to_layers = legacy_map.dim_size(1);
        const size_t chan_dim = legacy_map.dim_size(2);
        const size_t seg_dim = legacy_map.dim_size(3);
        const size_t dx_dim = legacy_map.dim_size(4);
        const size_t dy_dim = legacy_map.dim_size(5);

        std::vector<t_wire_cost_slice> slices;
        for (size_t chan_idx = 0; chan_idx < chan_dim; ++chan_idx) {
            const e_rr_type chan_type = index_to_chan_type(static_cast<int>(chan_idx));
            for (size_t seg_idx = 0; seg_idx < seg_dim; ++seg_idx) {
                bool has_valid = false;
                for (size_t fl = 0; fl < from_layers && !has_valid; ++fl) {
                    for (size_t tl = 0; tl < to_layers && !has_valid; ++tl) {
                        for (size_t dx = 0; dx < dx_dim && !has_valid; ++dx) {
                            for (size_t dy = 0; dy < dy_dim; ++dy) {
                                if (legacy_map[fl][tl][chan_idx][seg_idx][dx][dy].valid()) {
                                    has_valid = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (has_valid) {
                    slices.push_back({chan_type, static_cast<int>(seg_idx), RRIndexedDataId::INVALID()});
                }
            }
        }

        wire_cost_map.resize({from_layers, to_layers, slices.size(), dx_dim, dy_dim});
        for (size_t slice_idx = 0; slice_idx < slices.size(); ++slice_idx) {
            const size_t chan_idx = static_cast<size_t>(chan_type_to_index(slices[slice_idx].chan_type));
            const size_t seg_idx = static_cast<size_t>(slices[slice_idx].seg_index);
            for (size_t fl = 0; fl < from_layers; ++fl) {
                for (size_t tl = 0; tl < to_layers; ++tl) {
                    for (size_t dx = 0; dx < dx_dim; ++dx) {
                        for (size_t dy = 0; dy < dy_dim; ++dy) {
                            wire_cost_map[fl][tl][slice_idx][dx][dy] = legacy_map[fl][tl][chan_idx][seg_idx][dx][dy];
                        }
                    }
                }
            }
        }
        slice_map.build_from_slices(std::move(slices));
    } else {
        VPR_THROW(VPR_ERROR_OTHER,
                  "Wrong dimension for VprMapLookahead costMap: expected 5 or 6, got %zu",
                  ndims);
    }
}

void write_wire_cost_map_capnp(const std::string& file,
                               const vtr::NdMatrix<Cost_Entry, 5>& wire_cost_map,
                               const WireSliceMap& slice_map) {
    VTR_ASSERT(slice_map.num_slices() == wire_cost_map.dim_size(2));

    ::capnp::MallocMessageBuilder builder;
    auto map = builder.initRoot<VprMapLookahead>();

    auto cost_map = map.initCostMap();
    FromNdMatrix<5, VprMapCostEntry, Cost_Entry>(&cost_map, wire_cost_map, FromCostEntry);

    const auto& slices = slice_map.slices();
    auto wire_slices_builder = map.initWireSlices(slices.size());
    for (size_t i = 0; i < slices.size(); ++i) {
        wire_slices_builder[i].setChanType(chan_type_to_index(slices[i].chan_type));
        wire_slices_builder[i].setSegIndex(slices[i].seg_index);
    }

    writeMessageToFile(file, &builder);
}

#endif /* VTR_ENABLE_CAPNPROTO */
} // namespace util

static void dijkstra_flood_to_wires(int itile,
                                    RRNodeId node,
                                    util::t_src_opin_delays& src_opin_delays) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    struct t_pq_entry {
        float delay;
        float congestion;
        RRNodeId node;

        bool operator<(const t_pq_entry& rhs) const {
            return this->delay < rhs.delay;
        }
    };

    // TODO: Try a vtr::priority_queue that is reused across calls and emptied
    // with clear(), instead of a new queue for every SOURCE and OPIN.
    std::priority_queue<t_pq_entry> pq;

    t_pq_entry root;
    root.congestion = 0.;
    root.delay = 0.;
    root.node = node;

    int ptc = rr_graph.node_ptc_num(node);
    int root_layer_num = rr_graph.node_layer_low(node);

    // Perform Dijkstra from the SOURCE/OPIN of interest, stopping at the first
    // reachable wires (i.e. until we hit the inter-block routing network), or a SINK
    // (via a direct-connect).
    //
    // Note that typical RR graphs are structured :
    //
    //      SOURCE ---> OPIN --> CHANX/CHANY/CHANZ
    //              |
    //              --> OPIN --> CHANX/CHANY/CHANZ
    //              |
    //             ...
    //
    //   possibly with direct-connects of the form:
    //
    //      SOURCE --> OPIN --> IPIN --> SINK
    //
    // and there is a small number of fixed hops from SOURCE/OPIN to CHANX/CHANY or
    // to a SINK (via a direct-connect), so this runs very fast (i.e. O(1))
    //
    // MUX nodes (VIB muxes and local scatter-gather muxes) can also be on these paths, and local muxes
    // can feed each other in cycles. To terminate, a MUX node is only expanded again if it is reached
    // with a lower delay than before. Graphs without MUX nodes are unaffected.
    std::unordered_map<RRNodeId, float> mux_best_delay;

    pq.push(root);
    while (!pq.empty()) {
        t_pq_entry curr = pq.top();
        pq.pop();

        e_rr_type curr_rr_type = rr_graph.node_type(curr.node);
        int curr_layer_num = rr_graph.node_layer_low(curr.node);
        if (curr_rr_type == e_rr_type::CHANX || curr_rr_type == e_rr_type::CHANY || curr_rr_type == e_rr_type::CHANZ || curr_rr_type == e_rr_type::SINK) {
            // We stop expansion at any CHANX/CHANY/CHANZ/SINK
            int seg_index;
            if (curr_rr_type != e_rr_type::SINK) {
                // It's a wire, figure out its type
                RRIndexedDataId cost_index = rr_graph.node_cost_index(curr.node);
                seg_index = device_ctx.rr_indexed_data[cost_index].seg_index;
            } else {
                // This is a direct-connect path between an IPIN and OPIN,
                // which terminated at a SINK.
                // We treat this as a 'special' wire type.
                // When the src_opin_delays data structure is queried and a SINK rr_type
                // is found, the lookahead is not accessed to get the cost entries
                // as this is a special case of direct connections between OPIN and IPIN.
                seg_index = DIRECT_CONNECT_SPECIAL_SEG_TYPE;
            }

            // Reaching a CHANZ nodes means that we are moving to a different layer than
            // where root node is located. It's assumed that there are only two layers.
            if (curr_rr_type == e_rr_type::CHANZ) {
                curr_layer_num = (root_layer_num + 1) % 2;
            }

            //Keep costs of the best path to reach each wire type
            if (!src_opin_delays[root_layer_num][itile][ptc][curr_layer_num].count(seg_index)
                || curr.delay < src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].delay) {
                src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].wire_rr_type = curr_rr_type;
                src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].wire_seg_index = seg_index;
                src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].layer_number = curr_layer_num;
                src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].delay = curr.delay;
                src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].congestion = curr.congestion;
            }

            // Record where the direct connection lands, since its cost only applies to targets at that offset
            if (curr_rr_type == e_rr_type::SINK) {
                VTR_ASSERT_SAFE(src_opin_delays[root_layer_num][itile][ptc][curr_layer_num].contains(seg_index));
                auto [delta_x, delta_y] = util::get_xy_deltas(node, curr.node);
                src_opin_delays[root_layer_num][itile][ptc][curr_layer_num][seg_index].direct_offsets.emplace(std::abs(delta_x), std::abs(delta_y));
            }

        } else if (curr_rr_type == e_rr_type::SOURCE || curr_rr_type == e_rr_type::OPIN || curr_rr_type == e_rr_type::IPIN || curr_rr_type == e_rr_type::MUX) {
            if (curr_rr_type == e_rr_type::MUX) {
                auto [best_delay_it, first_visit] = mux_best_delay.try_emplace(curr.node, curr.delay);
                if (!first_visit) {
                    if (curr.delay >= best_delay_it->second) {
                        continue;
                    }
                    best_delay_it->second = curr.delay;
                }
            }

            // We allow expansion through SOURCE/OPIN/IPIN types
            RRIndexedDataId cost_index = rr_graph.node_cost_index(curr.node);
            float incr_cong = device_ctx.rr_indexed_data[cost_index].base_cost; // Current nodes congestion cost

            for (RREdgeId edge : rr_graph.edge_range(curr.node)) {
                int iswitch = rr_graph.rr_nodes().edge_switch(edge);
                float incr_delay = rr_graph.rr_switch_inf(RRSwitchId(iswitch)).Tdel_max;

                RRNodeId next_node = rr_graph.rr_nodes().edge_sink_node(edge);
                // For the time being, we decide to not let the lookahead explore the node inside the clusters
                if (!is_inter_cluster_node(rr_graph, next_node)) {
                    // Don't go inside the clusters
                    continue;
                }

                // Don't expand IPINs fed by a MUX. A SINK reached through them would be recorded as a direct
                // connection, but local muxes only feed pins of their own tile. Paths through MUX nodes to
                // wires are still recorded.
                if (curr_rr_type == e_rr_type::MUX && rr_graph.node_type(next_node) == e_rr_type::IPIN) {
                    continue;
                }

                t_pq_entry next;
                next.congestion = curr.congestion + incr_cong; // Of current node
                next.delay = curr.delay + incr_delay;          // To reach next node
                next.node = next_node;

                pq.push(next);
            }
        } else {
            VPR_ERROR(VPR_ERROR_ROUTE, "Unrecognized RR type");
        }
    }
}

static void dijkstra_flood_to_ipins(RRNodeId node, util::t_chan_ipins_delays& chan_ipins_delays) {
    auto& device_ctx = g_vpr_ctx.device();
    auto& rr_graph = device_ctx.rr_graph;

    struct t_pq_entry {
        float delay;
        float congestion;
        RRNodeId node;
        int level;

        bool operator<(const t_pq_entry& rhs) const {
            return this->delay < rhs.delay;
        }
    };

    // TODO: Try a vtr::priority_queue that is reused across calls and emptied
    // with clear(), instead of a new queue for every sampled wire.
    std::priority_queue<t_pq_entry> pq;

    t_pq_entry root;
    root.congestion = 0.;
    root.delay = 0.;
    root.node = node;
    root.level = 0;

    int root_layer = rr_graph.node_layer_low(node);

    /*
     * Perform Djikstra from the CHAN of interest, stopping at the the first
     * reachable IPIN
     *
     * Note that typical RR graphs are structured :
     *
     *      CHANX/CHANY --> CHANX/CHANY --> ... --> CHANX/CHANY --> IPIN --> SINK
     *                  |
     *                  --> CHANX/CHANY --> ... --> CHANX/CHANY --> IPIN --> SINK
     *                  |
     *                  ...
     *
     * and there is a variable number of hops from a given CHANX/CHANY  to IPIN.
     * To avoid impacting on run-time, a fixed number of hops is performed. This
     * should be enough to find the delay from the last CAHN to IPIN connection.
     */
    pq.push(root);

    float site_pin_delay = std::numeric_limits<float>::infinity();

    while (!pq.empty()) {
        t_pq_entry curr = pq.top();
        pq.pop();

        e_rr_type curr_rr_type = rr_graph.node_type(curr.node);
        if (curr_rr_type == e_rr_type::IPIN) {
            int node_x = rr_graph.node_xlow(curr.node);
            int node_y = rr_graph.node_ylow(curr.node);
            int node_layer = rr_graph.node_layer_low(curr.node);

            auto tile_type = device_ctx.grid.get_physical_type({node_x, node_y, node_layer});
            int itile = tile_type->index;

            int ptc = rr_graph.node_ptc_num(curr.node);

            if (ptc >= int(chan_ipins_delays[root_layer][itile].size())) {
                chan_ipins_delays[root_layer][itile].resize(ptc + 1); //Inefficient but functional...
            }

            site_pin_delay = std::min(curr.delay, site_pin_delay);
            //Keep costs of the best path to reach each wire type
            chan_ipins_delays[root_layer][itile][ptc].wire_rr_type = curr_rr_type;
            chan_ipins_delays[root_layer][itile][ptc].delay = site_pin_delay;
            chan_ipins_delays[root_layer][itile][ptc].congestion = curr.congestion;
        } else if (curr_rr_type == e_rr_type::CHANX || curr_rr_type == e_rr_type::CHANY) {
            if (curr.level >= MAX_EXPANSION_LEVEL) {
                continue;
            }

            // We allow expansion through SOURCE/OPIN/IPIN types
            RRIndexedDataId cost_index = rr_graph.node_cost_index(curr.node);
            float new_cong = device_ctx.rr_indexed_data[cost_index].base_cost; //Current nodes congestion cost

            for (RREdgeId edge : rr_graph.edge_range(curr.node)) {
                int iswitch = rr_graph.rr_nodes().edge_switch(edge);
                float new_delay = rr_graph.rr_switch_inf(RRSwitchId(iswitch)).Tdel_max;

                RRNodeId next_node = rr_graph.rr_nodes().edge_sink_node(edge);

                if (rr_graph.node_layer_low(next_node) != root_layer) {
                    //Don't change the layer
                    continue;
                }

                t_pq_entry next;
                next.congestion = new_cong; //Of current node
                next.delay = new_delay;     //To reach next node
                next.node = next_node;
                next.level = curr.level + 1;

                pq.push(next);
            }
        } else {
            VPR_ERROR(VPR_ERROR_ROUTE, "Unrecognized RR type");
        }
    }
}

static int get_tile_src_opin_max_ptc(int itile) {
    const auto& device_ctx = g_vpr_ctx.device();
    const auto& physical_tile = device_ctx.physical_tile_types[itile];
    int max_ptc = 0;

    // Output pin
    for (const auto& class_inf : physical_tile.class_inf) {
        if (class_inf.type != e_pin_type::DRIVER) {
            continue;
        }
        for (const auto& pin_ptc : class_inf.pinlist) {
            if (pin_ptc > max_ptc) {
                max_ptc = pin_ptc;
            }
        }
    }

    return max_ptc;
}

static t_physical_tile_loc pick_sample_tile(int layer_num, t_physical_tile_type_ptr tile_type, t_physical_tile_loc prev) {
    //Very simple for now, just pick the fist matching tile found
    t_physical_tile_loc loc(UNDEFINED, UNDEFINED, UNDEFINED);

    auto& device_ctx = g_vpr_ctx.device();
    auto& grid = device_ctx.grid;

    int y_init = prev.y + 1; //Start searching next element above prev

    if (device_ctx.grid.num_instances(tile_type, layer_num) == 0) {
        return loc;
    }
    for (int x = prev.x; x < int(grid.width()); ++x) {
        if (x < 0) continue;

        //VTR_LOG("  x: %d\n", x);

        for (int y = y_init; y < int(grid.height()); ++y) {
            if (y < 0) continue;

            //VTR_LOG("   y: %d\n", y);
            if (grid.get_physical_type(t_physical_tile_loc(x, y, layer_num)) == tile_type) {
                loc.x = x;
                loc.y = y;
                loc.layer_num = layer_num;
                break;
            }
        }

        if (loc.x != UNDEFINED && loc.y != UNDEFINED && loc.layer_num != UNDEFINED) {
            break;
        } else {
            y_init = 0; //Prepare to search next column
        }
    }

    return loc;
}

static void run_intra_tile_dijkstra(const RRGraphView& rr_graph,
                                    util::t_ipin_primitive_sink_delays& pin_delays,
                                    RRNodeId starting_node_id,
                                    vtr::vector<RRNodeId, bool>& node_expanded,
                                    vtr::vector<RRNodeId, float>& node_seen_cost,
                                    std::vector<RRNodeId>& touched_nodes) {
    // device_ctx should not be used to access rr_graph, since the graph get from device_ctx is not the intra-tile graph
    const auto& device_ctx = g_vpr_ctx.device();

    VTR_ASSERT_SAFE(node_expanded.size() == rr_graph.num_nodes());
    VTR_ASSERT_SAFE(node_seen_cost.size() == rr_graph.num_nodes());
    VTR_ASSERT_SAFE(touched_nodes.empty());

    struct t_pq_entry {
        float delay;
        float congestion;
        RRNodeId node;

        bool operator<(const t_pq_entry& rhs) const {
            return this->delay < rhs.delay;
        }

        bool operator>(const t_pq_entry& rhs) const {
            return this->delay > rhs.delay;
        }
    };

    // TODO: Try a vtr::priority_queue passed in by the caller and emptied with
    // clear(), like node_expanded and node_seen_cost, instead of a new queue
    // for every starting pin.
    std::priority_queue<t_pq_entry, std::vector<t_pq_entry>, std::greater<t_pq_entry>> pq;

    t_pq_entry root;
    root.congestion = 0.;
    root.delay = 0.;
    root.node = starting_node_id;

    int root_ptc = rr_graph.node_ptc_num(root.node);
    std::unordered_map<int, util::Cost_Entry>& starting_pin_delay_map = pin_delays.at(root_ptc);
    pq.push(root);
    // The root may be expanded without ever getting a node_seen_cost entry, so record it explicitly
    touched_nodes.push_back(root.node);

    while (!pq.empty()) {
        t_pq_entry curr = pq.top();
        pq.pop();
        if (node_expanded[curr.node]) {
            continue;
        } else {
            node_expanded[curr.node] = true;
        }
        auto curr_type = rr_graph.node_type(curr.node);
        VTR_ASSERT(curr_type != e_rr_type::CHANX && curr_type != e_rr_type::CHANY);
        if (curr_type != e_rr_type::SINK) {
            for (RREdgeId edge : rr_graph.edge_range(curr.node)) {
                RRNodeId next_node = rr_graph.rr_nodes().edge_sink_node(edge);
                auto cost_index = rr_graph.node_cost_index(next_node);
                int iswitch = rr_graph.rr_nodes().edge_switch(edge);

                float incr_delay = rr_graph.rr_switch_inf(RRSwitchId(iswitch)).Tdel_max;
                float incr_cong = device_ctx.rr_indexed_data[cost_index].base_cost;

                t_pq_entry next;
                next.congestion = curr.congestion + incr_cong; //Of current node
                next.delay = curr.delay + incr_delay;          //To reach next node
                next.node = next_node;

                if (node_seen_cost[next_node] < 0. || node_seen_cost[next_node] > next.delay) {
                    if (node_seen_cost[next_node] < 0.) {
                        touched_nodes.push_back(next_node);
                    }
                    node_seen_cost[next_node] = next.delay;
                    pq.push(next);
                }
            }
        } else {
            int curr_ptc = rr_graph.node_ptc_num(curr.node);
            auto [delay_itr, inserted] = starting_pin_delay_map.try_emplace(curr_ptc, curr.delay, curr.congestion);
            if (!inserted && delay_itr->second.delay > curr.delay) {
                delay_itr->second = util::Cost_Entry(curr.delay, curr.congestion);
            }
        }
    }

    // Restore the scratch-vector invariant (all false / all -1 / empty) for the entries this
    // search touched; untouched entries already satisfy it.
    for (RRNodeId touched_node : touched_nodes) {
        node_expanded[touched_node] = false;
        node_seen_cost[touched_node] = -1.f;
    }
    touched_nodes.clear();
}

static std::pair<int, int> get_adjusted_rr_pin_position(const RRNodeId rr) {
    /*
     * VPR uses a coordinate system where wires above and to the right of a block
     * are at the same location as the block:
     *
     *
     *       <-----------C
     *    D
     *    |  +---------+  ^
     *    |  |         |  |
     *    |  |  (1,1)  |  |
     *    |  |         |  |
     *    V  +---------+  |
     *                    A
     *     B----------->
     *
     * So wires are located as follows:
     *
     *      A: (1, 1) CHANY
     *      B: (1, 0) CHANX
     *      C: (1, 1) CHANX
     *      D: (0, 1) CHANY
     *
     * But all pins incident on the surrounding channels
     * would be at (1,1) along with a relevant side.
     *
     * In the following, we adjust the positions of pins to
     * account for the channel they are incident too.
     *
     * Note that blocks at (0,*) such as IOs, may have (unconnected)
     * pins on the left side, so we also clip the minimum x to zero.
     * Similarly for blocks at (*,0) we clip the minimum y to zero.
     */
    auto& device_ctx = g_vpr_ctx.device();
    auto& rr_graph = device_ctx.rr_graph;

    VTR_ASSERT_SAFE(is_pin(rr_graph.node_type(rr)));
    VTR_ASSERT_SAFE(rr_graph.node_xlow(rr) == rr_graph.node_xhigh(rr));
    VTR_ASSERT_SAFE(rr_graph.node_ylow(rr) == rr_graph.node_yhigh(rr));

    int x = rr_graph.node_xlow(rr);
    int y = rr_graph.node_ylow(rr);

    /* Use the first side we can find
     * Note that this may NOT return an accurate coordinate
     * when a rr node appears on different sides
     * However, current test show that the simple strategy provides
     * a good trade-off between runtime and quality of results
     */
    auto it = std::find_if(TOTAL_2D_SIDES.begin(), TOTAL_2D_SIDES.end(), [&](const e_side candidate_side) {
        return rr_graph.is_node_on_specific_side(rr, candidate_side);
    });
    e_side rr_side = (it != TOTAL_2D_SIDES.end()) ? *it : NUM_2D_SIDES;
    VTR_ASSERT_SAFE(NUM_2D_SIDES != rr_side);

    if (rr_side == LEFT) {
        x -= 1;
        x = std::max(x, 0);
    } else if (rr_side == BOTTOM && y > 0) {
        y -= 1;
        y = std::max(y, 0);
    }

    return {x, y};
}

static std::pair<int, int> get_adjusted_rr_wire_position(const RRNodeId rr) {
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    VTR_ASSERT_SAFE(is_chanxy(rr_graph.node_type(rr)));

    Direction rr_dir = rr_graph.node_direction(rr);

    if (rr_dir == Direction::DEC) {
        return {rr_graph.node_xhigh(rr),
                rr_graph.node_yhigh(rr)};
    } else if (rr_dir == Direction::INC) {
        return {rr_graph.node_xlow(rr),
                rr_graph.node_ylow(rr)};
    } else {
        VTR_ASSERT_SAFE(rr_dir == Direction::BIDIR);
        //Not sure what to do here...
        //Try average for now.
        return {vtr::nint((rr_graph.node_xlow(rr) + rr_graph.node_xhigh(rr)) / 2.),
                vtr::nint((rr_graph.node_ylow(rr) + rr_graph.node_yhigh(rr)) / 2.)};
    }
}

static std::pair<int, int> get_adjusted_rr_src_sink_position(const RRNodeId rr) {
    //SOURCE/SINK nodes assume the full dimensions of their
    //associated block

    //Use the average position.
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    VTR_ASSERT_SAFE(is_src_sink(rr_graph.node_type(rr)));

    return {vtr::nint((rr_graph.node_xlow(rr) + rr_graph.node_xhigh(rr)) / 2.),
            vtr::nint((rr_graph.node_ylow(rr) + rr_graph.node_yhigh(rr)) / 2.)};
}

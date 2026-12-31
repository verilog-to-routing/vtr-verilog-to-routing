/*
 * The router lookahead provides an estimate of the cost from an intermediate node to the target node
 * during directed (A*-like) routing.
 *
 * The lookahead in this file requires an externally loaded lookahead cost map which will be queried 
 * based only on the distance between the currently explored node and the target sink.
 * 
 * This lookahead can be made admissible if the loaded cost map contains the minimum delay and minimum
 * congestion costs per distance.
 */

#include <algorithm>
#include <thread>
#include <unordered_map>
#include <vector>
#include <queue>
#include <fstream>
#include "globals.h"
#include "vtr_time.h"
#include "router_lookahead.h"
#include "router_lookahead_simple.h"
#include "router_lookahead_map_utils.h"
#include "rr_graph.h"
#include "connection_router_interface.h"
#include "arch_util.h"

/******** File-Scope Variables ********/

//Look-up table from active wire slices (to SINKs) for various distances
static t_simple_cost_map simple_cost_map;
static util::WireSliceMap simple_slice_map;

/******** File-Scope Functions ********/

static util::Cost_Entry get_wire_cost_entry(e_rr_type rr_type,
                                            int seg_index,
                                            int from_layer_num,
                                            int delta_x,
                                            int delta_y,
                                            int to_layer_num);

static void read_router_lookahead(const std::string& file);
static void write_router_lookahead(const std::string& file);

/******** Interface class member function definitions ********/

float SimpleLookahead::get_expected_cost(RRNodeId current_node, RRNodeId target_node, const t_conn_cost_params& params, float R_upstream) const {
    // Get the total cost using the combined delay and congestion costs
    auto [delay_cost, cong_cost] = get_expected_delay_and_cong(current_node, target_node, params, R_upstream);
    return delay_cost + cong_cost;
}

std::pair<float, float> SimpleLookahead::get_expected_delay_and_cong(RRNodeId from_node, RRNodeId to_node, const t_conn_cost_params& params, float /*R_upstream*/) const {
    auto& device_ctx = g_vpr_ctx.device();
    auto& rr_graph = device_ctx.rr_graph;

    float expected_delay_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
    float expected_cong_cost = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;

    e_rr_type from_type = rr_graph.node_type(from_node);
    util::Cost_Entry cost_entry(0, 0);
    if (is_chanxy(from_type)) {
        // TODO: handle CHANZ nodes
        int from_layer_num = rr_graph.node_layer_low(from_node);
        int to_layer_num = rr_graph.node_layer_low(to_node);

        auto [delta_x, delta_y] = util::get_xy_deltas(from_node, to_node);
        delta_x = abs(delta_x);
        delta_y = abs(delta_y);

        auto from_cost_index = rr_graph.node_cost_index(from_node);
        int from_seg_index = device_ctx.rr_indexed_data[from_cost_index].seg_index;

        cost_entry = get_wire_cost_entry(from_type, from_seg_index, from_layer_num, delta_x, delta_y, to_layer_num);
    }

    if (cost_entry.valid()) {
        float expected_delay = cost_entry.delay;
        float expected_cong = cost_entry.congestion;

        expected_delay_cost = params.criticality * expected_delay;
        expected_cong_cost = (1.0 - params.criticality) * expected_cong;
    }

    return std::make_pair(expected_delay_cost, expected_cong_cost);
}

void SimpleLookahead::read(const std::string& file) {
    const size_t num_layers = g_vpr_ctx.device().grid.get_num_layers();
    VTR_ASSERT_MSG(num_layers == 1, "Simple router look-ahead does not support 3-d architectures.");

    read_router_lookahead(file);
}

void SimpleLookahead::write(const std::string& file) const {
    const size_t num_layers = g_vpr_ctx.device().grid.get_num_layers();
    VTR_ASSERT_MSG(num_layers == 1, "Simple router look-ahead does not support 3-d architectures.");

    if (vtr::check_file_name_extension(file, ".csv")) {
        const int num_segs = std::max<int>(static_cast<int>(g_vpr_ctx.device().rr_graph.rr_segments().size()),
                                           simple_slice_map.max_seg_index() + 1);
        std::vector<int> simple_cost_map_size = {static_cast<int>(simple_cost_map.dim_size(0)),
                                                 static_cast<int>(simple_cost_map.dim_size(1)),
                                                 2,
                                                 num_segs,
                                                 static_cast<int>(simple_cost_map.dim_size(3)),
                                                 static_cast<int>(simple_cost_map.dim_size(4))};
        dump_readable_router_lookahead_map(file, simple_cost_map_size, get_wire_cost_entry);
    } else {
        VTR_ASSERT(vtr::check_file_name_extension(file, ".capnp") || vtr::check_file_name_extension(file, ".bin"));
        write_router_lookahead(file);
    }
}

/******** Function Definitions ********/

static util::Cost_Entry get_wire_cost_entry(e_rr_type rr_type, int seg_index, int from_layer_num, int delta_x, int delta_y, int to_layer_num) {
    VTR_ASSERT_SAFE(rr_type == e_rr_type::CHANX || rr_type == e_rr_type::CHANY);
    VTR_ASSERT_SAFE(from_layer_num < static_cast<int>(simple_cost_map.dim_size(0)));
    VTR_ASSERT_SAFE(to_layer_num < static_cast<int>(simple_cost_map.dim_size(1)));
    VTR_ASSERT_SAFE(delta_x < static_cast<int>(simple_cost_map.dim_size(3)));
    VTR_ASSERT_SAFE(delta_y < static_cast<int>(simple_cost_map.dim_size(4)));

    const int slice_idx = simple_slice_map.slice_for_chan_seg(rr_type, seg_index);
    if (slice_idx < 0) {
        return util::Cost_Entry();
    }
    return simple_cost_map[from_layer_num][to_layer_num][slice_idx][delta_x][delta_y];
}

void read_router_lookahead(const std::string& file) {
    vtr::ScopedStartFinishTimer timer("Loading router wire lookahead map");
    util::read_wire_cost_map_capnp(file, simple_cost_map, simple_slice_map);
}

void write_router_lookahead(const std::string& file) {
    util::write_wire_cost_map_capnp(file, simple_cost_map, simple_slice_map);
}

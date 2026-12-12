#include "router_lookahead_extended_map.h"

#include <algorithm>
#include <cstddef>
#include <vector>
#include <queue>

#include "connection_router_interface.h"
#include "describe_rr_node.h"
#include "router_lookahead_map_utils.h"
#include "router_lookahead_sampling.h"
#include "globals.h"
#include "vpr_utils.h"
#include "vtr_time.h"
#include "vtr_geometry.h"

#include "route_common.h"
#include "route_debug.h"

#ifdef VTR_ENABLE_CAPNPROTO
#include "capnp/serialize.h"
#include "extended_map_lookahead.capnp.h"
#include "ndmatrix_serdes.h"
#include "mmap_file.h"
#include "serdes_utils.h"
#endif

#if defined(VPR_USE_TBB)
#include <tbb/parallel_for_each.h>
#endif

// We're profiling routing cost over many tracks for each wire type, so we'll
// have many cost entries at each |dx|,|dy| offset. We keep the smallest one.

#define CONNECTION_BOX_LOOKAHEAD_MAP_PRINT_COST_MAPS

// Don't continue storing a path after hitting a lower-or-same cost entry.
static constexpr bool BREAK_ON_MISS = false;

/**
 * @brief Threshold indicating the minimum number of paths to sample for each point in a sample region
 *
 * Each sample region contains a set of points containing the starting nodes from which the Dijkstra expansions
 * are performed.
 * Each node produces a number N of paths that are being explored exhaustively until no more expansions are possible,
 * and the number of paths for each Dijkstra run is added to the total number of paths found when computing a sample region
 * In case there are still points in a region that were not picked to perform the Dijkstra expansion, and the
 * MIN_PATH_COUNT threshold has been reached, the sample region is intended to be complete and the computation of a next
 * sample region begins.
 */
static constexpr int MIN_PATH_COUNT = 1000;

namespace {

/// @brief Priority queue entry that only calculates and stores the delay.
class PQEntryDelay {
  public:
    RRNodeId rr_node; ///<The RR node this entry represents
    float delay_cost; ///<The delay of the path to get to this node

    PQEntryDelay(RRNodeId set_rr_node, int switch_ind, const PQEntryDelay* parent);

    float cost() const {
        return delay_cost;
    }

    void adjust_Tsw(float amount) {
        delay_cost += amount;
    }

    bool operator>(const PQEntryDelay& obj) const {
        return delay_cost > obj.delay_cost;
    }
};

/// @brief Priority queue entry that only calculates and stores the base cost.
class PQEntryBaseCost {
  public:
    RRNodeId rr_node; ///<The RR node this entry represents
    float base_cost;  ///<The base cost of the path to get to this node

    PQEntryBaseCost(RRNodeId set_rr_node, int switch_ind, const PQEntryBaseCost* parent);

    float cost() const {
        return base_cost;
    }

    void adjust_Tsw(float /* amount */) {
        // do nothing
    }

    bool operator>(const PQEntryBaseCost& obj) const {
        return base_cost > obj.base_cost;
    }
};

/// @brief Best path found so far to a node during the Dijkstra expansion.
struct t_search_path {
    float cost;    ///<Cost of the path to this node
    size_t parent; ///<Previous node on the path
    int edge;      ///<Edge index (from parent) used to reach this node
};

PQEntryDelay::PQEntryDelay(
    RRNodeId set_rr_node,
    int switch_ind,
    const PQEntryDelay* parent) {
    this->rr_node = set_rr_node;

    if (parent != nullptr) {
        const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
        float Tsw = rr_graph.rr_switch_inf(RRSwitchId(switch_ind)).Tdel_max;
        float Rsw = rr_graph.rr_switch_inf(RRSwitchId(switch_ind)).R;
        float Cnode = rr_graph.node_C(set_rr_node);
        float Rnode = rr_graph.node_R(set_rr_node);

        float T_linear = 0.f;
        if (rr_graph.rr_switch_inf(RRSwitchId(switch_ind)).buffered()) {
            T_linear = Tsw + Rsw * Cnode + 0.5 * Rnode * Cnode;
        } else { // Pass transistor
            T_linear = Tsw + 0.5 * Rsw * Cnode;
        }

        VTR_ASSERT(T_linear >= 0.);
        this->delay_cost = parent->delay_cost + T_linear;
    } else {
        this->delay_cost = 0.f;
    }
}

PQEntryBaseCost::PQEntryBaseCost(
    RRNodeId set_rr_node,
    int switch_ind,
    const PQEntryBaseCost* parent) {
    this->rr_node = set_rr_node;

    if (parent != nullptr) {
        const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
        if (rr_graph.rr_switch_inf(RRSwitchId(switch_ind)).configurable()) {
            this->base_cost = parent->base_cost + get_single_rr_cong_base_cost(set_rr_node);
        } else {
            this->base_cost = parent->base_cost;
        }
    } else {
        this->base_cost = 0.f;
    }
}

/// @brief Iterates over the children of the specified node and selectively pushes them onto the priority queue
template<typename Entry>
void expand_dijkstra_neighbours(const RRGraphView& rr_graph,
                                const Entry& parent_entry,
                                std::vector<t_search_path>& paths,
                                const std::vector<bool>& node_expanded,
                                std::priority_queue<Entry,
                                                    std::vector<Entry>,
                                                    std::greater<Entry>>& pq) {
    RRNodeId parent = parent_entry.rr_node;

    for (int iedge = 0; iedge < rr_graph.num_edges(parent); iedge++) {
        int child_node_ind = size_t(rr_graph.edge_sink_node(RRNodeId(parent), iedge));
        int switch_ind = rr_graph.edge_switch(parent, iedge);

        // skip this child if it has already been expanded from
        if (node_expanded[child_node_ind]) {
            continue;
        }

        Entry child_entry(RRNodeId(child_node_ind), switch_ind, &parent_entry);
        VTR_ASSERT(child_entry.cost() >= 0);

        // Create (if it doesn't exist) or update (if the new cost is lower)
        // to specified node
        t_search_path path_entry = {child_entry.cost(), size_t(parent), iedge};
        t_search_path& path = paths[child_node_ind];
        if (path_entry.cost < path.cost) {
            pq.push(child_entry);
            path = path_entry;
        }
    }
}

} // namespace

std::pair<float, float> ExtendedMapLookahead::get_src_opin_cost(RRNodeId from_node, int delta_x, int delta_y, int to_layer_num, const t_conn_cost_params& params) const {
    auto& device_ctx = g_vpr_ctx.device();
    auto& rr_graph = device_ctx.rr_graph;

    //When estimating costs from a SOURCE/OPIN we look-up to find which wire types (and the
    //cost to reach them) in f_src_opin_delays. Once we know what wire types are
    //reachable, we query the f_wire_cost_map (i.e. the wire lookahead) to get the final
    //delay to reach the sink.

    t_physical_tile_type_ptr tile_type = device_ctx.grid.get_physical_type({rr_graph.node_xlow(from_node),
                                                                            rr_graph.node_ylow(from_node),
                                                                            rr_graph.node_layer_low(from_node)});
    int tile_index = tile_type->index;

    int from_ptc = rr_graph.node_ptc_num(from_node);
    int from_layer_num = rr_graph.node_layer_low(from_node);

    if (this->src_opin_delays[from_layer_num][tile_index][from_ptc].empty()) {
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
        //down by a large factor to maintain some dynaimc range in case this value ends
        //up being processed (e.g. by the timing analyzer).
        //
        //The cost estimate should still be *extremely* large compared to a typical delay, and
        //so should ensure that the router de-prioritizes exploring this path, but does not
        //forbid the router from trying.
        float max = ROUTER_LOOKAHEAD_NO_PATH_SENTINEL;
        return std::make_pair(max, max);
    } else {
        //From the current SOURCE/OPIN we look-up the wiretypes which are reachable
        //and then add the estimates from those wire types for the distance of interest.
        //If there are multiple options we use the minimum value.
        float expected_delay_cost = std::numeric_limits<float>::infinity();
        float expected_cong_cost = std::numeric_limits<float>::infinity();

        for (const auto& kv : this->src_opin_delays[from_layer_num][tile_index][from_ptc][to_layer_num]) {
            const util::t_reachable_wire_inf& reachable_wire_inf = kv.second;

            util::Cost_Entry cost_entry;
            if (reachable_wire_inf.wire_rr_type == e_rr_type::SINK) {
                //Some pins maybe reachable via a direct (OPIN -> IPIN) connection.
                //In the lookahead, we treat such connections as 'special' wire types
                //with no delay/congestion cost
                cost_entry.delay = 0;
                cost_entry.congestion = 0;
            } else {
                //For an actual accessible wire, we query the wire look-up to get it's
                //delay and congestion cost estimates
                cost_entry = cost_map_.find_cost(reachable_wire_inf.wire_seg_index, delta_x, delta_y);
            }

            float this_delay_cost = (1. - params.criticality) * (reachable_wire_inf.delay + cost_entry.delay);
            float this_cong_cost = (params.criticality) * (reachable_wire_inf.congestion + cost_entry.congestion);

            expected_delay_cost = std::min(expected_delay_cost, this_delay_cost);
            expected_cong_cost = std::min(expected_cong_cost, this_cong_cost);
        }

        VTR_ASSERT(std::isfinite(expected_delay_cost) && std::isfinite(expected_cong_cost));
        return std::make_pair(expected_delay_cost, expected_cong_cost);
    }

    VTR_ASSERT_SAFE_MSG(false,
                        vtr::string_fmt("Lookahead failed to estimate cost from %s: %s",
                                        rr_node_arch_name(from_node, is_flat_).c_str(),
                                        describe_rr_node(device_ctx.rr_graph,
                                                         device_ctx.grid,
                                                         device_ctx.rr_indexed_data,
                                                         from_node,
                                                         is_flat_)
                                            .c_str())
                            .c_str());
}

/**
 * @brief Returns the CHAN -> IPIN delay to to_node, which gets added to the final expected delay
 *
 * The CHAN -> IPIN delay was removed from the cost map calculation, as it might tamper the addition
 * of a smaller cost to this node location. This might happen as not all the CHAN -> IPIN connection
 * have a delay, therefore, a different cost than the correct one might have been added to the cost
 * map location of the input node.
 *
 * The CHAN -> IPIN delay gets re-added to the final calculation as it effectively is a valid delay
 * to reach the destination.
 */
static float get_chan_ipin_delay(const util::t_chan_ipins_delays& chan_ipins_delays, RRNodeId to_node) {
    auto& device_ctx = g_vpr_ctx.device();
    auto& rr_graph = device_ctx.rr_graph;

    e_rr_type to_type = rr_graph.node_type(to_node);
    VTR_ASSERT(to_type == e_rr_type::SINK || to_type == e_rr_type::IPIN);

    t_physical_tile_type_ptr to_tile_type = device_ctx.grid.get_physical_type({rr_graph.node_xlow(to_node),
                                                                               rr_graph.node_ylow(to_node),
                                                                               rr_graph.node_layer_low(to_node)});
    int to_tile_index = to_tile_type->index;

    int to_ptc = rr_graph.node_ptc_num(to_node);
    int to_layer_num = rr_graph.node_layer_low(to_node);

    // chan_ipins_delays is populated by sampling a representative tile location for each
    // tile type using a bounded Dijkstra flood. If an IPIN's ptc was not reached during
    // that sampling (e.g. because it requires more hops than the expansion limit, or is
    // only reachable from outside the sampling bounding box), its ptc will be beyond the
    // end of the vector. Falling back to 0.0 means no CHAN->IPIN delay is subtracted for
    // that pin, making the lookahead slightly optimistic for those nets, which is
    // acceptable since the lookahead is a heuristic.
    float site_pin_delay = 0.f;
    const auto& tile_delays = chan_ipins_delays[to_layer_num][to_tile_index];
    if (to_ptc < (int)tile_delays.size()) {
        site_pin_delay = tile_delays[to_ptc].delay;
    }

    return site_pin_delay;
}

// derive a cost from the map between two nodes
// The criticality factor can range between 0 and 1 and weights the delay versus the congestion costs:
//      - value == 0    : congestion is the only cost factor that gets considered
//      - 0 < value < 1 : different weight on both delay and congestion
//      - value == 1    : delay is the only cost factor that gets considered
//
//  The from_node can be of one of the following types: CHANX, CHANY, SOURCE, OPIN
//  The to_node is always a SINK
std::pair<float, float> ExtendedMapLookahead::get_expected_delay_and_cong(RRNodeId from_node, RRNodeId to_node, const t_conn_cost_params& params, float /*R_upstream*/) const {
    if (from_node == to_node) {
        return std::make_pair(0., 0.);
    }

    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    int from_x = rr_graph.node_xlow(from_node);
    int from_y = rr_graph.node_ylow(from_node);

    int to_x = rr_graph.node_xlow(to_node);
    int to_y = rr_graph.node_ylow(to_node);

    int to_layer_num = rr_graph.node_layer_low(to_node);

    int dx = to_x - from_x;
    int dy = to_y - from_y;

    e_rr_type from_type = rr_graph.node_type(from_node);
    if (from_type == e_rr_type::SOURCE || from_type == e_rr_type::OPIN) {
        return this->get_src_opin_cost(from_node, dx, dy, to_layer_num, params);
    } else if (from_type == e_rr_type::IPIN) {
        return std::make_pair(0., 0.);
    }

    int from_seg_index = cost_map_.node_to_segment(size_t(from_node));
    util::Cost_Entry cost_entry = cost_map_.find_cost(from_seg_index, dx, dy);

    if (!cost_entry.valid()) {
        // there is no route
        VTR_LOGV_DEBUG(f_router_debug,
                       "Not connected %d (%s, %d) -> %d (%s)\n",
                       size_t(from_node), rr_graph.node_type_string(from_node), from_seg_index,
                       size_t(to_node), rr_graph.node_type_string(to_node));
        float infinity = std::numeric_limits<float>::infinity();
        return std::make_pair(infinity, infinity);
    }

    float expected_delay = cost_entry.delay;
    float expected_congestion = cost_entry.congestion;

    // The CHAN -> IPIN delay was removed from the cost map calculation, as it might tamper the addition
    // of a smaller cost to this node location. This might happen as not all the CHAN -> IPIN connection
    // have a delay, therefore, a different cost than the correct one might have been added to the cost
    // map location of the input node.
    //
    // The CHAN -> IPIN delay gets re-added to the final calculation as it effectively is a valid delay
    // to reach the destination.
    //
    // TODO: Capture this delay as a function of both the current wire type and the ipin to have a more
    //       realistic expected cost returned.
    float site_pin_delay = get_chan_ipin_delay(chan_ipins_delays, to_node);
    expected_delay += site_pin_delay;

    float expected_delay_cost = params.criticality * expected_delay;
    float expected_cong_cost = (1.0 - params.criticality) * expected_congestion;

    float expected_cost = expected_delay_cost + expected_cong_cost;

    VTR_LOGV_DEBUG(f_router_debug, "Requested lookahead from node %d to %d\n", size_t(from_node), size_t(to_node));
    const std::string& segment_name = rr_graph.rr_segments(RRSegmentId(from_seg_index)).name;
    VTR_LOGV_DEBUG(f_router_debug, "Lookahead returned %s (%d) with distance (%d, %d)\n",
                   segment_name.c_str(), from_seg_index,
                   dx, dy);
    VTR_LOGV_DEBUG(f_router_debug, "Lookahead delay: %g\n", expected_delay_cost);
    VTR_LOGV_DEBUG(f_router_debug, "Lookahead congestion: %g\n", expected_cong_cost);
    VTR_LOGV_DEBUG(f_router_debug, "Criticality: %g\n", params.criticality);
    VTR_LOGV_DEBUG(f_router_debug, "Lookahead cost: %g\n", expected_cost);
    VTR_LOGV_DEBUG(f_router_debug, "Site pin delay: %g\n", site_pin_delay);

    if (!std::isfinite(expected_cost)) {
        VTR_LOG_ERROR("infinite cost for segment %d at (%d, %d)\n", from_seg_index, (int)dx, (int)dy);
        VTR_ASSERT(0);
    }

    if (expected_cost < 0.f) {
        VTR_LOG_ERROR("negative cost for segment %d at (%d, %d)\n", from_seg_index, (int)dx, (int)dy);
        VTR_ASSERT(0);
    }

    return std::make_pair(expected_delay_cost, expected_cong_cost);
}

/**
 * @brief Adds the best cost routing path from start_node to current.rr_node to routing_costs
 *
 * This routine performs a backtrace from a destination node to the starting node of each path found during the dijkstra expansion.
 *
 * The routing costs table is updated for every partial path found between the destination and start nodes, only if the cost to reach
 * the intermediate node is lower than the one already stored in the routing costs table.
 *
 * @return Whether a new or cheaper sample was added to routing_costs
 */
template<typename Entry>
static bool add_paths(RRNodeId start_node,
                      Entry current,
                      const std::vector<t_search_path>& paths,
                      const util::t_chan_ipins_delays& chan_ipins_delays,
                      t_routing_costs& routing_costs) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;

    RRNodeId node = current.rr_node;

    bool new_sample_found = false;

    float site_pin_delay = get_chan_ipin_delay(chan_ipins_delays, node);

    // reconstruct the path
    std::vector<int> path;
    for (size_t i = paths[size_t(node)].parent; i != size_t(start_node); i = paths[i].parent) {
        VTR_ASSERT(i != std::numeric_limits<size_t>::max());
        path.push_back(i);
    }
    path.push_back(size_t(start_node));

    // The last hop of the path: from the last wire, through any MUX nodes (VIB muxes and local scatter-gather
    // muxes, see dijkstra_flood_to_ipins()), to the IPIN. path starts with the IPIN's parent.
    auto last_wire = std::ranges::find_if(path, [&rr_graph](int path_node) {
        return rr_graph.node_type(RRNodeId(path_node)) != e_rr_type::MUX;
    });
    VTR_ASSERT(last_wire != path.end());
    float cost_to_last_wire = (size_t(*last_wire) == size_t(start_node)) ? 0.f : paths[*last_wire].cost;
    float last_hop_cost = current.cost() - cost_to_last_wire;

    // site_pin_delay is the fastest last hop to this pin found while sampling (see dijkstra_flood_to_ipins()),
    // but this path's last hop can still be faster (e.g. its last wire is outside the sampled region). The costs
    // of the wires on such a path become negative below, and they are clamped to 0.
    // (For entries that only track the base cost, last_hop_cost is not a delay, and adjust_Tsw() does nothing.)
    const bool last_hop_faster_than_site_pin = (last_hop_cost < site_pin_delay);

    // The site_pin_delay gets subtracted from the current path as it might prevent the addition
    // of the path to the final routing costs.
    //
    // The site pin delay (or CHAN -> IPIN delay) is a constant adjustment that is added when querying
    // the lookahead.
    current.adjust_Tsw(-site_pin_delay);

    // add each node along the path subtracting the incremental costs from the current costs
    Entry start_to_here(start_node, UNDEFINED, nullptr);
    auto parent = start_node;
    for (auto it = path.rbegin(); it != path.rend(); it++) {
        RRNodeId this_node(*it);
        int seg_index = device_ctx.rr_indexed_data[rr_graph.node_cost_index(this_node)].seg_index;

        int from_x = rr_graph.node_xlow(this_node);
        int from_y = rr_graph.node_ylow(this_node);

        int to_x = rr_graph.node_xlow(node);
        int to_y = rr_graph.node_ylow(node);

        int delta_x, delta_y;
        delta_x = to_x - from_x;
        delta_y = to_y - from_y;

        vtr::Point<int> delta(delta_x, delta_y);

        t_routing_cost_key key = {
            seg_index,
            delta};

        if (size_t(this_node) != size_t(start_node)) {
            start_to_here = Entry(this_node, rr_graph.edge_switch(RRNodeId(parent), paths[*it].edge), &start_to_here);
            parent = this_node;
        }

        // A MUX node is not a wire type, so there is no map entry for it. Its cost is still in start_to_here.
        if (rr_graph.node_type(this_node) == e_rr_type::MUX) {
            continue;
        }

        float cost = current.cost() - start_to_here.cost();
        if (cost < 0.f && (cost > -10e-15 /* 10 femtosecond */ || last_hop_faster_than_site_pin)) {
            cost = 0.f;
        }

        VTR_ASSERT(cost >= 0.f);

        // Keep the smallest cost. This updates the Cost Entry relative to the current key.
        // The unique key is composed by:
        //      - segment_id
        //      - delta_x/y
        auto result = routing_costs.insert(std::make_pair(key, cost));
        if (!result.second) {
            if (cost < result.first->second) {
                result.first->second = cost;
                new_sample_found = true;
            } else if (BREAK_ON_MISS) {
                // This is an experimental feature to reduce CPU time.
                // Storing all partial paths generates a lot of extra data and map lookups and, if BREAK_ON_MISS is active,
                // the search for a minimum sample is stopped whenever a better partial path is not found.
                //
                // This can potentially prevent this routine to find the minimal sample though.
                break;
            }
        } else {
            new_sample_found = true;
        }
    }
    return new_sample_found;
}

/**
 * @brief Runs Dijkstra's algorithm from the specified node until all nodes have been visited.
 *
 * Each time an IPIN is visited, the paths to it are added to routing_costs (see add_paths()).
 * node_expanded and paths are scratch vectors sized to the RR graph; they are reset on entry.
 *
 * @return The maximum (last) minimum cost path stored, and the number of paths from start_node stored.
 */
template<typename Entry>
static std::pair<float, int> run_dijkstra(RRNodeId start_node,
                                          std::vector<bool>& node_expanded,
                                          std::vector<t_search_path>& paths,
                                          const util::t_chan_ipins_delays& chan_ipins_delays,
                                          t_routing_costs& routing_costs) {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    int path_count = 0;

    // a list of boolean flags (one for each rr node) to figure out if a
    // certain node has already been expanded
    std::fill(node_expanded.begin(), node_expanded.end(), false);
    // For each node keep a list of the cost with which that node has been
    // visited (used to determine whether to push a candidate node onto the
    // expansion queue.
    // Also store the parent node so we can reconstruct a specific path.
    std::fill(paths.begin(), paths.end(), t_search_path{std::numeric_limits<float>::infinity(), std::numeric_limits<size_t>::max(), -1});
    // a priority queue for expansion
    // TODO: Try a vtr::priority_queue passed in by the caller and emptied with
    // clear(), like node_expanded and paths, instead of a new queue for every call.
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pq;

    // first entry has no upstream delay or congestion
    Entry first_entry(start_node, UNDEFINED, nullptr);
    float max_cost = first_entry.cost();

    pq.push(first_entry);

    // now do routing
    while (!pq.empty()) {
        Entry current = pq.top();
        pq.pop();

        RRNodeId node = current.rr_node;

        // check that we haven't already expanded from this node
        if (node_expanded[size_t(node)]) {
            continue;
        }

        // if this node is an ipin record its congestion/delay in routing_costs
        if (rr_graph.node_type(node) == e_rr_type::IPIN) {
            // the last cost should be the highest
            max_cost = current.cost();

            path_count++;
            add_paths<Entry>(start_node, current, paths, chan_ipins_delays, routing_costs);
        } else {
            expand_dijkstra_neighbours(rr_graph, current, paths, node_expanded, pq);
            node_expanded[size_t(node)] = true;
        }
    }
    return std::make_pair(max_cost, path_count);
}

// compute the cost maps for lookahead
void ExtendedMapLookahead::compute(const std::vector<t_segment_inf>& segment_inf) {
    this->src_opin_delays = util::compute_router_src_opin_lookahead(is_flat_, route_verbosity_, device_model_warnings_);

    this->chan_ipins_delays = util::compute_router_chan_ipin_lookahead(route_verbosity_, device_model_warnings_);

    vtr::ScopedStartFinishTimer timer("Computing connection box lookahead map");

    size_t num_segments = segment_inf.size();
    std::vector<SampleRegion> sample_regions = find_sample_regions(num_segments);

    /* free previous delay map and allocate new one */
    auto& device_ctx = g_vpr_ctx.device();
    cost_map_.set_counts(segment_inf.size());

    t_routing_costs all_delay_costs;
    t_routing_costs all_base_costs;

    /* run Dijkstra's algorithm for each segment type & channel type combination */
#if defined(VPR_USE_TBB) // Run in parallel
    std::mutex all_costs_mutex;
    tbb::parallel_for_each(sample_regions, [&](const SampleRegion& region) {
#else // Run serially
    for (const auto& region : sample_regions) {
#endif
        // holds the cost entries for a run
        t_routing_costs delay_costs;
        t_routing_costs base_costs;
        int total_path_count = 0;
        std::vector<bool> node_expanded(device_ctx.rr_graph.num_nodes());
        std::vector<t_search_path> paths(device_ctx.rr_graph.num_nodes());

        // Each point in a sample region contains a set of nodes. Each node becomes a starting node
        // for the dijkstra expansions, and different paths are explored to reach different locations.
        //
        // If the nodes get exhausted or the minimum number of paths is reached (set by MIN_PATH_COUNT)
        // the routine exits and the costs added to the collection of all the costs found so far.
        for (auto& point : region.points) {
            // statistics
            vtr::Timer run_timer;
            float max_delay_cost = 0.f;
            float max_base_cost = 0.f;
            int path_count = 0;
            for (auto node : point.nodes) {
                // For each starting node, two different expansions are performed, one to find minimum delay
                // and the second to find minimum base costs.
                //
                // NOTE: Doing two separate dijkstra expansions, each finding a minimum value leads to have an optimistic lookahead,
                //       given that delay and base costs may not be simultaneously achievements.
                //       Experiments have shown that the having two separate expansions lead to better results for Series 7 devices, but
                //       this might not be true for Stratix ones.
                {
                    auto result = run_dijkstra<PQEntryDelay>(node, node_expanded, paths, chan_ipins_delays, delay_costs);
                    max_delay_cost = std::max(max_delay_cost, result.first);
                    path_count += result.second;
                }
                {
                    auto result = run_dijkstra<PQEntryBaseCost>(node, node_expanded, paths, chan_ipins_delays, base_costs);
                    max_base_cost = std::max(max_base_cost, result.first);
                    path_count += result.second;
                }
            }

            if (path_count > 0) {
                VTR_LOG("Expanded %d paths of segment type %s(%d) starting at (%d, %d) from %d segments, max_cost %e %e (%g paths/sec)\n",
                        path_count, segment_inf[region.segment_type].name.c_str(), region.segment_type,
                        point.location.x(), point.location.y(),
                        (int)point.nodes.size(),
                        max_delay_cost, max_base_cost,
                        path_count / run_timer.elapsed_sec());
            }

            total_path_count += path_count;
            if (total_path_count > MIN_PATH_COUNT) {
                break;
            }
        }

#if defined(VPR_USE_TBB)
        // The mutex locks the common data structures that each worker uses to store the routing
        // expansion data.
        //
        // This because delay_costs and base_costs are in the worker's scope, so they can be run in parallel and
        // no data is shared among workers.
        // Instead, all_delay_costs and all_base_costs is a shared object between all the workers, hence the
        // need of a mutex when modifying their entries.
        all_costs_mutex.lock();
#endif

        if (total_path_count == 0) {
            VTR_LOGV_WARN(device_model_warnings_ || route_verbosity_ > 1,
                          "No paths found for sample region %s(%d, %d)\n",
                          segment_inf[region.segment_type].name.c_str(), region.grid_location.x(), region.grid_location.y());
        }

        // combine the cost map from this run with the final cost maps for each segment
        for (const auto& cost : delay_costs) {
            const auto& val = cost.second;
            auto result = all_delay_costs.insert(std::make_pair(cost.first, val));
            if (!result.second) {
                result.first->second = std::min(result.first->second, val);
            }
        }
        for (const auto& cost : base_costs) {
            const auto& val = cost.second;
            auto result = all_base_costs.insert(std::make_pair(cost.first, val));
            if (!result.second) {
                result.first->second = std::min(result.first->second, val);
            }
        }

#if defined(VPR_USE_TBB)
        all_costs_mutex.unlock();
    });
#else
    }
#endif

    VTR_LOG("Combining results\n");
    cost_map_.set_cost_map(all_delay_costs, all_base_costs, device_model_warnings_);

// diagnostics
#if defined(CONNECTION_BOX_LOOKAHEAD_MAP_PRINT_COST_ENTRIES)
    for (auto& cost : all_costs) {
        const auto& key = cost.first;
        const auto& val = cost.second;
        VTR_LOG("%d -> %d (%d, %d): %g, %g\n",
                val.from_node, val.to_node,
                key.delta.x(), key.delta.y(),
                val.cost_entry.delay, val.cost_entry.congestion);
    }
#endif

#if defined(CONNECTION_BOX_LOOKAHEAD_MAP_PRINT_COST_MAPS)
    for (size_t iseg = 0; iseg < num_segments; iseg++) {
        VTR_LOG("cost map for %s(%d)\n",
                segment_inf[iseg].name.c_str(), iseg);
        cost_map_.print(iseg);
    }
#endif

#if defined(CONNECTION_BOX_LOOKAHEAD_MAP_PRINT_EMPTY_MAPS)
    for (std::pair<int, int> p : cost_map_.list_empty()) {
        int ichan, iseg;
        std::tie(ichan, iseg) = p;
        VTR_LOG("cost map for %s(%d), chan %d EMPTY\n",
                segment_inf[iseg].name.c_str(), iseg, box_id);
    }
#endif
}

// get an expected minimum cost for routing from the current node to the target node
float ExtendedMapLookahead::get_expected_cost(
    RRNodeId current_node,
    RRNodeId target_node,
    const t_conn_cost_params& params,
    float R_upstream) const {
    auto& device_ctx = g_vpr_ctx.device();
    const auto& rr_graph = device_ctx.rr_graph;

    e_rr_type rr_type = rr_graph.node_type(current_node);

    if (rr_type == e_rr_type::CHANX || rr_type == e_rr_type::CHANY || rr_type == e_rr_type::SOURCE || rr_type == e_rr_type::OPIN) {
        float delay_cost, cong_cost;

        // Get the total cost using the combined delay and congestion costs
        std::tie(delay_cost, cong_cost) = get_expected_delay_and_cong(current_node, target_node, params, R_upstream);
        return delay_cost + cong_cost;
    } else if (rr_type == e_rr_type::IPIN) { /* Change if you're allowing route-throughs */
        // This is to return only the cost between the IPIN and SINK. No need to
        // query the cost map, as the routing of this connection is almost done.
        return device_ctx.rr_indexed_data[RRIndexedDataId(SINK_COST_INDEX)].base_cost;
    } else { /* Change this if you want to investigate route-throughs */
        return 0.;
    }
}

void ExtendedMapLookahead::read(const std::string& file) {
#ifndef VTR_ENABLE_CAPNPROTO
    cost_map_.read(file);

    this->src_opin_delays = util::compute_router_src_opin_lookahead(is_flat_, route_verbosity_, device_model_warnings_);

    this->chan_ipins_delays = util::compute_router_chan_ipin_lookahead(route_verbosity_, device_model_warnings_);
#else  // VTR_ENABLE_CAPNPROTO
    (void)file;
    VPR_THROW(VPR_ERROR_ROUTE, "MapLookahead::read not implemented");
#endif // VTR_ENABLE_CAPNPROTO
}

void ExtendedMapLookahead::write(const std::string& file) const {
#ifndef VTR_ENABLE_CAPNPROTO
    cost_map_.write(file);
#else  // VTR_ENABLE_CAPNPROTO
    (void)file;
    VPR_THROW(VPR_ERROR_ROUTE, "MapLookahead::write not implemented");
#endif // VTR_ENABLE_CAPNPROTO
}

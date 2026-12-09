#include "rr_graph_clock.h"

#include "globals.h"
#include "device_context.h"
#include "vpr_error.h"

#include "vtr_assert.h"
#include "vtr_time.h"
#include "vtr_util.h"

void ClockRRGraphBuilder::create_and_append_clock_rr_graph(int num_seg_types_x,
                                                           t_rr_edge_info_set* rr_edges_to_create) {
    vtr::ScopedStartFinishTimer timer("Build clock network routing resource graph");

    const auto& device_ctx = g_vpr_ctx.device();
    auto& clock_networks = device_ctx.clock_networks;
    auto& clock_routing = device_ctx.clock_connections;

    create_clock_networks_wires(clock_networks, num_seg_types_x, rr_edges_to_create);
    create_clock_networks_switches(clock_routing, rr_edges_to_create);
}

void ClockRRGraphBuilder::create_clock_networks_wires(const std::vector<std::unique_ptr<ClockNetwork>>& clock_networks,
                                                      int num_segments_x,
                                                      t_rr_edge_info_set* rr_edges_to_create) {
    // Add rr_nodes for each clock network wire
    for (auto& clock_network : clock_networks) {
        clock_network->create_rr_nodes_for_clock_network_wires(*this, rr_nodes_, *rr_graph_builder_, rr_edges_to_create, num_segments_x);
    }

    // Reduce the capacity of rr_nodes for performance
    rr_nodes_->shrink_to_fit();
}

void ClockRRGraphBuilder::create_clock_networks_switches(const std::vector<std::unique_ptr<ClockConnection>>& clock_connections,
                                                         t_rr_edge_info_set* rr_edges_to_create) {
    for (auto& clock_connection : clock_connections) {
        clock_connection->create_switches(*this, rr_edges_to_create);
    }
}

void ClockRRGraphBuilder::add_switch_location(std::string clock_name,
                                              std::string switch_point_name,
                                              int x,
                                              int y,
                                              int node_index) {
    // Note use of operator[] will automatically insert clock name if it doesn't exist
    clock_name_to_switch_points[clock_name].insert_switch_node_idx(switch_point_name, x, y, node_index);
}

void SwitchPoints::insert_switch_node_idx(std::string switch_point_name, int x, int y, int node_idx) {
    // Note use of operator[] will automatically insert switch name if it doesn't exit
    switch_point_name_to_switch_location[switch_point_name].insert_node_idx(x, y, node_idx);
}

void SwitchPoint::insert_node_idx(int x, int y, int node_idx) {
    // allocate 2d vector of grid size
    if (rr_node_indices.empty()) {
        auto& grid = g_vpr_ctx.device().grid;
        rr_node_indices.resize(grid.width());
        for (size_t i = 0; i < grid.width(); i++) {
            rr_node_indices[i].resize(grid.height());
        }
    }

    // insert node_idx at location
    rr_node_indices[x][y].push_back(node_idx);
    locations.insert({x, y});
}

std::vector<int> ClockRRGraphBuilder::get_rr_node_indices_at_switch_location(std::string clock_name,
                                                                             std::string switch_point_name,
                                                                             int x,
                                                                             int y,
                                                                             bool required) const {
    auto itter = clock_name_to_switch_points.find(clock_name);

    if (itter == clock_name_to_switch_points.end()) {
        if (!required) {
            return {};
        }
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                        "Clock network '%s' has no registered switch points (referenced via switch point '%s').\n"
                        "This usually means every instance of clock network '%s' failed to build. Check for "
                        "earlier \"drive point is not reachable\" warnings naming this network, which indicate "
                        "the drive switch_point's offset places it outside every instance's valid span.\n",
                        clock_name.c_str(), switch_point_name.c_str(), clock_name.c_str());
    }

    auto& switch_points = itter->second;
    std::vector<int> rr_node_indices = switch_points.get_rr_node_indices_at_location(clock_name, switch_point_name, x, y);

    if (rr_node_indices.empty() && required) {
        std::string valid_locations;
        for (auto& loc : switch_points.get_switch_locations(clock_name, switch_point_name)) {
            valid_locations += vtr::string_fmt(" (%d,%d)", loc.first, loc.second);
        }

        VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                        "Clock network '%s' has no switch point named '%s' registered at location (%d,%d).\n"
                        "This is usually caused by a mismatch between a <tap> element's locationx/locationy "
                        "and the xoffset/yoffset of the switch_point it refers to. These must specify the "
                        "exact same (x,y) location in the clock network architecture description.\n"
                        "Switch point '%s' is only registered at:%s\n",
                        clock_name.c_str(), switch_point_name.c_str(), x, y,
                        switch_point_name.c_str(),
                        valid_locations.empty() ? " <none>" : valid_locations.c_str());
    }

    return rr_node_indices;
}

std::vector<int> SwitchPoints::get_rr_node_indices_at_location(const std::string& clock_name,
                                                               std::string switch_point_name,
                                                               int x,
                                                               int y) const {
    auto itter = switch_point_name_to_switch_location.find(switch_point_name);

    if (itter == switch_point_name_to_switch_location.end()) {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                        "Clock network '%s' has no switch point named '%s'.\n"
                        "This is usually caused by a <clock_routing> tap referencing a switch point whose "
                        "xoffset/yoffset never landed on any instance of the network. Check for an earlier "
                        "\"does not correspond to any switch box location\" warning naming switch point '%s'.\n",
                        clock_name.c_str(), switch_point_name.c_str(), switch_point_name.c_str());
    }

    auto& switch_point = itter->second;
    std::vector<int> rr_node_indices = switch_point.get_rr_node_indices_at_location(x, y);
    return rr_node_indices;
}

std::vector<int> SwitchPoint::get_rr_node_indices_at_location(int x, int y) const {
    // Out-of-range or never-registered locations simply have no nodes here.
    // Callers (ClockRRGraphBuilder::get_rr_node_indices_at_switch_location) are
    // responsible for turning an empty result into a helpful error message,
    // since they have the clock/switch point names needed to explain the mismatch.
    if (x < 0 || y < 0 || size_t(x) >= rr_node_indices.size() || size_t(y) >= rr_node_indices[x].size()) {
        return {};
    }

    return rr_node_indices[x][y];
}

std::set<std::pair<int, int>> ClockRRGraphBuilder::get_switch_locations(std::string clock_name,
                                                                        std::string switch_point_name) const {
    auto itter = clock_name_to_switch_points.find(clock_name);

    if (itter == clock_name_to_switch_points.end()) {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                        "Clock network '%s' has no registered switch points (referenced via switch point '%s').\n"
                        "This usually means every instance of clock network '%s' failed to build. Check for "
                        "earlier \"drive point is not reachable\" warnings naming this network, which indicate "
                        "the drive switch_point's offset places it outside every instance's valid span.\n",
                        clock_name.c_str(), switch_point_name.c_str(), clock_name.c_str());
    }

    auto& switch_points = itter->second;
    return switch_points.get_switch_locations(clock_name, switch_point_name);
}

std::set<std::pair<int, int>> SwitchPoints::get_switch_locations(const std::string& clock_name, std::string switch_point_name) const {
    auto itter = switch_point_name_to_switch_location.find(switch_point_name);

    if (itter == switch_point_name_to_switch_location.end()) {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                        "Clock network '%s' has no switch point named '%s'.\n"
                        "This is usually caused by a <clock_routing> tap referencing a switch point whose "
                        "xoffset/yoffset never landed on any instance of the network. Check for an earlier "
                        "\"does not correspond to any switch box location\" warning naming switch point '%s'.\n",
                        clock_name.c_str(), switch_point_name.c_str(), switch_point_name.c_str());
    }

    auto& switch_point = itter->second;
    return switch_point.get_switch_locations();
}

std::set<std::pair<int, int>> SwitchPoint::get_switch_locations() const {
    // assert that switch is connected to nodes at the location
    VTR_ASSERT(!locations.empty());

    return locations;
}

int ClockRRGraphBuilder::get_and_increment_chanx_ptc_num() {
    // Reserved across the whole grid: safe for a rib/spine's single ptc, reused at every
    // (x,y) it touches, and cheap since there are only ever a handful of these networks.
    return reserve_chanx_ptc(0, grid_.width() - 1, 0, grid_.height() - 1);
}

int ClockRRGraphBuilder::get_and_increment_chany_ptc_num() {
    return reserve_chany_ptc(0, grid_.width() - 1, 0, grid_.height() - 1);
}

int ClockRRGraphBuilder::reserve_chanx_ptc(int x_lo, int x_hi, int y_lo, int y_hi) {
    return reserve_chan_ptc(e_rr_type::CHANX, x_lo, x_hi, y_lo, y_hi);
}

int ClockRRGraphBuilder::reserve_chany_ptc(int x_lo, int x_hi, int y_lo, int y_hi) {
    return reserve_chan_ptc(e_rr_type::CHANY, x_lo, x_hi, y_lo, y_hi);
}

int ClockRRGraphBuilder::reserve_chan_ptc(e_rr_type type, int x_lo, int x_hi, int y_lo, int y_hi) {
    VTR_ASSERT(type == e_rr_type::CHANX || type == e_rr_type::CHANY);

    vtr::NdMatrix<int, 2>& next_free_ptc = (type == e_rr_type::CHANX) ? chanx_next_free_ptc_ : chany_next_free_ptc_;
    int chan_max = (type == e_rr_type::CHANX) ? chan_width_.x_max : chan_width_.y_max;

    int ptc = 0;
    for (int x = x_lo; x <= x_hi; ++x) {
        for (int y = y_lo; y <= y_hi; ++y) {
            ptc = std::max(ptc, next_free_ptc[x][y]);
        }
    }
    for (int x = x_lo; x <= x_hi; ++x) {
        for (int y = y_lo; y <= y_hi; ++y) {
            next_free_ptc[x][y] = ptc + 1;
        }
    }
    return chan_max + ptc;
}

void ClockRRGraphBuilder::update_chan_width(t_chan_width* chan_width) const {
    // x_list is indexed by row (y): the extra chanx ptcs needed at row y is the highest
    // local reservation made anywhere in that row, not the total reserved over the whole
    // grid (chanx_next_free_ptc_ is already dense per-location, see reserve_chanx_ptc).
    int max_chanx_extra = 0;
    for (size_t y = 0; y < grid_.height(); ++y) {
        int row_extra = 0;
        for (size_t x = 0; x < grid_.width(); ++x) {
            row_extra = std::max(row_extra, chanx_next_free_ptc_[x][y]);
        }
        chan_width->x_list[y] += row_extra;
        max_chanx_extra = std::max(max_chanx_extra, row_extra);
    }
    chan_width->x_max += max_chanx_extra;

    // y_list is indexed by column (x); same reasoning as above, transposed.
    int max_chany_extra = 0;
    for (size_t x = 0; x < grid_.width(); ++x) {
        int col_extra = 0;
        for (size_t y = 0; y < grid_.height(); ++y) {
            col_extra = std::max(col_extra, chany_next_free_ptc_[x][y]);
        }
        chan_width->y_list[x] += col_extra;
        max_chany_extra = std::max(max_chany_extra, col_extra);
    }
    chan_width->y_max += max_chany_extra;

    chan_width->max = std::max(chan_width->max, chan_width->x_max);
    chan_width->max = std::max(chan_width->max, chan_width->y_max);
}

size_t ClockRRGraphBuilder::estimate_additional_nodes(const DeviceGrid& grid) {
    size_t num_additional_nodes = 0;

    const auto& device_ctx = g_vpr_ctx.device();
    auto& clock_networks = device_ctx.clock_networks;
    auto& clock_routing = device_ctx.clock_connections;

    for (auto& clock_network : clock_networks) {
        num_additional_nodes += clock_network->estimate_additional_nodes(grid);
    }
    for (auto& clock_connection : clock_routing) {
        num_additional_nodes += clock_connection->estimate_additional_nodes();
    }

    return num_additional_nodes;
}

void ClockRRGraphBuilder::map_relative_seg_indices(const t_unified_to_parallel_seg_index& indices_map) {
    const auto& device_ctx = g_vpr_ctx.device();

    for (auto& clock_network : device_ctx.clock_networks)
        clock_network->map_relative_seg_indices(indices_map);
}

void ClockRRGraphBuilder::add_edge(t_rr_edge_info_set* rr_edges_to_create,
                                   RRNodeId src_node,
                                   RRNodeId sink_node,
                                   int arch_switch_idx,
                                   bool edge_remapped) const {
    // This self-edge check was added since adding self-edges caused some routing
    // algorithms to create an infinite loop. Self-edges should not occur naturally
    // in an RR-graph, so added an assert here to prevent them from being created.
    VTR_ASSERT_MSG(src_node != sink_node, "Should not add an edge from a node to itself.");

    VTR_ASSERT(edge_remapped == false);
    const auto& device_ctx = g_vpr_ctx.device();
    VTR_ASSERT(arch_switch_idx < (int)device_ctx.arch_switch_inf.size());
    rr_edges_to_create->emplace_back(src_node, sink_node, arch_switch_idx, edge_remapped);

    const auto& sw = device_ctx.arch_switch_inf[arch_switch_idx];
    if (!sw.buffered() && !sw.configurable()) {
        // This is short, create a reverse edge.
        rr_edges_to_create->emplace_back(sink_node, src_node, arch_switch_idx, edge_remapped);
    }
}

/**
 * @file rr_graph_masked_ipin_edges.cpp
 * @brief Definitions of the functions which connect block input pins to the masked segments.
 */

#include "rr_graph_masked_ipin_edges.h"

#include <algorithm>
#include <array>

#include "device_grid.h"
#include "globals.h"
#include "rr_edge.h"
#include "rr_graph2.h"
#include "rr_graph_builder.h"
#include "rr_graph_chan_seg_details.h"
#include "rr_graph_view.h"
#include "vtr_assert.h"

/// The wires of one segment type which have an input tap at a channel position, in track order.
/// Entry 0 holds the INC wires (or all wires if bidirectional), and entry 1 the DEC wires.
using t_tapped_wires = std::array<std::vector<RRNodeId>, 2>;

//
// Static function declarations
//

/// @brief Returns true if only some positions along the wires of a segment have an input tap.
static bool is_masked_segment(const t_segment_inf& segment);

/**
 * @brief Finds the wires of the masked segments which have an input tap at a channel position.
 *
 * @param rr_graph     The RR graph.
 * @param loc          The channel position.
 * @param chan_type    CHANX or CHANY.
 * @param chan_details Segment details of the channels of this type.
 * @param segment_inf  All segment types.
 * @return The wires of each segment type [0..num_segments-1]. Empty for the segments which are not masked.
 */
static std::vector<t_tapped_wires> find_tapped_wires(const RRGraphView& rr_graph,
                                                     const t_physical_tile_loc& loc,
                                                     e_rr_type chan_type,
                                                     const t_chan_details& chan_details,
                                                     const std::vector<t_segment_inf>& segment_inf);

/**
 * @brief Connects the input pins on one side of a tile to the wires next to them.
 *
 * @param rr_graph            The RR graph.
 * @param grid                The device grid.
 * @param tile_loc            The grid location of the tile (of any part of it, if it is a large tile).
 * @param side                The side of the tile which faces the channel.
 * @param tapped_wires        The result of find_tapped_wires() for the channel position.
 * @param Fc_in_masked        The result of extract_masked_fc_in().
 * @param wire_to_ipin_switch Architecture switch of the edges.
 * @param num_dirs            Number of wire directions.
 * @param rr_edges_to_create  The edges are appended to this list.
 */
static void connect_tile_side(const RRGraphView& rr_graph,
                              const DeviceGrid& grid,
                              const t_physical_tile_loc& tile_loc,
                              e_side side,
                              const std::vector<t_tapped_wires>& tapped_wires,
                              const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                              int wire_to_ipin_switch,
                              int num_dirs,
                              t_rr_edge_info_set& rr_edges_to_create);

/**
 * @brief Connects the tiles on both sides of a channel to the wires in it.
 *
 * @param rr_graph_builder    The RR graph to add the edges to.
 * @param rr_graph            Read-only view of the same RR graph.
 * @param grid                The device grid.
 * @param layer               Layer of the channel.
 * @param chan_type           CHANX or CHANY.
 * @param chan_index          The y-coordinate of a CHANX channel, or the x-coordinate of a CHANY channel.
 * @param chan_details        Segment details of the channels of this type.
 * @param segment_inf         All segment types.
 * @param Fc_in_masked        The result of extract_masked_fc_in().
 * @param wire_to_ipin_switch Architecture switch of the edges.
 * @param num_dirs            Number of wire directions.
 * @return The number of edges added.
 */
static int connect_channel(RRGraphBuilder& rr_graph_builder,
                           const RRGraphView& rr_graph,
                           const DeviceGrid& grid,
                           int layer,
                           e_rr_type chan_type,
                           int chan_index,
                           const t_chan_details& chan_details,
                           const std::vector<t_segment_inf>& segment_inf,
                           const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                           int wire_to_ipin_switch,
                           int num_dirs);

//
// Static function definitions
//

static bool is_masked_segment(const t_segment_inf& segment) {
    // Longlines are always fully populated, and CHANZ wires do not use the <cb> patterns
    if (segment.longline || segment.parallel_axis == e_parallel_axis::Z_AXIS) {
        return false;
    }
    return std::ranges::find(segment.cb_in, false) != segment.cb_in.end();
}

static std::vector<t_tapped_wires> find_tapped_wires(const RRGraphView& rr_graph,
                                                     const t_physical_tile_loc& loc,
                                                     e_rr_type chan_type,
                                                     const t_chan_details& chan_details,
                                                     const std::vector<t_segment_inf>& segment_inf) {
    // CHANX channels are numbered by their y-coordinate and run along x. CHANY channels are the opposite.
    const int chan_index = (chan_type == e_rr_type::CHANX) ? loc.y : loc.x;
    const int pos_along_chan = (chan_type == e_rr_type::CHANX) ? loc.x : loc.y;

    const t_chan_seg_details* seg_details = chan_details[loc.x][loc.y].data();
    const std::vector<int>& interposer_cuts = get_chan_interposer_cuts(chan_type);

    std::vector<t_tapped_wires> tapped_wires(segment_inf.size());
    for (int track = 0; track < (int)chan_details.dim_size(2); track++) {
        // Skip the tracks which do not exist here
        if (seg_details[track].length() == 0) {
            continue;
        }

        // abs_index() is the index among all segment types, like in segment_inf and Fc_in_masked.
        // index() only counts the segment types of this channel direction.
        const int iseg = seg_details[track].abs_index();
        if (!is_masked_segment(segment_inf[iseg])
            || !is_cblock(chan_index, pos_along_chan, track, seg_details, interposer_cuts, e_cb_pins::IN)) {
            continue;
        }

        RRNodeId wire_node = rr_graph.node_lookup().find_node(loc.layer_num, loc.x, loc.y, chan_type, track);
        if (wire_node) {
            const int dir = (seg_details[track].direction() == Direction::DEC) ? 1 : 0;
            tapped_wires[iseg][dir].push_back(wire_node);
        }
    }
    return tapped_wires;
}

static void connect_tile_side(const RRGraphView& rr_graph,
                              const DeviceGrid& grid,
                              const t_physical_tile_loc& tile_loc,
                              e_side side,
                              const std::vector<t_tapped_wires>& tapped_wires,
                              const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                              int wire_to_ipin_switch,
                              int num_dirs,
                              t_rr_edge_info_set& rr_edges_to_create) {
    // The input pins here, in order of pin number. There are none if the tile is EMPTY, or if this is
    // a side of a tile at the device edge on which pins have no nodes.
    const std::vector<RRNodeId> pin_nodes = rr_graph.node_lookup().find_pin_nodes_at_side(tile_loc.layer_num, tile_loc.x, tile_loc.y,
                                                                                          e_rr_type::IPIN, side);
    const vtr::Matrix<int>& type_fc = Fc_in_masked[grid.get_physical_type(tile_loc)->index];

    for (size_t iseg = 0; iseg < tapped_wires.size(); iseg++) {
        // Each pin starts one wire after the previous pin, so that the pins use different wires. The
        // first pin starts at a different wire at each location and side. Otherwise, the same output
        // pins, which also pick wires in track order, would reach the same input pins everywhere.
        int first_wire = tile_loc.x + tile_loc.y + (int)side;

        for (RRNodeId pin_node : pin_nodes) {
            const int pin_fc = type_fc[rr_graph.node_pin_num(pin_node)][iseg];
            if (pin_fc == 0) {
                continue;
            }

            // Each direction provides an equal share of the connections. If it has fewer wires than that,
            // the pin connects to all of them, and the other direction does not make up for the rest.
            VTR_ASSERT(pin_fc % num_dirs == 0);
            for (int dir = 0; dir < num_dirs; dir++) {
                const std::vector<RRNodeId>& wires = tapped_wires[iseg][dir];
                const int num_wires = wires.size();
                const int num_conns = std::min(pin_fc / num_dirs, num_wires);

                // Space the connections of the pin evenly over the wires. The connections are at least
                // one wire apart (num_conns <= num_wires), so they never use the same wire twice.
                for (int iconn = 0; iconn < num_conns; iconn++) {
                    const int iwire = (first_wire + iconn * num_wires / num_conns) % num_wires;
                    rr_edges_to_create.emplace_back(wires[iwire], pin_node, wire_to_ipin_switch, false);
                }
            }
            first_wire++;
        }
    }
}

static int connect_channel(RRGraphBuilder& rr_graph_builder,
                           const RRGraphView& rr_graph,
                           const DeviceGrid& grid,
                           int layer,
                           e_rr_type chan_type,
                           int chan_index,
                           const t_chan_details& chan_details,
                           const std::vector<t_segment_inf>& segment_inf,
                           const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                           int wire_to_ipin_switch,
                           int num_dirs) {
    const bool is_chanx = (chan_type == e_rr_type::CHANX);
    const int last_pos = (int)(is_chanx ? grid.width() : grid.height()) - 2;

    t_rr_edge_info_set rr_edges_to_create;
    for (int pos = 1; pos <= last_pos; pos++) {
        const t_physical_tile_loc loc = is_chanx ? t_physical_tile_loc(pos, chan_index, layer) : t_physical_tile_loc(chan_index, pos, layer);
        const std::vector<t_tapped_wires> tapped_wires = find_tapped_wires(rr_graph, loc, chan_type, chan_details, segment_inf);

        // The channel runs between the tile at loc, and the tile above it (CHANX) or to its right (CHANY)
        const t_physical_tile_loc next_loc = is_chanx ? t_physical_tile_loc(loc.x, loc.y + 1, layer) : t_physical_tile_loc(loc.x + 1, loc.y, layer);
        connect_tile_side(rr_graph, grid, loc, is_chanx ? TOP : RIGHT, tapped_wires,
                          Fc_in_masked, wire_to_ipin_switch, num_dirs, rr_edges_to_create);
        connect_tile_side(rr_graph, grid, next_loc, is_chanx ? BOTTOM : LEFT, tapped_wires,
                          Fc_in_masked, wire_to_ipin_switch, num_dirs, rr_edges_to_create);
    }

    // A pin which is at several locations next to the channel may have picked the same wire more than once
    uniquify_edges(rr_edges_to_create);
    rr_graph_builder.alloc_and_load_edges(&rr_edges_to_create);
    return rr_edges_to_create.size();
}

//
// Non-static function definitions
//

std::vector<vtr::Matrix<int>> extract_masked_fc_in(std::vector<vtr::Matrix<int>>& Fc_in,
                                                   const std::vector<t_physical_tile_type>& types,
                                                   const std::vector<t_segment_inf>& segment_inf) {
    if (std::ranges::none_of(segment_inf, is_masked_segment)) {
        return {};
    }

    std::vector<vtr::Matrix<int>> Fc_in_masked;
    bool has_masked_conns = false;

    for (const t_physical_tile_type& type : types) {
        vtr::Matrix<int>& type_fc = Fc_in[type.index];
        Fc_in_masked.emplace_back(std::array<size_t, 2>{type_fc.dim_size(0), type_fc.dim_size(1)}, 0);

        for (size_t iseg = 0; iseg < segment_inf.size(); iseg++) {
            if (!is_masked_segment(segment_inf[iseg])) {
                continue;
            }

            // If the pattern is all 0, the segment never connects to input pins, whatever its Fc_in is
            const bool has_tap = std::ranges::find(segment_inf[iseg].cb_in, true) != segment_inf[iseg].cb_in.end();
            for (int ipin = 0; ipin < type.num_pins; ipin++) {
                // Pins which only connect to global networks have no connection block
                if (has_tap && !type.is_ignored_pin[ipin] && type_fc[ipin][iseg] > 0) {
                    Fc_in_masked[type.index][ipin][iseg] = type_fc[ipin][iseg];
                    has_masked_conns = true;
                }
                type_fc[ipin][iseg] = 0;
            }
        }
    }

    if (!has_masked_conns) {
        Fc_in_masked.clear();
    }
    return Fc_in_masked;
}

int add_masked_ipin_edges(RRGraphBuilder& rr_graph_builder,
                          const RRGraphView& rr_graph,
                          const DeviceGrid& grid,
                          const std::vector<t_segment_inf>& segment_inf,
                          const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                          const t_chan_details& chan_details_x,
                          const t_chan_details& chan_details_y,
                          int wire_to_ipin_switch,
                          e_directionality directionality) {
    VTR_ASSERT(!Fc_in_masked.empty());

    const std::vector<bool>& inter_cluster_prog_rr = g_vpr_ctx.device().inter_cluster_prog_routing_resources;
    const int num_dirs = (directionality == UNI_DIRECTIONAL) ? 2 : 1;

    int num_edges = 0;
    for (int layer = 0; layer < (int)grid.get_num_layers(); layer++) {
        // Skip the dies without inter-cluster programmable routing
        if (!inter_cluster_prog_rr.at(layer)) {
            continue;
        }

        // There are no channels around the outside of the device
        for (int y = 0; y < (int)grid.height() - 1; y++) {
            num_edges += connect_channel(rr_graph_builder, rr_graph, grid, layer, e_rr_type::CHANX, y, chan_details_x,
                                         segment_inf, Fc_in_masked, wire_to_ipin_switch, num_dirs);
        }
        for (int x = 0; x < (int)grid.width() - 1; x++) {
            num_edges += connect_channel(rr_graph_builder, rr_graph, grid, layer, e_rr_type::CHANY, x, chan_details_y,
                                         segment_inf, Fc_in_masked, wire_to_ipin_switch, num_dirs);
        }
    }

    return num_edges;
}

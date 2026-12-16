#include "rr_graph_masked_ipin_edges.h"

#include <algorithm>
#include <array>

#include "device_grid.h"
#include "globals.h"
#include "rr_edge.h"
#include "rr_graph2.h"
#include "rr_graph_builder.h"
#include "rr_graph_chan_seg_details.h"
#include "rr_spatial_lookup.h"
#include "vtr_assert.h"

/// The wires of one segment type which have an input tap at a channel position, in track order.
/// Entry 0 holds the INC wires (or all wires if bidirectional), and entry 1 the DEC wires.
typedef std::array<std::vector<RRNodeId>, 2> t_tapped_wires;

//
// Static function declarations
//

/// @brief Returns true if only some positions along the wires of a segment have an input tap.
static bool is_masked_segment(const t_segment_inf& segment);

/// @brief Returns the number of wire directions. Each one provides an equal share of the connections of a pin.
static int get_num_dirs(e_directionality directionality);

/**
 * @brief Finds the wires which have an input tap at a channel position.
 *
 * @param node_lookup  Finds the nodes of the wires.
 * @param layer        Layer of the channel.
 * @param x            Grid x-coordinate of the channel position.
 * @param y            Grid y-coordinate of the channel position.
 * @param chan_type    CHANX or CHANY.
 * @param chan_details Segment details of the channels of this type.
 * @param num_segments Number of segment types.
 * @return The wires of each segment type [0..num_segments-1].
 */
static std::vector<t_tapped_wires> find_tapped_wires(const RRSpatialLookup& node_lookup,
                                                     int layer,
                                                     int x,
                                                     int y,
                                                     e_rr_type chan_type,
                                                     const t_chan_details& chan_details,
                                                     size_t num_segments);

/**
 * @brief Connects the input pins on one side of a tile to the wires next to them.
 *
 * @param node_lookup         Finds the nodes of the pins.
 * @param grid                The device grid.
 * @param tile_loc            The grid location of the tile (of any part of it, if it is a large tile).
 * @param side                The side of the tile which faces the channel.
 * @param tapped_wires        The result of find_tapped_wires() for the channel position.
 * @param Fc_in_masked        The result of extract_masked_fc_in().
 * @param wire_to_ipin_switch Architecture switch of the edges.
 * @param num_dirs            Number of wire directions.
 * @param rr_edges_to_create  The edges are appended to this list.
 */
static void connect_tile_side(const RRSpatialLookup& node_lookup,
                              const DeviceGrid& grid,
                              const t_physical_tile_loc& tile_loc,
                              e_side side,
                              const std::vector<t_tapped_wires>& tapped_wires,
                              const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                              int wire_to_ipin_switch,
                              int num_dirs,
                              t_rr_edge_info_set& rr_edges_to_create);

/**
 * @brief Connects the two tiles on either side of a channel position to the wires at that position.
 *
 * @param rr_graph_builder    The RR graph to add the edges to.
 * @param grid                The device grid.
 * @param loc                 The channel position.
 * @param chan_type           CHANX or CHANY.
 * @param chan_details        Segment details of the channels of this type.
 * @param Fc_in_masked        The result of extract_masked_fc_in().
 * @param wire_to_ipin_switch Architecture switch of the edges.
 * @param num_dirs            Number of wire directions.
 * @return The number of edges added.
 */
static int connect_chan_position(RRGraphBuilder& rr_graph_builder,
                                 const DeviceGrid& grid,
                                 const t_physical_tile_loc& loc,
                                 e_rr_type chan_type,
                                 const t_chan_details& chan_details,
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

static int get_num_dirs(e_directionality directionality) {
    return (directionality == UNI_DIRECTIONAL) ? 2 : 1;
}

static std::vector<t_tapped_wires> find_tapped_wires(const RRSpatialLookup& node_lookup,
                                                     int layer,
                                                     int x,
                                                     int y,
                                                     e_rr_type chan_type,
                                                     const t_chan_details& chan_details,
                                                     size_t num_segments) {
    // CHANX channels are numbered by their y-coordinate and run along x. CHANY channels are the opposite.
    const int chan_index = (chan_type == e_rr_type::CHANX) ? y : x;
    const int pos_along_chan = (chan_type == e_rr_type::CHANX) ? x : y;

    const t_chan_seg_details* seg_details = chan_details[x][y].data();
    const std::vector<int>& interposer_cuts = get_chan_interposer_cuts(chan_type);

    std::vector<t_tapped_wires> tapped_wires(num_segments);
    for (int track = 0; track < (int)chan_details.dim_size(2); track++) {
        // Skip the tracks which do not exist here, or have no tap here
        if (seg_details[track].length() == 0
            || !is_cblock(chan_index, pos_along_chan, track, seg_details, interposer_cuts, e_cb_pins::IN)) {
            continue;
        }

        RRNodeId wire_node = node_lookup.find_node(layer, x, y, chan_type, track);
        if (wire_node) {
            const int dir = (seg_details[track].direction() == Direction::DEC) ? 1 : 0;
            tapped_wires[seg_details[track].abs_index()][dir].push_back(wire_node);
        }
    }
    return tapped_wires;
}

static void connect_tile_side(const RRSpatialLookup& node_lookup,
                              const DeviceGrid& grid,
                              const t_physical_tile_loc& tile_loc,
                              e_side side,
                              const std::vector<t_tapped_wires>& tapped_wires,
                              const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                              int wire_to_ipin_switch,
                              int num_dirs,
                              t_rr_edge_info_set& rr_edges_to_create) {
    t_physical_tile_type_ptr tile_type = grid.get_physical_type(tile_loc);
    const std::vector<bool>& is_pin_here = tile_type->pinloc[grid.get_width_offset(tile_loc)][grid.get_height_offset(tile_loc)][side];
    const vtr::Matrix<int>& type_fc = Fc_in_masked[tile_type->index];

    for (size_t iseg = 0; iseg < tapped_wires.size(); iseg++) {
        // Each pin starts one wire after the previous pin, so that the pins use different wires. The
        // first pin starts at a different wire at each location and side. Otherwise, the same output
        // pins, which also pick wires in track order, would reach the same input pins everywhere.
        int first_wire = tile_loc.x + tile_loc.y + (int)side;

        for (int ipin = 0; ipin < tile_type->num_pins; ipin++) {
            const int pin_fc = type_fc[ipin][iseg];
            if (!is_pin_here[ipin] || pin_fc == 0) {
                continue;
            }

            RRNodeId pin_node = node_lookup.find_node(tile_loc.layer_num, tile_loc.x, tile_loc.y, e_rr_type::IPIN, ipin, side);
            VTR_ASSERT(pin_node);

            for (int dir = 0; dir < num_dirs; dir++) {
                const std::vector<RRNodeId>& wires = tapped_wires[iseg][dir];
                const int num_wires = wires.size();
                // If the pin requests more connections than there are wires, it connects to all of them
                const int num_conns = std::min(pin_fc / num_dirs, num_wires);

                // Space the connections of the pin evenly over the wires
                for (int iconn = 0; iconn < num_conns; iconn++) {
                    const int iwire = (first_wire + iconn * num_wires / num_conns) % num_wires;
                    rr_edges_to_create.emplace_back(wires[iwire], pin_node, wire_to_ipin_switch, false);
                }
            }
            first_wire++;
        }
    }
}

static int connect_chan_position(RRGraphBuilder& rr_graph_builder,
                                 const DeviceGrid& grid,
                                 const t_physical_tile_loc& loc,
                                 e_rr_type chan_type,
                                 const t_chan_details& chan_details,
                                 const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                                 int wire_to_ipin_switch,
                                 int num_dirs) {
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();
    const size_t num_segments = Fc_in_masked[0].dim_size(1);
    const std::vector<t_tapped_wires> tapped_wires = find_tapped_wires(node_lookup, loc.layer_num, loc.x, loc.y, chan_type, chan_details, num_segments);

    t_rr_edge_info_set rr_edges_to_create;
    if (chan_type == e_rr_type::CHANX) {
        // The channel runs between the tile at loc and the tile above it
        const t_physical_tile_loc above_loc(loc.x, loc.y + 1, loc.layer_num);
        connect_tile_side(node_lookup, grid, loc, TOP, tapped_wires, Fc_in_masked, wire_to_ipin_switch, num_dirs, rr_edges_to_create);
        connect_tile_side(node_lookup, grid, above_loc, BOTTOM, tapped_wires, Fc_in_masked, wire_to_ipin_switch, num_dirs, rr_edges_to_create);
    } else {
        VTR_ASSERT(chan_type == e_rr_type::CHANY);
        // The channel runs between the tile at loc and the tile to its right
        const t_physical_tile_loc right_loc(loc.x + 1, loc.y, loc.layer_num);
        connect_tile_side(node_lookup, grid, loc, RIGHT, tapped_wires, Fc_in_masked, wire_to_ipin_switch, num_dirs, rr_edges_to_create);
        connect_tile_side(node_lookup, grid, right_loc, LEFT, tapped_wires, Fc_in_masked, wire_to_ipin_switch, num_dirs, rr_edges_to_create);
    }

    rr_graph_builder.alloc_and_load_edges(&rr_edges_to_create);
    return rr_edges_to_create.size();
}

//
// Non-static function definitions
//

std::vector<vtr::Matrix<int>> extract_masked_fc_in(std::vector<vtr::Matrix<int>>& Fc_in,
                                                   const std::vector<t_physical_tile_type>& types,
                                                   const std::vector<t_segment_inf>& segment_inf) {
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
                          const DeviceGrid& grid,
                          const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                          const t_chan_details& chan_details_x,
                          const t_chan_details& chan_details_y,
                          int wire_to_ipin_switch,
                          e_directionality directionality) {
    const std::vector<bool>& inter_cluster_prog_rr = g_vpr_ctx.device().inter_cluster_prog_routing_resources;
    const int num_dirs = get_num_dirs(directionality);

    int num_edges = 0;
    for (int layer = 0; layer < (int)grid.get_num_layers(); layer++) {
        // Skip the dies without inter-cluster programmable routing
        if (!inter_cluster_prog_rr.at(layer)) {
            continue;
        }

        // There are no channels around the outside of the device
        for (int x = 0; x < (int)grid.width() - 1; x++) {
            for (int y = 0; y < (int)grid.height() - 1; y++) {
                if (x > 0) {
                    num_edges += connect_chan_position(rr_graph_builder, grid, {x, y, layer}, e_rr_type::CHANX, chan_details_x,
                                                       Fc_in_masked, wire_to_ipin_switch, num_dirs);
                }
                if (y > 0) {
                    num_edges += connect_chan_position(rr_graph_builder, grid, {x, y, layer}, e_rr_type::CHANY, chan_details_y,
                                                       Fc_in_masked, wire_to_ipin_switch, num_dirs);
                }
            }
        }
    }

    return num_edges;
}


#include "rr_graph_tile_nodes.h"

#include <algorithm>
#include <string_view>

#include "rr_graph_builder.h"
#include "rr_graph_view.h"
#include "rr_graph_type.h"
#include "rr_rc_data.h"
#include "rr_graph_cost.h"
#include "physical_types_util.h"
#include "vpr_utils.h"
#include "globals.h"

void add_classes_rr_graph(RRGraphBuilder& rr_graph_builder,
                          const std::vector<int>& class_num_vec,
                          const t_physical_tile_loc& root_loc,
                          t_physical_tile_type_ptr physical_type) {
    DeviceContext& mutable_device_ctx = g_vpr_ctx.mutable_device();

    for (int class_num : class_num_vec) {
        e_pin_type class_type = get_class_type_from_class_physical_num(physical_type, class_num);
        RRNodeId class_inode = get_class_rr_node_id(rr_graph_builder.node_lookup(), physical_type, root_loc, class_num);
        VTR_ASSERT(class_inode != RRNodeId::INVALID());
        int class_num_pins = get_class_num_pins_from_class_physical_num(physical_type, class_num);
        if (class_type == e_pin_type::DRIVER) {
            rr_graph_builder.set_node_cost_index(class_inode, RRIndexedDataId(SOURCE_COST_INDEX));
            rr_graph_builder.set_node_type(class_inode, e_rr_type::SOURCE);
        } else {
            VTR_ASSERT(class_type == e_pin_type::RECEIVER);

            rr_graph_builder.set_node_cost_index(class_inode, RRIndexedDataId(SINK_COST_INDEX));
            rr_graph_builder.set_node_type(class_inode, e_rr_type::SINK);
        }
        VTR_ASSERT(class_num_pins <= std::numeric_limits<short>::max());
        rr_graph_builder.set_node_capacity(class_inode, (short)class_num_pins);
        VTR_ASSERT(root_loc.x <= std::numeric_limits<short>::max() && root_loc.y <= std::numeric_limits<short>::max());
        rr_graph_builder.set_node_coordinates(class_inode, (short)root_loc.x, (short)root_loc.y, (short)(root_loc.x + physical_type->width - 1), (short)(root_loc.y + physical_type->height - 1));
        VTR_ASSERT(root_loc.layer_num <= std::numeric_limits<short>::max());
        rr_graph_builder.set_node_layer(class_inode, root_loc.layer_num, root_loc.layer_num);
        const NodeRCIndex rc_index = find_create_rr_rc_data(0, 0, mutable_device_ctx.rr_rc_data);
        rr_graph_builder.set_node_rc_index(class_inode, rc_index);
        rr_graph_builder.set_node_class_num(class_inode, class_num);
    }
}

void add_pins_rr_graph(RRGraphBuilder& rr_graph_builder,
                       const std::vector<int>& pin_num_vec,
                       const t_physical_tile_loc& root_loc,
                       t_physical_tile_type_ptr physical_type) {
    auto& mutable_device_ctx = g_vpr_ctx.mutable_device();
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();
    for (int pin_num : pin_num_vec) {
        e_pin_type pin_type = get_pin_type_from_pin_physical_num(physical_type, pin_num);
        VTR_ASSERT(pin_type == e_pin_type::DRIVER || pin_type == e_pin_type::RECEIVER);
        std::vector<int> x_offset_vec;
        std::vector<int> y_offset_vec;
        std::vector<e_side> pin_sides_vec;
        std::tie(x_offset_vec, y_offset_vec, pin_sides_vec) = get_pin_coordinates(physical_type, pin_num, std::vector<e_side>(TOTAL_2D_SIDES.begin(), TOTAL_2D_SIDES.end()));
        VTR_ASSERT(!pin_sides_vec.empty());
        for (int pin_coord = 0; pin_coord < (int)pin_sides_vec.size(); pin_coord++) {
            int x_offset = x_offset_vec[pin_coord];
            int y_offset = y_offset_vec[pin_coord];
            e_side pin_side = pin_sides_vec[pin_coord];
            e_rr_type node_type = (pin_type == e_pin_type::DRIVER) ? e_rr_type::OPIN : e_rr_type::IPIN;
            RRNodeId node_id = node_lookup.find_node(root_loc.layer_num,
                                                     root_loc.x + x_offset,
                                                     root_loc.y + y_offset,
                                                     node_type,
                                                     pin_num,
                                                     pin_side);
            if (node_id != RRNodeId::INVALID()) {
                if (pin_type == e_pin_type::RECEIVER) {
                    rr_graph_builder.set_node_cost_index(node_id, RRIndexedDataId(IPIN_COST_INDEX));
                } else {
                    VTR_ASSERT(pin_type == e_pin_type::DRIVER);
                    rr_graph_builder.set_node_cost_index(node_id, RRIndexedDataId(OPIN_COST_INDEX));
                }

                rr_graph_builder.set_node_type(node_id, node_type);
                rr_graph_builder.set_node_capacity(node_id, 1);
                float R = 0.;
                float C = 0.;
                rr_graph_builder.set_node_rc_index(node_id, find_create_rr_rc_data(R, C, mutable_device_ctx.rr_rc_data));
                rr_graph_builder.set_node_pin_num(node_id, pin_num);
                // Note that we store the grid tile location and side where the pin is located,
                // which greatly simplifies the drawing code
                // For those pins located on multiple sides, we save the rr node index
                // for the pin on all sides at which it exists
                // As such, multiple driver problem can be avoided.
                rr_graph_builder.set_node_coordinates(node_id,
                                                      root_loc.x + x_offset,
                                                      root_loc.y + y_offset,
                                                      root_loc.x + x_offset,
                                                      root_loc.y + y_offset);
                rr_graph_builder.set_node_layer(node_id, root_loc.layer_num, root_loc.layer_num);
                rr_graph_builder.add_node_side(node_id, pin_side);
            }
        }
    }
}

void add_muxes_rr_graph(RRGraphBuilder& rr_graph_builder,
                        const t_chan_width& nodes_per_chan,
                        const DeviceGrid& grid) {
    auto& mutable_device_ctx = g_vpr_ctx.mutable_device();
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();
    const int num_mux_nodes = nodes_per_chan.max / 4;

    for (const t_physical_tile_loc& grid_loc : grid.all_locations()) {
        VTR_ASSERT(grid_loc.x <= std::numeric_limits<short>::max()
                   && grid_loc.y <= std::numeric_limits<short>::max()
                   && grid_loc.layer_num <= std::numeric_limits<short>::max());

        for (int color = 0; color < num_mux_nodes; color++) {
            RRNodeId node_id = node_lookup.find_node(grid_loc.layer_num,
                                                     grid_loc.x,
                                                     grid_loc.y,
                                                     e_rr_type::MUX,
                                                     color,
                                                     TOTAL_2D_SIDES[0]);
            VTR_ASSERT(node_id != RRNodeId::INVALID());

            rr_graph_builder.set_node_type(node_id, e_rr_type::MUX);
            rr_graph_builder.set_node_capacity(node_id, 1);
            rr_graph_builder.set_node_cost_index(node_id, RRIndexedDataId(MUX_COST_INDEX));
            rr_graph_builder.set_node_rc_index(node_id, find_create_rr_rc_data(0, 0, mutable_device_ctx.rr_rc_data));
            rr_graph_builder.set_node_mux_num(node_id, color);
            rr_graph_builder.set_node_coordinates(node_id,
                                                  grid_loc.x,
                                                  grid_loc.y,
                                                  grid_loc.x,
                                                  grid_loc.y);
            rr_graph_builder.set_node_layer(node_id, grid_loc.layer_num, grid_loc.layer_num);
        }
    }
}

/**
 * @brief Returns the RR nodes of the tile-level pins that belong to the port called @p port_name
 *        of the physical tile rooted at @p root_loc.
 *
 * Pins are looked up by the name of the port on the physical tile (every sub-tile and every
 * capacity instance that has such a port), never by position. Only tile-level pins are returned:
 * the intra-cluster pins that flat routing places at the same location belong to pb_type ports,
 * not to tile ports, so they are never visited here. Clock ports and ports whose direction is not
 * @p port_type are skipped. A tile type without such a port yields an empty list.
 */
static std::vector<RRNodeId> find_tile_port_pin_nodes(const RRSpatialLookup& node_lookup,
                                                      t_physical_tile_type_ptr physical_type,
                                                      const t_physical_tile_loc& root_loc,
                                                      std::string_view port_name,
                                                      PORTS port_type) {
    std::vector<RRNodeId> pin_nodes;

    for (const t_sub_tile& sub_tile : physical_type->sub_tiles) {
        const int num_instances = sub_tile.capacity.total();
        if (num_instances <= 0) {
            continue;
        }
        const int pins_per_instance = sub_tile.num_phy_pins / num_instances;

        for (const t_physical_tile_port& port : sub_tile.ports) {
            if (port.type != port_type || port.is_clock || port_name != port.name) {
                continue;
            }

            for (int instance = 0; instance < num_instances; instance++) {
                for (int port_pin = 0; port_pin < port.num_pins; port_pin++) {
                    const int sub_tile_pin = instance * pins_per_instance + port.absolute_first_pin_index + port_pin;
                    const int pin_physical_num = sub_tile.sub_tile_to_tile_pin_indices[sub_tile_pin];
                    VTR_ASSERT(is_pin_on_tile(physical_type, pin_physical_num));

                    RRNodeId pin_node = get_pin_rr_node_id(node_lookup, physical_type, root_loc, pin_physical_num);
                    if (pin_node != RRNodeId::INVALID()) {
                        pin_nodes.push_back(pin_node);
                    }
                }
            }
        }
    }

    return pin_nodes;
}

void connect_opins_muxes_to_ipins(RRGraphBuilder& rr_graph_builder,
                                  const RRGraphView& rr_graph,
                                  const DeviceGrid& grid,
                                  t_rr_edge_info_set& rr_edges_to_create,
                                  const int delayless_switch,
                                  bool switches_remapped) {
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();

    // Names of the tile ports whose pins are fabric queues. Each queue can be bound to any
    // color, so these pins form a full crossbar with the color MUX nodes of the tile.
    // Pins of every other port (clocks, and ports that do not go through a color) get no
    // MUX edges.
    constexpr std::string_view COLOR_OUTPUT_PORT_NAME = "out";
    constexpr std::string_view COLOR_INPUT_PORT_NAME = "in";

    for (const t_physical_tile_loc& root_loc : grid.all_locations()) {
        if (!grid.is_root_location(root_loc)) {
            continue;
        }

        t_physical_tile_type_ptr physical_type = grid.get_physical_type(root_loc);

        std::vector<RRNodeId> opin_nodes = find_tile_port_pin_nodes(node_lookup, physical_type, root_loc, COLOR_OUTPUT_PORT_NAME, OUT_PORT);
        std::vector<RRNodeId> ipin_nodes = find_tile_port_pin_nodes(node_lookup, physical_type, root_loc, COLOR_INPUT_PORT_NAME, IN_PORT);

        // A pin is connected to the color MUXes of the grid location that the pin itself is at
        // (for a 1x1 tile that is the root location).
        auto color_muxes_at_pin = [&](RRNodeId pin_node) {
            return node_lookup.find_grid_nodes_at_all_sides(rr_graph.node_layer_low(pin_node),
                                                            rr_graph.node_xlow(pin_node),
                                                            rr_graph.node_ylow(pin_node),
                                                            e_rr_type::MUX);
        };

        for (RRNodeId opin_node : opin_nodes) {
            VTR_ASSERT(rr_graph.node_type(opin_node) == e_rr_type::OPIN);
            for (RRNodeId mux_node : color_muxes_at_pin(opin_node)) {
                if (mux_node != RRNodeId::INVALID()) {
                    rr_edges_to_create.emplace_back(opin_node, mux_node, delayless_switch, switches_remapped);
                }
            }
        }

        for (RRNodeId ipin_node : ipin_nodes) {
            VTR_ASSERT(rr_graph.node_type(ipin_node) == e_rr_type::IPIN);
            for (RRNodeId mux_node : color_muxes_at_pin(ipin_node)) {
                if (mux_node != RRNodeId::INVALID()) {
                    rr_edges_to_create.emplace_back(mux_node, ipin_node, delayless_switch, switches_remapped);
                }
            }
        }
    }
}

void connect_muxes_to_chans(RRGraphBuilder& rr_graph_builder,
                            const RRGraphView& rr_graph,
                            const DeviceGrid& grid,
                            t_rr_edge_info_set& rr_edges_to_create,
                            const int delayless_switch,
                            bool switches_remapped) {
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();

    auto sort_by_ptc = [&rr_graph](std::vector<RRNodeId>& nodes) {
        std::sort(nodes.begin(), nodes.end(), [](RRNodeId lhs, RRNodeId rhs) {
            return size_t(lhs) < size_t(rhs);
        });
        nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
        std::sort(nodes.begin(), nodes.end(), [&rr_graph](RRNodeId lhs, RRNodeId rhs) {
            const int lhs_ptc = rr_graph.node_ptc_num(lhs);
            const int rhs_ptc = rr_graph.node_ptc_num(rhs);
            if (lhs_ptc != rhs_ptc) {
                return lhs_ptc < rhs_ptc;
            }
            return size_t(lhs) < size_t(rhs);
        });
    };

    auto chan_endpoint_coords = [&rr_graph](RRNodeId chan_node) {
        const e_rr_type chan_type = rr_graph.node_type(chan_node);
        const Direction direction = rr_graph.node_direction(chan_node);
        VTR_ASSERT(chan_type == e_rr_type::CHANX || chan_type == e_rr_type::CHANY);

        int start_x = rr_graph.node_xlow(chan_node);
        int start_y = rr_graph.node_ylow(chan_node);
        int end_x = rr_graph.node_xhigh(chan_node);
        int end_y = rr_graph.node_yhigh(chan_node);

        if (direction == Direction::DEC) {
            std::swap(start_x, end_x);
            std::swap(start_y, end_y);
        }

        return std::pair{vtr::Point<int>(start_x, start_y), vtr::Point<int>(end_x, end_y)};
    };

    for (const t_physical_tile_loc& grid_loc : grid.all_locations()) {
        std::vector<RRNodeId> mux_nodes = node_lookup.find_grid_nodes_at_all_sides(grid_loc.layer_num,
                                                                                  grid_loc.x,
                                                                                  grid_loc.y,
                                                                                  e_rr_type::MUX);
        std::vector<RRNodeId> chan_nodes = node_lookup.find_channel_nodes(grid_loc.layer_num,
                                                                         grid_loc.x,
                                                                         grid_loc.y,
                                                                         e_rr_type::CHANX);
        std::vector<RRNodeId> chany_nodes = node_lookup.find_channel_nodes(grid_loc.layer_num,
                                                                          grid_loc.x,
                                                                          grid_loc.y,
                                                                          e_rr_type::CHANY);
        chan_nodes.insert(chan_nodes.end(), chany_nodes.begin(), chany_nodes.end());

        std::vector<RRNodeId> starting_chan_nodes;
        std::vector<RRNodeId> ending_chan_nodes;
        std::vector<RRNodeId> passing_chan_nodes;
        for (RRNodeId chan_node : chan_nodes) {
            auto [start, end] = chan_endpoint_coords(chan_node);
            if (start.x() == grid_loc.x && start.y() == grid_loc.y) {
                starting_chan_nodes.push_back(chan_node);
            } else if (end.x() == grid_loc.x && end.y() == grid_loc.y) {
                ending_chan_nodes.push_back(chan_node);
            } else {
                passing_chan_nodes.push_back(chan_node);
            }
        }

        sort_by_ptc(mux_nodes);
        sort_by_ptc(starting_chan_nodes);
        sort_by_ptc(ending_chan_nodes);
        sort_by_ptc(passing_chan_nodes);

        for (RRNodeId chan_node : starting_chan_nodes) {
            const int mux_ptc = rr_graph.node_ptc_num(chan_node) / 4;
            RRNodeId mux_node = node_lookup.find_node(grid_loc.layer_num,
                                                      grid_loc.x,
                                                      grid_loc.y,
                                                      e_rr_type::MUX,
                                                      mux_ptc,
                                                      TOTAL_2D_SIDES[0]);
            if (mux_node != RRNodeId::INVALID()) {
                rr_edges_to_create.emplace_back(mux_node, chan_node, delayless_switch, switches_remapped);
            }
        }

        for (RRNodeId chan_node : ending_chan_nodes) {
            const int mux_ptc = rr_graph.node_ptc_num(chan_node) / 4;
            RRNodeId mux_node = node_lookup.find_node(grid_loc.layer_num,
                                                      grid_loc.x,
                                                      grid_loc.y,
                                                      e_rr_type::MUX,
                                                      mux_ptc,
                                                      TOTAL_2D_SIDES[0]);
            if (mux_node != RRNodeId::INVALID()) {
                rr_edges_to_create.emplace_back(chan_node, mux_node, delayless_switch, switches_remapped);
            }
        }
    }
}

void connect_src_sink_to_pins(RRGraphBuilder& rr_graph_builder,
                              const std::vector<int>& class_num_vec,
                              const t_physical_tile_loc& tile_loc,
                              t_rr_edge_info_set& rr_edges_to_create,
                              const int delayless_switch,
                              t_physical_tile_type_ptr physical_type_ptr,
                              bool switches_remapped) {
    for (int class_num : class_num_vec) {
        const std::vector<int>& pin_list = get_pin_list_from_class_physical_num(physical_type_ptr, class_num);
        e_pin_type class_type = get_class_type_from_class_physical_num(physical_type_ptr, class_num);
        RRNodeId class_rr_node_id = get_class_rr_node_id(rr_graph_builder.node_lookup(), physical_type_ptr, tile_loc, class_num);
        VTR_ASSERT(class_rr_node_id != RRNodeId::INVALID());
        for (int pin_num : pin_list) {
            RRNodeId pin_rr_node_id = get_pin_rr_node_id(rr_graph_builder.node_lookup(), physical_type_ptr, tile_loc, pin_num);
            if (pin_rr_node_id == RRNodeId::INVALID()) {
                VTR_LOG_ERROR("In block (%d, %d, %d) pin num: %d doesn't exist to be connected to class %d\n",
                              tile_loc.layer_num,
                              tile_loc.x,
                              tile_loc.y,
                              pin_num,
                              class_num);
                continue;
            }
            e_pin_type pin_type = get_pin_type_from_pin_physical_num(physical_type_ptr, pin_num);
            if (class_type == e_pin_type::DRIVER) {
                VTR_ASSERT(pin_type == e_pin_type::DRIVER);
                rr_edges_to_create.emplace_back(class_rr_node_id, pin_rr_node_id, delayless_switch, switches_remapped);
            } else {
                VTR_ASSERT(class_type == e_pin_type::RECEIVER);
                VTR_ASSERT(pin_type == e_pin_type::RECEIVER);
                rr_edges_to_create.emplace_back(pin_rr_node_id, class_rr_node_id, delayless_switch, switches_remapped);
            }
        }
    }
}

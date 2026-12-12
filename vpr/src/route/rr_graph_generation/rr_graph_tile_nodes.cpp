
#include "rr_graph_tile_nodes.h"

#include <algorithm>
#include <string_view>

#include "rr_graph_builder.h"
#include "rr_graph_view.h"
#include "rr_graph_type.h"
#include "rr_rc_data.h"
#include "rr_graph_cost.h"
#include "rr_graph_mp.h"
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
                        const DeviceGrid& grid,
                        const t_mp_rr_params& mp_params) {
    auto& mutable_device_ctx = g_vpr_ctx.mutable_device();
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();
    const int num_color_muxes = num_color_muxes_per_tile(nodes_per_chan);

    if (mp_params.enabled) {
        VTR_ASSERT(mp_params.link_capacity >= 1 && mp_params.link_capacity <= std::numeric_limits<short>::max());
        VTR_ASSERT(mp_params.endpoint_capacity >= 1 && mp_params.endpoint_capacity <= std::numeric_limits<short>::max());
    }

    // Sets up the point MUX node with ptc number mux_ptc of a grid location
    auto init_mux_node = [&](const t_physical_tile_loc& grid_loc, int mux_ptc, short capacity, e_cost_indices cost_index) {
        RRNodeId node_id = node_lookup.find_node(grid_loc.layer_num,
                                                 grid_loc.x,
                                                 grid_loc.y,
                                                 e_rr_type::MUX,
                                                 mux_ptc,
                                                 TOTAL_2D_SIDES[0]);
        VTR_ASSERT(node_id != RRNodeId::INVALID());

        rr_graph_builder.set_node_type(node_id, e_rr_type::MUX);
        rr_graph_builder.set_node_capacity(node_id, capacity);
        rr_graph_builder.set_node_cost_index(node_id, RRIndexedDataId(cost_index));
        rr_graph_builder.set_node_rc_index(node_id, find_create_rr_rc_data(0, 0, mutable_device_ctx.rr_rc_data));
        rr_graph_builder.set_node_mux_num(node_id, mux_ptc);
        rr_graph_builder.set_node_coordinates(node_id,
                                              grid_loc.x,
                                              grid_loc.y,
                                              grid_loc.x,
                                              grid_loc.y);
        rr_graph_builder.set_node_layer(node_id, grid_loc.layer_num, grid_loc.layer_num);
    };

    for (const t_physical_tile_loc& grid_loc : grid.all_locations()) {
        VTR_ASSERT(grid_loc.x <= std::numeric_limits<short>::max()
                   && grid_loc.y <= std::numeric_limits<short>::max()
                   && grid_loc.layer_num <= std::numeric_limits<short>::max());

        // A color carries one net through a tile
        for (int color = 0; color < num_color_muxes; color++) {
            init_mux_node(grid_loc, color, 1, MUX_COST_INDEX);
        }

        // The packet network carries the messages of many nets: its nodes follow the colors
        // in ptc order and get their own capacities and cost indices.
        if (mp_params.enabled) {
            for (int ikind = 0; ikind < NUM_MP_NODES_PER_TILE; ikind++) {
                const e_mp_node kind = static_cast<e_mp_node>(ikind);
                const int capacity = is_mp_link(kind) ? mp_params.link_capacity : mp_params.endpoint_capacity;
                init_mux_node(grid_loc, num_color_muxes + ikind, (short)capacity, mp_node_cost_index(kind));
            }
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

    // The pins of the tile ports COLOR_OUTPUT_PORT_NAME / COLOR_INPUT_PORT_NAME are the static
    // fabric queues. Each queue can be bound to any color, so these pins form a full crossbar
    // with the color MUX nodes of the tile. Pins of every other port (clocks, the
    // message-passing queues, and ports that do not go through a color) get no color MUX edges.

    for (const t_physical_tile_loc& root_loc : grid.all_locations()) {
        if (!grid.is_root_location(root_loc)) {
            continue;
        }

        t_physical_tile_type_ptr physical_type = grid.get_physical_type(root_loc);

        std::vector<RRNodeId> opin_nodes = find_tile_port_pin_nodes(node_lookup, physical_type, root_loc, COLOR_OUTPUT_PORT_NAME, OUT_PORT);
        std::vector<RRNodeId> ipin_nodes = find_tile_port_pin_nodes(node_lookup, physical_type, root_loc, COLOR_INPUT_PORT_NAME, IN_PORT);

        // A pin is connected to the color MUXes of the grid location that the pin itself is at
        // (for a 1x1 tile that is the root location). The message-passing nodes of the location
        // are MUX nodes too, but a static queue never reaches them.
        auto color_muxes_at_pin = [&](RRNodeId pin_node) {
            std::vector<RRNodeId> mux_nodes = node_lookup.find_grid_nodes_at_all_sides(rr_graph.node_layer_low(pin_node),
                                                                                      rr_graph.node_xlow(pin_node),
                                                                                      rr_graph.node_ylow(pin_node),
                                                                                      e_rr_type::MUX);
            std::erase_if(mux_nodes, [&](RRNodeId mux_node) {
                return mux_node == RRNodeId::INVALID() || !is_color_mux_rr_node(rr_graph, mux_node);
            });
            return mux_nodes;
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

void connect_mp_nodes(RRGraphBuilder& rr_graph_builder,
                      const RRGraphView& rr_graph,
                      const DeviceGrid& grid,
                      const t_chan_width& nodes_per_chan,
                      t_rr_edge_info_set& rr_edges_to_create,
                      const int delayless_switch,
                      bool switches_remapped) {
    const RRSpatialLookup& node_lookup = rr_graph_builder.node_lookup();
    const int num_color_muxes = num_color_muxes_per_tile(nodes_per_chan);

    // The message-passing node of the given kind at a grid location, or INVALID if the location
    // is outside the grid.
    auto mp_node_at = [&](int layer, int x, int y, e_mp_node kind) {
        if (x < 0 || x >= (int)grid.width() || y < 0 || y >= (int)grid.height()) {
            return RRNodeId::INVALID();
        }
        RRNodeId node = node_lookup.find_node(layer, x, y, e_rr_type::MUX,
                                              num_color_muxes + static_cast<int>(kind),
                                              TOTAL_2D_SIDES[0]);
        VTR_ASSERT(node != RRNodeId::INVALID());
        VTR_ASSERT(mp_rr_node_kind(rr_graph, node, num_color_muxes) == kind);
        return node;
    };

    auto add_edge = [&](RRNodeId from_node, RRNodeId to_node) {
        if (from_node != RRNodeId::INVALID() && to_node != RRNodeId::INVALID()) {
            rr_edges_to_create.emplace_back(from_node, to_node, delayless_switch, switches_remapped);
        }
    };

    for (const t_physical_tile_loc& loc : grid.all_locations()) {
        const int layer = loc.layer_num;
        const int x = loc.x;
        const int y = loc.y;

        // A message that enters the network here may leave the tile in any direction
        RRNodeId inj_node = mp_node_at(layer, x, y, e_mp_node::INJ);
        for (e_mp_node link : {e_mp_node::L_XINC, e_mp_node::L_XDEC, e_mp_node::L_YINC, e_mp_node::L_YDEC}) {
            add_edge(inj_node, mp_node_at(layer, x, y, link));
        }

        // A message travelling along X arrives in the next tile of its row. There it goes on
        // along X, turns into the column (in either direction) or is delivered.
        for (e_mp_node link : {e_mp_node::L_XINC, e_mp_node::L_XDEC}) {
            const int next_x = (link == e_mp_node::L_XINC) ? x + 1 : x - 1;
            RRNodeId link_node = mp_node_at(layer, x, y, link);
            for (e_mp_node next : {link, e_mp_node::L_YINC, e_mp_node::L_YDEC, e_mp_node::EJ}) {
                add_edge(link_node, mp_node_at(layer, next_x, y, next));
            }
        }

        // A message travelling along Y arrives in the next tile of its column. Messages are
        // routed along X first, so there it can only go on along Y or be delivered.
        for (e_mp_node link : {e_mp_node::L_YINC, e_mp_node::L_YDEC}) {
            const int next_y = (link == e_mp_node::L_YINC) ? y + 1 : y - 1;
            RRNodeId link_node = mp_node_at(layer, x, y, link);
            for (e_mp_node next : {link, e_mp_node::EJ}) {
                add_edge(link_node, mp_node_at(layer, x, next_y, next));
            }
        }

        // The pins of the message-passing queues. Each pin is connected to the INJ / EJ node of
        // the grid location that the pin itself is at (for a 1x1 tile that is the root location).
        if (!grid.is_root_location(loc)) {
            continue;
        }
        t_physical_tile_type_ptr physical_type = grid.get_physical_type(loc);

        for (RRNodeId opin_node : find_tile_port_pin_nodes(node_lookup, physical_type, loc, MP_OUTPUT_PORT_NAME, OUT_PORT)) {
            VTR_ASSERT(rr_graph.node_type(opin_node) == e_rr_type::OPIN);
            add_edge(opin_node, mp_node_at(rr_graph.node_layer_low(opin_node),
                                           rr_graph.node_xlow(opin_node),
                                           rr_graph.node_ylow(opin_node),
                                           e_mp_node::INJ));
        }

        for (RRNodeId ipin_node : find_tile_port_pin_nodes(node_lookup, physical_type, loc, MP_INPUT_PORT_NAME, IN_PORT)) {
            VTR_ASSERT(rr_graph.node_type(ipin_node) == e_rr_type::IPIN);
            add_edge(mp_node_at(rr_graph.node_layer_low(ipin_node),
                                rr_graph.node_xlow(ipin_node),
                                rr_graph.node_ylow(ipin_node),
                                e_mp_node::EJ),
                     ipin_node);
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

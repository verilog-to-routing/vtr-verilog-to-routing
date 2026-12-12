#pragma once

/**
 * @file
 * @brief Message-passing ("MP") nodes of the RR graph.
 *
 * Besides the static colors, the fabric has a packet network: a processing element can send a
 * message to any other one. A message is routed dimension ordered (along X first, then along Y),
 * every message is paid for separately, and the network is never full for the purposes of
 * routing. A net sink can therefore be reached either through a static color (color MUXes and
 * wires) or by a message.
 *
 * The packet network is modelled by six extra MUX-type RR nodes per grid tile. Their ptc numbers
 * follow the ptc numbers of the color MUXes of the tile: with C colors, the node of kind k has
 * ptc number C + k (see e_mp_node). Their edges are
 *
 *   mp_out OPIN -> INJ(t)          a message of the tile's message output queue enters the network
 *   INJ(t)      -> the four links leaving t
 *   L_X*(t)     -> L_X*(t'), L_YINC(t'), L_YDEC(t'), EJ(t')    where t' is the next tile along X
 *   L_Y*(t)     -> L_Y*(t'), EJ(t')                            where t' is the next tile along Y
 *   EJ(t)       -> mp_in IPIN      the message is delivered to the tile's message input queue
 *
 * There is no edge from a Y link to an X link and none between these nodes and the color MUXes or
 * the wires. Hence the only path between two tiles is the dimension ordered one, it holds as many
 * link nodes as the Manhattan distance between the tiles, and the nodes reachable from one tile
 * form a tree.
 *
 * MP nodes are told apart from color MUXes by their cost index (MP_LINK_COST_INDEX for the four
 * links, MP_ENDPOINT_COST_INDEX for INJ and EJ).
 */

#include <string_view>

#include "physical_types.h"
#include "rr_graph_cost.h"
#include "rr_graph_type.h"
#include "rr_graph_view.h"

/**
 * @brief The message-passing nodes of a grid tile, in the order of their ptc numbers.
 */
enum class e_mp_node : int {
    INJ = 0, ///< A message entering the network at this tile
    L_XINC,  ///< The link leaving this tile toward x+1
    L_XDEC,  ///< The link leaving this tile toward x-1
    L_YINC,  ///< The link leaving this tile toward y+1
    L_YDEC,  ///< The link leaving this tile toward y-1
    EJ,      ///< A message leaving the network at this tile
    NUM,     ///< Number of message-passing nodes per grid tile
    NONE     ///< Not a message-passing node
};

constexpr int NUM_MP_NODES_PER_TILE = static_cast<int>(e_mp_node::NUM);

/// Names of the tile ports whose pins stand for the message-passing output / input queue.
/// Every pin carries one net; all of them are connected to the INJ / EJ node of the tile.
constexpr std::string_view MP_OUTPUT_PORT_NAME = "mp_out";
constexpr std::string_view MP_INPUT_PORT_NAME = "mp_in";

/// Names of the tile ports whose pins are the static (color) output / input queues.
constexpr std::string_view COLOR_OUTPUT_PORT_NAME = "out";
constexpr std::string_view COLOR_INPUT_PORT_NAME = "in";

/**
 * @brief Parameters of the message-passing nodes of the RR graph.
 */
struct t_mp_rr_params {
    /// Whether the RR graph has message-passing nodes at all.
    bool enabled = false;
    /// Base cost of a link node, i.e. the cost of moving a message by one tile.
    float hop_cost = 4.f;
    /// Fixed cost of sending one message. Half of it is the base cost of INJ, half that of EJ.
    float message_cost = 40.f;
    /// Number of nets that may use one link node.
    int link_capacity = 32767;
    /// Number of nets that may use one INJ or EJ node.
    int endpoint_capacity = 32767;
};

/// @brief Returns true if a tile of the given type has a non-clock port called @p port_name
///        with direction @p port_type.
inline bool tile_has_port(t_physical_tile_type_ptr physical_type, std::string_view port_name, PORTS port_type) {
    for (const t_sub_tile& sub_tile : physical_type->sub_tiles) {
        for (const t_physical_tile_port& port : sub_tile.ports) {
            if (port.type == port_type && !port.is_clock && port_name == port.name) {
                return true;
            }
        }
    }
    return false;
}

/// @brief Returns true if a tile of the given type has a message output queue (it can send messages).
inline bool tile_has_mp_output_queue(t_physical_tile_type_ptr physical_type) {
    return tile_has_port(physical_type, MP_OUTPUT_PORT_NAME, OUT_PORT);
}

/// @brief Returns true if a tile of the given type has a message input queue (it can receive messages).
inline bool tile_has_mp_input_queue(t_physical_tile_type_ptr physical_type) {
    return tile_has_port(physical_type, MP_INPUT_PORT_NAME, IN_PORT);
}

/// @brief Number of static colors, i.e. of color MUX nodes per grid tile.
inline int num_color_muxes_per_tile(const t_chan_width& chan_width) {
    return chan_width.max / 4;
}

/// @brief Returns true if @p inode is one of the message-passing nodes of a tile.
inline bool is_mp_rr_node(const RRGraphView& rr_graph, RRNodeId inode) {
    if (rr_graph.node_type(inode) != e_rr_type::MUX) {
        return false;
    }
    const size_t cost_index = size_t(rr_graph.node_cost_index(inode));
    return cost_index == MP_LINK_COST_INDEX || cost_index == MP_ENDPOINT_COST_INDEX;
}

/// @brief Returns true if @p inode is the MUX node of a static color.
inline bool is_color_mux_rr_node(const RRGraphView& rr_graph, RRNodeId inode) {
    return rr_graph.node_type(inode) == e_rr_type::MUX && !is_mp_rr_node(rr_graph, inode);
}

/**
 * @brief Returns which message-passing node of its tile @p inode is, or e_mp_node::NONE.
 * @param num_color_muxes Number of color MUX nodes per tile of this RR graph
 *                        (see num_color_muxes_per_tile()).
 */
inline e_mp_node mp_rr_node_kind(const RRGraphView& rr_graph, RRNodeId inode, int num_color_muxes) {
    if (!is_mp_rr_node(rr_graph, inode)) {
        return e_mp_node::NONE;
    }
    const int kind = rr_graph.node_ptc_num(inode) - num_color_muxes;
    if (kind < 0 || kind >= NUM_MP_NODES_PER_TILE) {
        return e_mp_node::NONE;
    }
    return static_cast<e_mp_node>(kind);
}

/// @brief Returns true for the four link nodes.
inline bool is_mp_link(e_mp_node kind) {
    return kind == e_mp_node::L_XINC || kind == e_mp_node::L_XDEC
           || kind == e_mp_node::L_YINC || kind == e_mp_node::L_YDEC;
}

/// @brief Cost index of a message-passing node kind.
inline e_cost_indices mp_node_cost_index(e_mp_node kind) {
    return is_mp_link(kind) ? MP_LINK_COST_INDEX : MP_ENDPOINT_COST_INDEX;
}

/**
 * @brief Returns true if @p inode is an OPIN that injects messages, i.e. a tile-level pin of the
 *        message-passing output queue (an OPIN with an edge to an INJ node).
 */
inline bool is_mp_driver_opin(const RRGraphView& rr_graph, RRNodeId inode) {
    if (rr_graph.node_type(inode) != e_rr_type::OPIN) {
        return false;
    }
    for (t_edge_size iedge = 0; iedge < rr_graph.num_edges(inode); ++iedge) {
        if (is_mp_rr_node(rr_graph, rr_graph.edge_sink_node(inode, iedge))) {
            return true;
        }
    }
    return false;
}

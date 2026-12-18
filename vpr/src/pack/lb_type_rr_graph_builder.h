#pragma once
/**
 * @file
 * @brief Builds the routing resource graph of a logical block type from its pb graph.
 */

#include <span>
#include <utility>
#include <vector>

#include "lb_type_rr_graph.h"

class DirectConnectionLegality;
class t_pb_graph_node;
struct t_logical_block_type;

/// @brief The top level input and clock pins through which a net from outside can
///        enter a block of one type. Every list of pins is in pb graph order.
struct t_lb_ext_entry_pins {
    /// @brief Every top level input and clock pin.
    std::vector<LbRRNodeId> all_pins;

    /// @brief The pins a net that arrives over general routing can enter through.
    ///        These are the global pins and the pins with Fc_in > 0.
    std::vector<LbRRNodeId> general_routing_pins;

    /// @brief Each model port that can leave its block through the source pin of
    ///        a <direct>, with the pins its nets can enter through.
    std::vector<std::pair<const t_model_ports*, std::vector<LbRRNodeId>>> direct_driver_pins;
};

/**
 * @brief Builds the LbTypeRRGraph of one logical block type from its pb graph.
 *
 * Nodes are built one at a time. begin_node_() opens a node, begin_mode_()
 * opens each of its mode ranges in ascending order, add_edge_() appends to the
 * open mode and end_node_() closes the node. Sinks of primitive pins are
 * appended between nodes as they are found.
 */
class LbTypeRRGraphBuilder {
  public:
    /// @brief Builds and returns the graph of lb_type.
    static LbTypeRRGraph build(const t_logical_block_type& lb_type, const t_lb_ext_entry_pins& ext_entry_pins);

  private:
    LbTypeRRGraphBuilder() = default;

    /// @brief Builds the external nodes and every pb graph pin of lb_type into graph_.
    void build_graph_(const t_logical_block_type& lb_type, const t_lb_ext_entry_pins& ext_entry_pins);

    /// @brief Sets the data of node and opens its edge ranges. The caller then
    ///        calls begin_mode_() num_modes times and end_node_() once.
    void begin_node_(LbRRNodeId node, e_lb_rr_type type, int capacity, int num_modes, const t_pb_graph_pin* pin);

    /// @brief Starts the edge range of the next mode of the open node.
    void begin_mode_();

    /// @brief Appends an edge from the open node to to_node in the open mode.
    void add_edge_(LbRRNodeId to_node, float cost);

    /// @brief Closes the edge ranges of the open node.
    void end_node_();

    /// @brief Appends a sink node with no edges and returns its id.
    LbRRNodeId add_sink_(int capacity);

    /// @brief Appends an edge of the given cost from the open node to each of to_nodes.
    void add_edges_(const std::vector<LbRRNodeId>& to_nodes, float cost);

    /// @brief Builds the node of a pb graph pin with one edge per output edge of the pin, grouped by mode.
    void build_pb_pin_node_(const t_pb_graph_pin& pb_pin, e_lb_rr_type type, int num_modes);

    /// @brief Builds the nodes of the input or clock pins of a primitive and their sinks.
    void build_primitive_sink_pins_(const std::vector<std::span<t_pb_graph_pin>>& port_pins);

    /// @brief Builds the nodes and edges of every pin in the pb graph subtree rooted at pb_graph_node.
    void build_nodes_and_edges_in_subtree_(const t_pb_graph_node* pb_graph_node);

    /// @brief Fills the fan-in nodes and the lowest edge cost of graph_ from its out edges.
    void build_fanin_();

    /// @brief The graph being built.
    LbTypeRRGraph graph_;

    /// @brief Node whose edge ranges are open, or invalid between nodes.
    LbRRNodeId open_node_;

    /// @brief Number of mode ranges opened so far for open_node_.
    int num_open_modes_ = 0;
};

/// @brief Builds the graph of every logical block type, indexed by type index.
std::vector<LbTypeRRGraph> alloc_and_load_all_lb_type_rr_graph(const DirectConnectionLegality& direct_legality);

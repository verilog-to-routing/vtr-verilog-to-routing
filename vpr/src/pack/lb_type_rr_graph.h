#pragma once
/**
 * @file
 * @brief Routing resource graph of the interconnect within one logical block type.
 *
 * Terms:
 *  - node: one per pb graph pin, plus the external nodes and the sinks of
 *    primitive pins.
 *  - edge: connects two nodes in a specific mode.
 *  - mode: a mode of the pb type. An edge can be used only while that pb type
 *    is in the edge's mode.
 *  - capacity: the number of nets that can use a node at once.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "atom_netlist_fwd.h"
#include "vtr_assert.h"
#include "vtr_strong_id.h"
#include "vtr_vector.h"

class t_pb_graph_pin;
struct t_model_ports;

/// @brief Index of a node in an LbTypeRRGraph.
typedef vtr::StrongId<struct lb_rr_node_id_tag, int> LbRRNodeId;

/// @brief Types of intra-logic block routing resource nodes.
enum class e_lb_rr_type : uint8_t {
    /// @brief A node where a net can start: a primitive output pin or an external source.
    SOURCE = 0,
    /// @brief A node where a net ends: the sink of a primitive pin or the external sink.
    SINK,
    /// @brief A node a net passes through on the way from a source to a sink.
    INTERMEDIATE,
    NUM_TYPES
};

/// @brief Names of each e_lb_rr_type, plus "INVALID" for NUM_TYPES.
inline constexpr std::array<const char*, (size_t)e_lb_rr_type::NUM_TYPES + 1> lb_rr_type_str{
    "SOURCE",
    "SINK",
    "INTERMEDIATE",
    "INVALID",
};

/**
 * @brief Routing resource graph of the interconnect within one logical block type.
 *
 * Nodes are laid out as follows:
 *  - [0, total_pb_pins): the pb graph pin whose pin_count_in_cluster is the
 *    node index. Capacity 1.
 *  - [total_pb_pins, ext_sink_node()): the external sources. A net driven from
 *    outside the block starts at the one ext_source_node() returns. Each drives
 *    the top level input and clock pins its nets can enter through. Its
 *    capacity is the number of those pins.
 *  - ext_sink_node(): the external sink. It is driven by the external
 *    interconnect. Its capacity is the number of top level output pins.
 *  - ext_interconnect_node(), which is ext_sink_node() + 1: the external
 *    interconnect. It is driven by every top level output pin and feeds them
 *    to the external sink or back into the block through the pins general
 *    routing reaches. Its capacity is the number of top level output pins.
 *  - [ext_interconnect_node() + 1, num_nodes()): sinks driven by primitive
 *    input and clock pins. The pins of an equivalent port share one sink whose
 *    capacity is the port size. Every other pin has its own sink with capacity 1.
 *
 * Edges between these node groups. The "..." stands for the pins of the pb types
 * between the top level and the primitives:
 * @verbatim
 *   ext sources ---> top level in/clk pins ---> ... ---> primitive in/clk pins ---> pin sinks
 *                        ^
 *                        | only the pins general routing reaches
 *   ext sink <--- ext interconnect <--- top level out pins <--- ... <--- primitive out pins
 * @endverbatim
 *
 * Every node has at least one mode. The out edges of a node are stored
 * contiguously, grouped by mode in ascending order, and within one mode in the
 * order of the pb graph pin's output edges. The fan-in nodes of every node,
 * taken over all modes, are stored as well.
 *
 * The graph is built by LbTypeRRGraphBuilder and read only after that.
 */
class LbTypeRRGraph {
    friend class LbTypeRRGraphBuilder;

  public:
    /// @brief Per node data read by the router search.
    struct t_node {
        /// @brief Index into mode_edge_start_ of the first mode of this node.
        uint32_t mode_start;

        /// @brief Number of nets that can use this node at the same time.
        uint16_t capacity;

        /// @brief Number of modes this node has edge ranges for.
        uint16_t num_modes;
    };
    static_assert(sizeof(t_node) == 8, "t_node is read in the router search and must stay small");

    /// @brief An out edge of a node.
    struct t_edge {
        /// @brief Node this edge drives.
        LbRRNodeId node_index;

        /// @brief Cost of using this edge.
        float cost;
    };
    static_assert(sizeof(t_edge) == 8, "t_edge is read in the router search and must stay small");

    typedef vtr::vector<LbRRNodeId, t_node>::key_range node_range;

    /// @brief Builds an empty graph with no nodes.
    LbTypeRRGraph() = default;

    size_t num_nodes() const { return nodes_.size(); }

    /// @brief All node ids in increasing order.
    node_range nodes() const { return nodes_.keys(); }

    uint16_t capacity(LbRRNodeId node) const { return nodes_[node].capacity; }

    uint16_t num_modes(LbRRNodeId node) const { return nodes_[node].num_modes; }

    /// @brief Out edges of node when it is in the given mode.
    std::span<const t_edge> edges(LbRRNodeId node, int mode) const {
        VTR_ASSERT_SAFE(mode >= 0 && mode < nodes_[node].num_modes);
        uint32_t first = mode_edge_start_[nodes_[node].mode_start + mode];
        uint32_t last = mode_edge_start_[nodes_[node].mode_start + mode + 1];
        return std::span<const t_edge>(edges_.data() + first, last - first);
    }

    size_t num_fanout(LbRRNodeId node, int mode) const { return edges(node, mode).size(); }

    /// @brief The nodes with an edge into node, in any mode.
    std::span<const LbRRNodeId> fanin_nodes(LbRRNodeId node) const {
        uint32_t first = fanin_start_[size_t(node)];
        uint32_t last = fanin_start_[size_t(node) + 1];
        return std::span<const LbRRNodeId>(fanin_nodes_.data() + first, last - first);
    }

    /// @brief Lowest cost of any edge in the graph, or 0 if there are no edges.
    float min_edge_cost() const { return min_edge_cost_; }

    e_lb_rr_type type(LbRRNodeId node) const { return types_[node]; }

    /// @brief The pb graph pin of node, or nullptr for the external nodes and sinks.
    const t_pb_graph_pin* pb_graph_pin(LbRRNodeId node) const { return pb_graph_pins_[node]; }

    /// @brief The lowest mode in which src has an edge to dst, or -1 if there is none.
    int edge_mode(LbRRNodeId src, LbRRNodeId dst) const;

    /// @brief The external source a net starts at when its driver is outside the block. It drives
    ///        the top level pins the net's driver can reach over general routing or a <direct>.
    LbRRNodeId ext_source_node(const AtomNetlist& atom_netlist, AtomNetId net_id) const;

    /// @brief Returns true if node is one of the external sources.
    bool is_ext_source(LbRRNodeId node) const {
        return size_t(node) >= size_t(any_pin_ext_source_node_) && size_t(node) < size_t(ext_sink_node_);
    }

    LbRRNodeId ext_sink_node() const { return ext_sink_node_; }

    LbRRNodeId ext_interconnect_node() const { return ext_interconnect_node_; }

  private:
    // ========================================================================
    //      Hot data. Read for every node expanded in the cluster router.
    // ========================================================================

    /// @brief Per node data.
    vtr::vector<LbRRNodeId, t_node> nodes_;

    /// @brief Index into edges_ of the first edge of each (node, mode), plus
    ///        one entry per node that ends the range of its last mode.
    std::vector<uint32_t> mode_edge_start_;

    /// @brief All edges, grouped by node and then by mode.
    std::vector<t_edge> edges_;

    // ========================================================================
    //      Cold data. Read by router setup and diagnostics
    // ========================================================================

    /// @brief Type of each node.
    vtr::vector<LbRRNodeId, e_lb_rr_type> types_;

    /// @brief The pb graph pin of each node, or nullptr if it has none.
    vtr::vector<LbRRNodeId, const t_pb_graph_pin*> pb_graph_pins_;

    /// @brief For each node, the index in fanin_nodes_ of its first fan-in node.
    ///        One extra entry at the end holds the total number of edges.
    std::vector<uint32_t> fanin_start_;

    /// @brief The source node of every edge, grouped by the node the edge drives.
    std::vector<LbRRNodeId> fanin_nodes_;

    /// @brief Lowest cost of any edge in the graph, or 0 if there are no edges.
    float min_edge_cost_ = 0;

    /// @brief External source of the nets that can enter through any top level
    ///        input or clock pin. It has an edge to every top level input and
    ///        clock pin. It is the first external source.
    LbRRNodeId any_pin_ext_source_node_;

    /// @brief External source of the nets that arrive over general routing.
    LbRRNodeId general_routing_ext_source_node_;

    /// @brief External source of the nets of each model port that can reach the
    ///        source pin of a <direct>.
    std::unordered_map<const t_model_ports*, LbRRNodeId> direct_driver_ext_source_nodes_;

    /// @brief Node driven by every top level output pin.
    LbRRNodeId ext_sink_node_;

    /// @brief Node that models the interconnect outside the block. It is driven
    ///        by every top level output pin and drives the external sink and
    ///        the top level input and clock pins general routing reaches.
    LbRRNodeId ext_interconnect_node_;
};

/// @brief Writes every graph to filename.
void echo_lb_type_rr_graphs(char* filename, const std::vector<LbTypeRRGraph>& lb_type_rr_graphs);

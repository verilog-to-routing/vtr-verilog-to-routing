/**
 * @file
 * @brief Builds the routing resource graph that represents the interconnect within a logic block type.
 *
 * Each pb_graph_pin is a node in this graph and is indexed by the pin_count_in_cluster of the pb_graph pin.
 * External nets that drive into the logic block come from the external sources, which follow the pins.
 * External nets that the logic block drives end at one sink that follows the external sources.
 * Each primitive input pin drives a sink. Since the input pin has its own node, the sink it drives
 * needs a different index, so sinks are appended after the external nodes.
 * Each primitive output pin is a source.
 *
 * Common acronyms:
 * - rr: routing resource
 * - lb: logic block
 * - pb: physical block (the top level physical block is the logic block, a leaf physical block is a primitive)
 */

#include <algorithm>
#include <limits>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "vtr_assert.h"
#include "direct_connection_legality.h"
#include "physical_types.h"
#include "physical_types_util.h"
#include "globals.h"
#include "echo_files.h"
#include "lb_type_rr_graph_builder.h"

/// @brief Cost of every edge except the external feedback edges.
static constexpr float DEFAULT_EDGE_COST = 1.f;

/// @brief Cost of an edge from the external interconnect node back to a top
///        level input or clock pin. It is high so that the router uses
///        feedback through the external interconnect only when nothing else routes.
static constexpr float EXT_FEEDBACK_EDGE_COST = 1000.f;

/// @brief Cost of an edge that joins two pb graph pins.
static float get_cost_of_pb_edge(const t_pb_graph_edge* /*edge*/) {
    return DEFAULT_EDGE_COST;
}

/// @brief Returns two flags per top level pin of lb_type, indexed by node id. The first is true for a pin
///        with a non-zero Fc and the second for a global pin, in any tile the type can be placed in.
///        Fc decides which pins general routing reaches. A pin with Fc = 0 is assumed to be reachable
///        only through a <direct> or a global network.
static std::pair<vtr::vector<LbRRNodeId, bool>, vtr::vector<LbRRNodeId, bool>>
find_wired_and_global_top_level_pins(const t_logical_block_type& lb_type) {
    int num_top_level_pins = lb_type.pb_type->num_pins;
    vtr::vector<LbRRNodeId, bool> has_wires(num_top_level_pins, false);
    vtr::vector<LbRRNodeId, bool> is_global(num_top_level_pins, false);

    for (t_physical_tile_type_ptr tile : lb_type.equivalent_tiles) {
        // Find the tile pins with a non-zero Fc to any segment type.
        std::vector<bool> tile_pin_has_wires(tile->num_pins, false);
        for (const t_fc_specification& fc_spec : tile->fc_specs) {
            if (fc_spec.fc_value <= 0) {
                continue;
            }
            for (int pin : fc_spec.pins) {
                tile_pin_has_wires[pin] = true;
            }
        }

        for (LbRRNodeId pin : has_wires.keys()) {
            int physical_pin = get_physical_pin(tile, &lb_type, size_t(pin));
            has_wires[pin] = has_wires[pin] || tile_pin_has_wires[physical_pin];
            is_global[pin] = is_global[pin] || tile->is_pin_global[physical_pin];
        }
    }

    return {has_wires, is_global};
}

/// @brief Returns the model ports of the primitive output pins from which a net can get to
///        one of the targets inside the block.
static std::vector<const t_model_ports*> find_model_ports_that_reach(const t_logical_block_type& lb_type,
                                                                     const std::vector<const t_pb_graph_pin*>& targets) {
    // Walk the pb graph edges backwards from the targets.
    std::vector<bool> reaches_target(lb_type.pb_graph_head->total_pb_pins, false);
    std::vector<const t_pb_graph_pin*> to_visit = targets;
    while (!to_visit.empty()) {
        const t_pb_graph_pin* pin = to_visit.back();
        to_visit.pop_back();
        if (reaches_target[pin->pin_count_in_cluster]) {
            continue;
        }
        reaches_target[pin->pin_count_in_cluster] = true;

        for (int iedge = 0; iedge < pin->num_input_edges; iedge++) {
            to_visit.push_back(pin->input_edges[iedge]->input_pin());
        }
    }

    std::vector<const t_model_ports*> model_ports;
    for (const t_pb_graph_pin* pin : lb_type.pb_graph_pins()) {
        if (reaches_target[pin->pin_count_in_cluster] && pin->is_primitive_pin() && pin->port->type == OUT_PORT) {
            VTR_ASSERT(pin->port->model_port != nullptr);
            model_ports.push_back(pin->port->model_port);
        }
    }
    return model_ports;
}

/// @brief Finds the top level pins through which a net from outside can enter the blocks of each type.
///        Drivers are told apart by their model port. A model port is taken to reach every top level
///        output pin that any primitive pin implementing it can reach, in any block type.
///        This is exact only if a model port has one way out of its block. Otherwise a net may enter
///        through a pin that the output pin used in the driver's cluster cannot reach. Such a packing fails.
static std::vector<t_lb_ext_entry_pins> find_ext_entry_pins(const std::vector<t_logical_block_type>& logical_block_types,
                                                            const DirectConnectionLegality& direct_legality) {
    size_t num_types = logical_block_types.size();
    std::vector<t_lb_ext_entry_pins> ext_entry_pins(num_types);

    // Whether each top level pin is global and whether general routing reaches it.
    // [0..num_types-1][0..num_top_level_pins-1]
    std::vector<vtr::vector<LbRRNodeId, bool>> is_global_pin(num_types);
    std::vector<vtr::vector<LbRRNodeId, bool>> is_general_routing_pin(num_types);

    // Model ports that can leave a block through a top level output pin with Fc_out > 0.
    std::unordered_set<const t_model_ports*> general_routing_drivers;

    // Model ports that can leave a block through the source pin of a <direct>, in the order found,
    // and the (type index, top level input pin) pairs each of them reaches over a <direct>.
    std::vector<const t_model_ports*> direct_drivers;
    std::unordered_map<const t_model_ports*, std::set<std::pair<int, int>>> direct_sinks_of_driver;

    for (const t_logical_block_type& lb_type : logical_block_types) {
        const t_pb_graph_node* pb_graph_head = lb_type.pb_graph_head;

        // The empty type has no pb graph.
        if (pb_graph_head == nullptr) {
            continue;
        }

        // Collect the top level input pins and then the top level clock pins.
        std::vector<LbRRNodeId>& all_pins = ext_entry_pins[lb_type.index].all_pins;
        for (const std::vector<std::span<t_pb_graph_pin>>* ports : {&pb_graph_head->pins_by_input_port, &pb_graph_head->pins_by_clock_port}) {
            for (std::span<t_pb_graph_pin> port : *ports) {
                for (const t_pb_graph_pin& pin : port) {
                    all_pins.push_back(LbRRNodeId(pin.pin_count_in_cluster));
                }
            }
        }

        auto [has_wires, is_global] = find_wired_and_global_top_level_pins(lb_type);
        is_global_pin[lb_type.index] = is_global;
        is_general_routing_pin[lb_type.index] = is_global;
        for (LbRRNodeId pin : all_pins) {
            if (has_wires[pin]) {
                is_general_routing_pin[lb_type.index][pin] = true;
            }
            if (is_general_routing_pin[lb_type.index][pin]) {
                ext_entry_pins[lb_type.index].general_routing_pins.push_back(pin);
            }
        }

        // Split the top level output pins into those with wires and those that are the source of a <direct>.
        std::vector<const t_pb_graph_pin*> wired_outputs;
        std::vector<const t_pb_graph_pin*> direct_outputs;
        for (std::span<t_pb_graph_pin> port : pb_graph_head->pins_by_output_port) {
            for (const t_pb_graph_pin& pin : port) {
                if (has_wires[LbRRNodeId(pin.pin_count_in_cluster)]) {
                    wired_outputs.push_back(&pin);
                }
                if (!direct_legality.direct_sinks(&lb_type, pin.pin_count_in_cluster).empty()) {
                    direct_outputs.push_back(&pin);
                }
            }
        }

        // Record the model ports with a path to an output pin that has wires.
        for (const t_model_ports* model_port : find_model_ports_that_reach(lb_type, wired_outputs)) {
            general_routing_drivers.insert(model_port);
        }

        // Record the <direct> sinks of the model ports with a path to the source pin of a <direct>.
        for (const t_pb_graph_pin* direct_output : direct_outputs) {
            const std::set<std::pair<int, int>>& direct_sinks = direct_legality.direct_sinks(&lb_type, direct_output->pin_count_in_cluster);
            for (const t_model_ports* model_port : find_model_ports_that_reach(lb_type, {direct_output})) {
                auto [sinks_it, is_new_driver] = direct_sinks_of_driver.try_emplace(model_port);
                if (is_new_driver) {
                    direct_drivers.push_back(model_port);
                }
                sinks_it->second.insert(direct_sinks.begin(), direct_sinks.end());
            }
        }
    }

    // The nets of a model port that can use a <direct> may enter through the sinks of that <direct>,
    // on top of the pins general routing reaches if the model port can use general routing too.
    for (const t_model_ports* model_port : direct_drivers) {
        std::vector<vtr::vector<LbRRNodeId, bool>> is_entry_pin = general_routing_drivers.contains(model_port)
                                                                      ? is_general_routing_pin
                                                                      : is_global_pin;
        for (const auto& [to_type_index, to_pin] : direct_sinks_of_driver[model_port]) {
            is_entry_pin[to_type_index][LbRRNodeId(to_pin)] = true;
        }

        for (size_t itype = 0; itype < num_types; itype++) {
            std::vector<LbRRNodeId> entry_pins;
            for (LbRRNodeId pin : ext_entry_pins[itype].all_pins) {
                if (is_entry_pin[itype][pin]) {
                    entry_pins.push_back(pin);
                }
            }
            ext_entry_pins[itype].direct_driver_pins.emplace_back(model_port, std::move(entry_pins));
        }
    }

    return ext_entry_pins;
}

std::vector<LbTypeRRGraph> alloc_and_load_all_lb_type_rr_graph(const DirectConnectionLegality& direct_legality) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();

    // The entry pins of a type depend on the other types, so they are found for all types first.
    std::vector<t_lb_ext_entry_pins> ext_entry_pins = find_ext_entry_pins(device_ctx.logical_block_types, direct_legality);

    std::vector<LbTypeRRGraph> lb_type_rr_graphs(device_ctx.logical_block_types.size());
    for (const t_logical_block_type& type : device_ctx.logical_block_types) {
        if (&type != device_ctx.EMPTY_LOGICAL_BLOCK_TYPE) {
            lb_type_rr_graphs[type.index] = LbTypeRRGraphBuilder::build(type, ext_entry_pins[type.index]);
        }
    }

    if (getEchoEnabled() && isEchoFileEnabled(E_ECHO_LB_TYPE_RR_GRAPH)) {
        echo_lb_type_rr_graphs(getEchoFileName(E_ECHO_LB_TYPE_RR_GRAPH), lb_type_rr_graphs);
    }

    return lb_type_rr_graphs;
}

LbTypeRRGraph LbTypeRRGraphBuilder::build(const t_logical_block_type& lb_type, const t_lb_ext_entry_pins& ext_entry_pins) {
    LbTypeRRGraphBuilder builder;
    builder.build_graph_(lb_type, ext_entry_pins);
    return std::move(builder.graph_);
}

void LbTypeRRGraphBuilder::build_graph_(const t_logical_block_type& lb_type, const t_lb_ext_entry_pins& ext_entry_pins) {
    const t_pb_type* pb_type = lb_type.pb_type;
    const t_pb_graph_node* pb_graph_head = lb_type.pb_graph_head;
    int total_pb_pins = pb_graph_head->total_pb_pins;

    // Nodes [0, total_pb_pins) are the pb graph pins and the external sources follow.
    // Nets with the same list of entry pins share one external source.
    std::vector<std::vector<LbRRNodeId>> ext_source_pins;
    auto find_or_add_ext_source = [&](const std::vector<LbRRNodeId>& entry_pins) {
        auto source_it = std::ranges::find(ext_source_pins, entry_pins);
        size_t source_index = source_it - ext_source_pins.begin();
        if (source_it == ext_source_pins.end()) {
            ext_source_pins.push_back(entry_pins);
        }
        return LbRRNodeId(total_pb_pins + source_index);
    };
    graph_.any_pin_ext_source_node_ = find_or_add_ext_source(ext_entry_pins.all_pins);
    graph_.general_routing_ext_source_node_ = find_or_add_ext_source(ext_entry_pins.general_routing_pins);
    for (const auto& [model_port, entry_pins] : ext_entry_pins.direct_driver_pins) {
        graph_.direct_driver_ext_source_nodes_[model_port] = find_or_add_ext_source(entry_pins);
    }

    // The other external nodes follow the external sources.
    // The sinks of primitive pins are appended as they are found.
    int num_nodes = total_pb_pins + ext_source_pins.size();
    graph_.ext_sink_node_ = LbRRNodeId(num_nodes++);
    graph_.ext_interconnect_node_ = LbRRNodeId(num_nodes++);

    graph_.nodes_.resize(num_nodes);
    graph_.types_.resize(num_nodes, e_lb_rr_type::NUM_TYPES);
    graph_.pb_graph_pins_.resize(num_nodes, nullptr);

    // Each external source drives its entry pins.
    for (size_t source_index = 0; source_index < ext_source_pins.size(); source_index++) {
        begin_node_(LbRRNodeId(total_pb_pins + source_index), e_lb_rr_type::SOURCE, ext_source_pins[source_index].size(), 1, nullptr);
        begin_mode_();
        add_edges_(ext_source_pins[source_index], DEFAULT_EDGE_COST);
        end_node_();
    }

    // The first external source drives every top level input and clock pin.
    VTR_ASSERT(graph_.num_fanout(graph_.any_pin_ext_source_node_, 0) == size_t(pb_type->num_input_pins + pb_type->num_clock_pins));

    // The external sink is driven by every top level output pin and has no edges.
    begin_node_(graph_.ext_sink_node_, e_lb_rr_type::SINK, pb_type->num_output_pins, 1, nullptr);
    begin_mode_();
    end_node_();

    // The external interconnect node is driven by every top level output pin.
    // It leads to the external sink and, at a high cost, back to the top level
    // input and clock pins general routing reaches, so feedback through the
    // external interconnect is used only when nothing else routes.
    begin_node_(graph_.ext_interconnect_node_, e_lb_rr_type::INTERMEDIATE, pb_type->num_output_pins, 1, nullptr);
    begin_mode_();
    add_edge_(graph_.ext_sink_node_, DEFAULT_EDGE_COST);
    add_edges_(ext_entry_pins.general_routing_pins, EXT_FEEDBACK_EDGE_COST);
    end_node_();

    build_nodes_and_edges_in_subtree_(pb_graph_head);

    // Every pb graph pin must have been given a node.
    for (LbRRNodeId inode : graph_.nodes_.keys()) {
        VTR_ASSERT(graph_.types_[inode] != e_lb_rr_type::NUM_TYPES);
    }

    build_fanin_();

    graph_.nodes_.shrink_to_fit();
    graph_.mode_edge_start_.shrink_to_fit();
    graph_.edges_.shrink_to_fit();
    graph_.types_.shrink_to_fit();
    graph_.pb_graph_pins_.shrink_to_fit();
}

void LbTypeRRGraphBuilder::build_fanin_() {
    const size_t num_nodes = graph_.num_nodes();

    // Count the fan-in of each node over the edges of all modes.
    graph_.fanin_start_.assign(num_nodes + 1, 0);
    graph_.min_edge_cost_ = std::numeric_limits<float>::max();
    for (LbRRNodeId inode : graph_.nodes()) {
        for (int mode = 0; mode < graph_.num_modes(inode); mode++) {
            for (const LbTypeRRGraph::t_edge& edge : graph_.edges(inode, mode)) {
                graph_.fanin_start_[size_t(edge.node_index) + 1]++;
                graph_.min_edge_cost_ = std::min(graph_.min_edge_cost_, edge.cost);
            }
        }
    }
    if (graph_.edges_.empty()) {
        graph_.min_edge_cost_ = 0;
    }

    // Turn the counts into the start index of each node's fan-in nodes.
    for (size_t inode = 0; inode < num_nodes; inode++) {
        graph_.fanin_start_[inode + 1] += graph_.fanin_start_[inode];
    }

    // Place the source of each edge in the group of the node it drives.
    graph_.fanin_nodes_.resize(graph_.edges_.size());
    std::vector<uint32_t> next_slot(graph_.fanin_start_.begin(), graph_.fanin_start_.end() - 1);
    for (LbRRNodeId inode : graph_.nodes()) {
        for (int mode = 0; mode < graph_.num_modes(inode); mode++) {
            for (const LbTypeRRGraph::t_edge& edge : graph_.edges(inode, mode)) {
                graph_.fanin_nodes_[next_slot[size_t(edge.node_index)]++] = inode;
            }
        }
    }
}

void LbTypeRRGraphBuilder::begin_node_(LbRRNodeId node, e_lb_rr_type type, int capacity, int num_modes, const t_pb_graph_pin* pin) {
    VTR_ASSERT_MSG(!open_node_.is_valid(), "Previous node was not closed");
    VTR_ASSERT_MSG(graph_.types_[node] == e_lb_rr_type::NUM_TYPES, "Node built twice");
    VTR_ASSERT(num_modes >= 1 && num_modes <= std::numeric_limits<uint16_t>::max());
    VTR_ASSERT(capacity >= 0 && capacity <= std::numeric_limits<uint16_t>::max());
    VTR_ASSERT(graph_.mode_edge_start_.size() <= size_t(std::numeric_limits<uint32_t>::max()));

    graph_.nodes_[node].mode_start = graph_.mode_edge_start_.size();
    graph_.nodes_[node].capacity = capacity;
    graph_.nodes_[node].num_modes = num_modes;
    graph_.types_[node] = type;
    graph_.pb_graph_pins_[node] = pin;

    open_node_ = node;
    num_open_modes_ = 0;
}

void LbTypeRRGraphBuilder::begin_mode_() {
    VTR_ASSERT_MSG(open_node_.is_valid() && num_open_modes_ < graph_.nodes_[open_node_].num_modes,
                   "More modes opened than the node declared");

    graph_.mode_edge_start_.push_back(graph_.edges_.size());
    num_open_modes_++;
}

void LbTypeRRGraphBuilder::add_edge_(LbRRNodeId to_node, float cost) {
    VTR_ASSERT_MSG(num_open_modes_ > 0, "Edge added outside a mode");
    VTR_ASSERT(graph_.edges_.size() < size_t(std::numeric_limits<uint32_t>::max()));
    graph_.edges_.push_back({to_node, cost});
}

void LbTypeRRGraphBuilder::end_node_() {
    VTR_ASSERT_MSG(open_node_.is_valid() && num_open_modes_ == graph_.nodes_[open_node_].num_modes,
                   "Number of modes built does not match the number declared");

    graph_.mode_edge_start_.push_back(graph_.edges_.size());
    open_node_ = LbRRNodeId::INVALID();
}

LbRRNodeId LbTypeRRGraphBuilder::add_sink_(int capacity) {
    LbRRNodeId sink_index = LbRRNodeId(graph_.nodes_.size());
    graph_.nodes_.emplace_back();
    graph_.types_.push_back(e_lb_rr_type::NUM_TYPES);
    graph_.pb_graph_pins_.push_back(nullptr);

    // A sink has one mode with no edges so that it can be expanded like any other node.
    begin_node_(sink_index, e_lb_rr_type::SINK, capacity, 1, nullptr);
    begin_mode_();
    end_node_();
    return sink_index;
}

void LbTypeRRGraphBuilder::add_edges_(const std::vector<LbRRNodeId>& to_nodes, float cost) {
    for (LbRRNodeId to_node : to_nodes) {
        add_edge_(to_node, cost);
    }
}

void LbTypeRRGraphBuilder::build_pb_pin_node_(const t_pb_graph_pin& pb_pin, e_lb_rr_type type, int num_modes) {
    LbRRNodeId pin_index = LbRRNodeId(pb_pin.pin_count_in_cluster);
    begin_node_(pin_index, type, 1, num_modes, &pb_pin);

    // Each mode holds the edges whose interconnect belongs to that mode, in pb graph order.
    for (int imode = 0; imode < num_modes; imode++) {
        begin_mode_();
        for (int iedge = 0; iedge < pb_pin.num_output_edges; iedge++) {
            const t_pb_graph_edge* edge = pb_pin.output_edges[iedge];
            int edge_mode = edge->interconnect->parent_mode->index;
            VTR_ASSERT(edge_mode >= 0 && edge_mode < num_modes);
            if (edge_mode != imode) {
                continue;
            }
            add_edge_(LbRRNodeId(edge->output_pin()->pin_count_in_cluster), get_cost_of_pb_edge(edge));
        }
    }

    end_node_();
}

void LbTypeRRGraphBuilder::build_primitive_sink_pins_(const std::vector<std::span<t_pb_graph_pin>>& port_pins) {
    for (std::span<t_pb_graph_pin> port : port_pins) {
        // The pins of an equivalent port share one sink whose capacity is the size of the port.
        LbRRNodeId sink_index = LbRRNodeId::INVALID();
        for (const t_pb_graph_pin& pin : port) {
            bool port_equivalent = pin.port->equivalent != PortEquivalence::NONE;

            // The sink is appended before the pin node so that the pin's edge range stays contiguous.
            if (!port_equivalent || !sink_index.is_valid()) {
                sink_index = add_sink_(port_equivalent ? pin.port->num_pins : 1);
            }

            LbRRNodeId pin_index = LbRRNodeId(pin.pin_count_in_cluster);
            begin_node_(pin_index, e_lb_rr_type::INTERMEDIATE, 1, 1, &pin);
            begin_mode_();
            add_edge_(sink_index, DEFAULT_EDGE_COST);
            end_node_();
        }
    }
}

void LbTypeRRGraphBuilder::build_nodes_and_edges_in_subtree_(const t_pb_graph_node* pb_graph_node) {
    const t_pb_type* pb_type = pb_graph_node->pb_type;
    const t_pb_graph_node* parent_node = pb_graph_node->parent_pb_graph_node;

    if (pb_type->is_primitive()) {
        // Input and clock pins of a primitive each drive a sink. Output pins are
        // sources whose edges depend on the mode of the parent.
        build_primitive_sink_pins_(pb_graph_node->pins_by_input_port);

        for (std::span<t_pb_graph_pin> port : pb_graph_node->pins_by_output_port) {
            for (const t_pb_graph_pin& pin : port) {
                build_pb_pin_node_(pin, e_lb_rr_type::SOURCE, parent_node->pb_type->num_modes);
            }
        }

        build_primitive_sink_pins_(pb_graph_node->pins_by_clock_port);
        return;
    }

    // Children are built before the pins of this node, which numbers the sinks in post-order.
    for (int imode = 0; imode < pb_type->num_modes; imode++) {
        for (int ipb_type = 0; ipb_type < pb_type->modes[imode].num_pb_type_children; ipb_type++) {
            for (int ipb = 0; ipb < pb_type->modes[imode].pb_type_children[ipb_type].num_pb; ipb++) {
                build_nodes_and_edges_in_subtree_(&pb_graph_node->child_pb_graph_nodes[imode][ipb_type][ipb]);
            }
        }
    }

    // Input pins fan out according to the mode of this node.
    for (std::span<t_pb_graph_pin> port : pb_graph_node->pins_by_input_port) {
        for (const t_pb_graph_pin& pin : port) {
            build_pb_pin_node_(pin, e_lb_rr_type::INTERMEDIATE, pb_type->num_modes);
        }
    }

    if (parent_node == nullptr) {
        // Top level output pins leave the block through the external interconnect node.
        for (int iport = 0; iport < pb_graph_node->num_output_ports; iport++) {
            for (int ipin = 0; ipin < pb_graph_node->num_output_pins[iport]; ipin++) {
                const t_pb_graph_pin* pb_pin = &pb_graph_node->pins_by_output_port[iport][ipin];
                LbRRNodeId pin_index = LbRRNodeId(pb_pin->pin_count_in_cluster);
                begin_node_(pin_index, e_lb_rr_type::INTERMEDIATE, 1, 1, pb_pin);
                begin_mode_();
                add_edge_(graph_.ext_interconnect_node_, DEFAULT_EDGE_COST);
                end_node_();
            }
        }
    } else {
        // Output pins of a sub cluster fan out according to the mode of the parent.
        for (std::span<t_pb_graph_pin> port : pb_graph_node->pins_by_output_port) {
            for (const t_pb_graph_pin& pin : port) {
                build_pb_pin_node_(pin, e_lb_rr_type::INTERMEDIATE, parent_node->pb_type->num_modes);
            }
        }
    }

    // Clock pins fan out according to the mode of this node.
    for (std::span<t_pb_graph_pin> port : pb_graph_node->pins_by_clock_port) {
        for (const t_pb_graph_pin& pin : port) {
            build_pb_pin_node_(pin, e_lb_rr_type::INTERMEDIATE, pb_type->num_modes);
        }
    }
}

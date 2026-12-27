/**
 * @file
 * @brief Unit tests for the separate input and output <cb> patterns of a <segment>.
 *
 * - The parsing tests check which patterns, or which error, the <cb> tags of a segment give.
 * - The RR graph tests build the RR graph of a small device, and check the connections between wires
 *   and block pins in it. For input pins, all of them check the same rule (check_input_connections()):
 *   each pin must be driven by Fc wires of each direction, all at a 1 of the input pattern, or by all
 *   the wires at a 1 if there are fewer than Fc.
 *
 * Each test describes its architecture with a t_test_arch, which lists what can be changed.
 */

#include "catch2/catch_test_macros.hpp"
#include "catch2/matchers/catch_matchers_string.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "pugixml.hpp"

#include "arch_util.h"
#include "globals.h"
#include "physical_types_util.h"
#include "read_xml_arch_file.h"
#include "vpr_api.h"

namespace {

using Catch::Matchers::ContainsSubstring;

//
// Test architectures
//

constexpr const char kBaseArchFile[] = "test_direct_cut_arch.xml";
constexpr const char kCircuitFile[] = "test_direct_cut_chain.blif";
constexpr const char kTmpArchFile[] = "test_cb_in_out_tmp_arch.xml";

/// @brief The parts of the test architecture which the tests change. The rest comes from kBaseArchFile.
struct t_test_arch {
    std::string segments;           ///< The <segment> tags
    std::string fc_in_type = "abs"; ///< Type of the input Fc of the clb
    std::string fc_in_val = "24";   ///< Value of the input Fc of the clb
    int clb_width = 1;              ///< Width of the clb tile. Its height is 2.
    std::string clb_pin_locs;       ///< The <loc> tags of the clb pins. They are spread over all sides if this is empty.
    std::string extra_layout;       ///< Tags added to the layout, which is a 16x26 grid of clb tiles with io tiles around it
    bool tileable = false;          ///< Whether to use the tileable RR graph builder
};

// The <cb> tags of a segment
std::string cb(const std::string& pattern) { return "<cb type='pattern'>" + pattern + "</cb>"; }
std::string cb_in(const std::string& pattern) { return "<cb type='pattern' pins='in'>" + pattern + "</cb>"; }
std::string cb_out(const std::string& pattern) { return "<cb type='pattern' pins='out'>" + pattern + "</cb>"; }

/// @brief Returns a unidirectional segment of length 4 with the given <cb> tags.
std::string unidir_segment(const std::string& cbs, const std::string& name = "L4") {
    return "<segment name='" + name + "' freq='1' length='4' type='unidir' Rmetal='0' Cmetal='0'>"
           + "<mux name='0'/><sb type='pattern'>1 1 1 1 1</sb>" + cbs + "</segment>";
}

/// @brief Returns a bidirectional segment of length 4 with the given <cb> tags.
std::string bidir_segment(const std::string& cbs) {
    return "<segment name='L4' freq='1' length='4' type='bidir' Rmetal='0' Cmetal='0'>"
           "<wire_switch name='bidir'/><opin_switch name='bidir'/><sb type='pattern'>1 1 1 1 1</sb>"
           + cbs + "</segment>";
}

/// @brief Adds XML tags to the end of an XML node.
void append_xml(pugi::xml_node node, const std::string& tags) {
    REQUIRE(node.append_buffer(tags.c_str(), tags.size()));
}

/// @brief Writes the given test architecture to kTmpArchFile.
void write_test_arch(const t_test_arch& test_arch) {
    pugi::xml_document doc;
    REQUIRE(doc.load_file(kBaseArchFile));
    pugi::xml_node arch = doc.child("architecture");

    arch.remove_child("segmentlist");
    append_xml(arch.append_child("segmentlist"), test_arch.segments);

    // The switch of the bidirectional segments
    append_xml(arch.child("switchlist"), "<switch type='tristate' name='bidir' R='94.8' Cin='1.5e-14' Cout='2.2e-13' Tdel='6.6e-11'/>");

    arch.remove_child("layout");
    pugi::xml_node layout = arch.append_child("layout");
    layout.append_attribute("tileable") = test_arch.tileable;
    append_xml(layout, "<fixed_layout name='test' width='16' height='26'>"
                       "<perimeter type='io' priority='100'/><corners type='EMPTY' priority='101'/><fill type='clb' priority='10'/>"
                           + test_arch.extra_layout + "</fixed_layout>");

    pugi::xml_node clb_tile = arch.child("tiles").find_child_by_attribute("tile", "name", "clb");
    clb_tile.append_attribute("width") = test_arch.clb_width;
    pugi::xml_node clb_sub_tile = clb_tile.child("sub_tile");
    clb_sub_tile.child("fc").attribute("in_type") = test_arch.fc_in_type.c_str();
    clb_sub_tile.child("fc").attribute("in_val") = test_arch.fc_in_val.c_str();
    if (!test_arch.clb_pin_locs.empty()) {
        clb_sub_tile.child("pinlocations").attribute("pattern") = "custom";
        append_xml(clb_sub_tile.child("pinlocations"), test_arch.clb_pin_locs);
    }

    REQUIRE(doc.save_file(kTmpArchFile));
}

/// @brief Parses an architecture with the given segments, and returns the first one. Throws ArchFpgaError if it is invalid.
t_segment_inf parse_segment(const std::string& segments) {
    t_test_arch test_arch;
    test_arch.segments = segments;
    write_test_arch(test_arch);

    t_arch arch = t_arch();
    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;
    xml_read_arch(kTmpArchFile, /*timing_enabled=*/false, &arch, physical_tile_types, logical_block_types,
                  /*device_model_warnings=*/false);
    const t_segment_inf segment = arch.Segments.at(0);

    free_type_descriptors(logical_block_types);
    free_type_descriptors(physical_tile_types);
    free_arch(&arch);
    return segment;
}

//
// RR graph queries
//

/// @brief Builds the RR graph of a test architecture in the global context, and frees it when it goes out of scope.
class TestRRGraph {
  public:
    /// @brief Builds the RR graph. Throws VprError if this fails.
    TestRRGraph(const t_test_arch& test_arch, int chan_width) {
        write_test_arch(test_arch);
        clear_netlists();

        const std::string chan_width_str = std::to_string(chan_width);
        // --route: with a fixed device and no stage given, the AP flow would build the RR graph later
        const char* argv[] = {"test_vpr", kTmpArchFile, kCircuitFile, "--device", "test", "--route_chan_width", chan_width_str.c_str(), "--route"};
        vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options_, &vpr_setup_, &arch_);
        try {
            vpr_create_device(vpr_setup_, arch_);
        } catch (...) {
            // The destructor is not called if the constructor throws
            free();
            throw;
        }
    }

    ~TestRRGraph() { free(); }

  private:
    void free() {
        vpr_free_all(arch_, vpr_setup_);
        clear_netlists();
        std::remove(kTmpArchFile);
    }

    /// @brief Clears the netlists which vpr_free_all() keeps, so that the tests do not see each other's netlists.
    void clear_netlists() {
        g_vpr_ctx.mutable_atom().mutable_netlist() = AtomNetlist();
        g_vpr_ctx.mutable_atom().mutable_lookup() = AtomLookup();
        g_vpr_ctx.mutable_clustering().atoms_lookup.clear();
    }

    // Value-initialized: vpr_init() does not set every option
    t_options options_ = t_options();       ///< The command-line options
    t_vpr_setup vpr_setup_ = t_vpr_setup(); ///< The VPR setup
    t_arch arch_ = t_arch();                ///< The architecture
};

/// A connection between a wire (first) and a pin (second)
using t_connection = std::pair<RRNodeId, RRNodeId>;

/// @brief Returns whether a node is a wire of the given segment (its index in the <segmentlist>).
bool is_wire_of_segment(RRNodeId node, int iseg) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    return is_chanxy(device_ctx.rr_graph.node_type(node))
           && device_ctx.rr_indexed_data[device_ctx.rr_graph.node_cost_index(node)].seg_index == iseg;
}

/// @brief Returns all connections from the wires of a segment to input pins, in sorted order.
std::vector<t_connection> find_input_connections(int iseg) {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    std::vector<t_connection> connections;
    for (RRNodeId wire : rr_graph.nodes()) {
        if (!is_wire_of_segment(wire, iseg)) {
            continue;
        }
        for (RREdgeId edge : rr_graph.edge_range(wire)) {
            const RRNodeId pin = rr_graph.edge_sink_node(edge);
            if (rr_graph.node_type(pin) == e_rr_type::IPIN) {
                connections.push_back({wire, pin});
            }
        }
    }
    std::ranges::sort(connections);
    return connections;
}

/// @brief Returns all connections from output pins to wires, in sorted order.
std::vector<t_connection> find_output_connections() {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    std::vector<t_connection> connections;
    for (RRNodeId pin : rr_graph.nodes()) {
        if (rr_graph.node_type(pin) != e_rr_type::OPIN) {
            continue;
        }
        for (RREdgeId edge : rr_graph.edge_range(pin)) {
            const RRNodeId wire = rr_graph.edge_sink_node(edge);
            if (is_chanxy(rr_graph.node_type(wire))) {
                connections.push_back({wire, pin});
            }
        }
    }
    std::ranges::sort(connections);
    return connections;
}

/// @brief Returns the entry of the <cb> pattern of a wire which applies to a pin next to it,
///        i.e. the distance from the start of the wire to the pin.
int get_pattern_entry(RRNodeId wire, RRNodeId pin) {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    const bool is_dec = (rr_graph.node_direction(wire) == Direction::DEC);
    if (rr_graph.node_type(wire) == e_rr_type::CHANX) {
        return is_dec ? rr_graph.node_xhigh(wire) - rr_graph.node_xlow(pin) : rr_graph.node_xlow(pin) - rr_graph.node_xlow(wire);
    }
    return is_dec ? rr_graph.node_yhigh(wire) - rr_graph.node_ylow(pin) : rr_graph.node_ylow(pin) - rr_graph.node_ylow(wire);
}

/// @brief Returns whether a pin is one of the clb.I pins, whose Fc is set by t_test_arch.
bool is_clb_input(RRNodeId pin) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    if (rr_graph.node_type(pin) != e_rr_type::IPIN) {
        return false;
    }
    t_physical_tile_type_ptr tile_type = device_ctx.grid.get_physical_type({rr_graph.node_xlow(pin), rr_graph.node_ylow(pin), rr_graph.node_layer_low(pin)});
    return block_type_pin_index_to_name(tile_type, rr_graph.node_pin_num(pin), /*is_flat=*/false).find("clb.I[") != std::string::npos;
}

/// @brief Returns all wires in the channel next to a pin, which must be on a single side of its tile.
std::vector<RRNodeId> find_wires_next_to_pin(RRNodeId pin) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    const int layer = rr_graph.node_layer_low(pin);
    const int x = rr_graph.node_xlow(pin);
    const int y = rr_graph.node_ylow(pin);

    REQUIRE(rr_graph.node_sides(pin).size() == 1);
    switch (rr_graph.node_sides(pin)[0]) {
        case TOP:
            return rr_graph.node_lookup().find_channel_nodes(layer, x, y, e_rr_type::CHANX);
        case BOTTOM:
            return rr_graph.node_lookup().find_channel_nodes(layer, x, y - 1, e_rr_type::CHANX);
        case RIGHT:
            return rr_graph.node_lookup().find_channel_nodes(layer, x, y, e_rr_type::CHANY);
        default: {
            // The channel on a vertical interposer cut belongs to the tiles on its left, so the pins on its right can not use it
            const std::vector<int>& cuts = device_ctx.grid.get_vertical_interposer_cuts()[layer];
            if (std::ranges::find(cuts, x - 1) != cuts.end()) {
                return {};
            }
            return rr_graph.node_lookup().find_channel_nodes(layer, x - 1, y, e_rr_type::CHANY);
        }
    }
}

/**
 * @brief Checks the connections from the wires of a segment to the input pins in the current RR graph.
 *
 * All connections must be at a 1 of the input pattern. Each clb.I pin must be driven by `fc_per_dir`
 * wires of each direction, or by all the wires with a 1 at the pin if there are fewer. This also covers
 * the pins close to the end of a channel, where some wires are cut short and do not reach their last 1.
 *
 * @param pattern    The input pattern of the segment.
 * @param fc_per_dir Number of connections that each pin requests from each wire direction.
 * @param iseg       Index of the segment in the <segmentlist>.
 */
void check_input_connections(const std::vector<int>& pattern, int fc_per_dir, int iseg = 0) {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

    const std::vector<t_connection> connections = find_input_connections(iseg);
    REQUIRE_FALSE(connections.empty());

    std::map<std::pair<RRNodeId, Direction>, int> num_conns; // Number of connections of each pin, by wire direction
    for (const auto& [wire, pin] : connections) {
        INFO("Connection from " << rr_graph.node_coordinate_to_string(wire) << " to " << rr_graph.node_coordinate_to_string(pin));
        REQUIRE(pattern[get_pattern_entry(wire, pin)] == 1);
        num_conns[{pin, rr_graph.node_direction(wire)}]++;
    }

    for (RRNodeId pin : rr_graph.nodes()) {
        if (!is_clb_input(pin)) {
            continue;
        }

        std::map<Direction, int> num_tapped; // Number of wires with a 1 at this pin, by direction
        for (RRNodeId wire : find_wires_next_to_pin(pin)) {
            if (is_wire_of_segment(wire, iseg) && pattern[get_pattern_entry(wire, pin)] == 1) {
                num_tapped[rr_graph.node_direction(wire)]++;
            }
        }

        for (Direction dir : {Direction::INC, Direction::DEC, Direction::BIDIR}) {
            INFO("Pin " << rr_graph.node_coordinate_to_string(pin) << ", wire direction " << (int)dir);
            REQUIRE(num_conns[{pin, dir}] == std::min(fc_per_dir, num_tapped[dir]));
        }
    }
}

//
// Parsing tests
//

TEST_CASE("cb_in_out_parse_valid", "[vpr][cb_in_out]") {
    struct t_parse_test {
        std::string segment;      ///< The <segment> to parse
        std::vector<bool> cb_in;  ///< Expected input pattern
        std::vector<bool> cb_out; ///< Expected output pattern
        bool has_separate_cb_out; ///< Expected flag
    };
    const std::vector<t_parse_test> tests = {
        {unidir_segment(""), {1, 1, 1, 1}, {1, 1, 1, 1}, false},
        {unidir_segment(cb("1 0 0 1")), {1, 0, 0, 1}, {1, 0, 0, 1}, false},
        {unidir_segment(cb_in("0 0 0 1")), {0, 0, 0, 1}, {1, 1, 1, 1}, false},
        {unidir_segment(cb_in("0 0 0 0")), {0, 0, 0, 0}, {1, 1, 1, 1}, false},
        {unidir_segment(cb_out("1 0 0 0")), {1, 1, 1, 1}, {1, 0, 0, 0}, true},
        {unidir_segment(cb_out("1 0 0 0") + cb_in("0 0 0 1")), {0, 0, 0, 1}, {1, 0, 0, 0}, true},
        {bidir_segment(cb_out("0 1 1 0")), {1, 1, 1, 1}, {0, 1, 1, 0}, true},
    };

    for (const t_parse_test& test : tests) {
        INFO(test.segment);
        const t_segment_inf segment = parse_segment(test.segment);
        CHECK(segment.cb_in == test.cb_in);
        CHECK(segment.cb_out == test.cb_out);
        CHECK(segment.has_separate_cb_out == test.has_separate_cb_out);
    }
    std::remove(kTmpArchFile);
}

TEST_CASE("cb_in_out_parse_invalid", "[vpr][cb_in_out]") {
    const std::vector<std::pair<std::string, std::string>> tests = {
        // The <cb> tags, and the expected error
        {cb("1 1 1 1") + cb("1 1 1 1"), "more than one <cb> for the same pins"},
        {cb_in("0 0 0 1") + cb_in("0 0 0 1"), "more than one <cb> for the same pins"},
        {cb_out("1 0 0 0") + cb_out("1 0 0 0"), "more than one <cb> for the same pins"},
        {cb("1 1 1 1") + cb_in("0 0 0 1"), "which applies to all pins"},
        {cb_out("1 0 0 0") + cb("1 1 1 1"), "which applies to all pins"},
        {"<cb type='pattern' pins='both'>1 1 1 1</cb>", "Invalid `pins` attribute 'both'"},
        {"<cb type='pattern' pins=''>1 1 1 1</cb>", "Invalid `pins` attribute ''"},
        {cb_out("1 0 0 1"), "only driven at their start"},
    };

    for (const auto& [cbs, message] : tests) {
        INFO(cbs);
        CHECK_THROWS_WITH(parse_segment(unidir_segment(cbs)), ContainsSubstring(message));
    }
    std::remove(kTmpArchFile);
}

//
// RR graph tests
//

// Each section changes one thing in an architecture whose wires only connect to input pins at their far end
TEST_CASE("cb_in_out_unidir_input_connections", "[vpr][cb_in_out]") {
    t_test_arch arch;
    arch.segments = unidir_segment(cb_in("0 0 0 1") + cb_out("1 0 0 0"));
    std::vector<int> pattern = {0, 0, 0, 1};
    int chan_width = 160; // 80 wires per direction, of which 20 end at each location
    int fc_per_dir = 12;  // Half of the Fc of 24

    SECTION("Tapped at the far end only") {}
    SECTION("Shared pattern") {
        arch.segments = unidir_segment(cb("1 0 0 1"));
        pattern = {1, 0, 0, 1};
    }
    SECTION("Tapped at the start and in the middle") {
        arch.segments = unidir_segment(cb_in("1 0 1 0"));
        pattern = {1, 0, 1, 0};
    }
    SECTION("Fractional Fc is a fraction of all wires of the segment") {
        arch.fc_in_type = "frac";
        arch.fc_in_val = "0.15"; // 0.15 * 160 = 24
    }
    SECTION("Fc above the number of tapped wires") {
        arch.fc_in_val = "60";
        fc_per_dir = 30;
    }
    SECTION("Channel width which is not a multiple of twice the segment length") {
        chan_width = 108;
    }
    SECTION("Tile with a width and height above 1") {
        arch.clb_width = 2;
    }
    SECTION("Wide tile at the device edge, with pin nodes on its right side only") {
        arch.clb_width = 2;
        arch.extra_layout = "<region type='clb' startx='0' endx='1' starty='5' endy='8' priority='200'/>";
    }
    SECTION("EMPTY tile inside the device") {
        arch.extra_layout = "<single type='EMPTY' x='7' y='7' priority='200'/>";
    }
    SECTION("Interposer cut") {
        arch.extra_layout = "<interposer_cut x='8'/>";
    }

    const TestRRGraph rr_graph(arch, chan_width);
    check_input_connections(pattern, fc_per_dir);
}

TEST_CASE("cb_in_out_unidir_no_input_connections", "[vpr][cb_in_out]") {
    t_test_arch arch;
    arch.segments = unidir_segment(cb_in("0 0 0 0"));
    const TestRRGraph rr_graph(arch, 160);
    CHECK(find_input_connections(/*iseg=*/0).empty());
}

TEST_CASE("cb_in_out_unidir_no_duplicate_connections", "[vpr][cb_in_out]") {
    // Each clb.I pin is on both sides of the channel inside the tile, and at both heights of its left
    // side. It can therefore pick the same wire more than once.
    t_test_arch arch;
    arch.segments = unidir_segment(cb_in("1 0 1 1"));
    arch.fc_in_val = "80";
    arch.clb_pin_locs = "<loc side='top' yoffset='0'>clb.I</loc><loc side='bottom' yoffset='1'>clb.I</loc>"
                        "<loc side='left' yoffset='0'>clb.I</loc><loc side='left' yoffset='1'>clb.I</loc>"
                        "<loc side='right' yoffset='0'>clb.O clb.cout clb.clk</loc><loc side='bottom' yoffset='0'>clb.cin</loc>";
    const TestRRGraph rr_graph(arch, 160);

    const std::vector<t_connection> connections = find_input_connections(/*iseg=*/0);
    CHECK_FALSE(connections.empty());
    CHECK(std::ranges::adjacent_find(connections) == connections.end());
}

// In these tests, half of the 320 wires are of each segment
TEST_CASE("cb_in_out_unidir_two_segments", "[vpr][cb_in_out]") {
    t_test_arch arch;

    SECTION("Same length, with different patterns") {
        arch.segments = unidir_segment(cb_in("0 0 0 1"), "L4a") + unidir_segment(cb_in("1 0 1 0"), "L4b");
        const TestRRGraph rr_graph(arch, 320);
        check_input_connections({0, 0, 0, 1}, /*fc_per_dir=*/12, /*iseg=*/0);
        check_input_connections({1, 0, 1, 0}, /*fc_per_dir=*/12, /*iseg=*/1);
    }
    SECTION("The pattern of one segment does not affect a fully populated one") {
        const std::string full_segment = "<segment name='L2' freq='1' length='2' type='unidir' Rmetal='0' Cmetal='0'>"
                                         "<mux name='0'/><sb type='pattern'>1 1 1</sb><cb type='pattern'>1 1</cb></segment>";
        // The nodes are the same in both graphs, so their connections can be compared directly
        std::vector<t_connection> expected_connections;
        {
            arch.segments = unidir_segment(cb("1 1 1 1")) + full_segment;
            const TestRRGraph rr_graph(arch, 320);
            expected_connections = find_input_connections(/*iseg=*/1);
            REQUIRE_FALSE(expected_connections.empty());
        }

        arch.segments = unidir_segment(cb_in("0 0 0 1")) + full_segment;
        const TestRRGraph rr_graph(arch, 320);
        check_input_connections({0, 0, 0, 1}, /*fc_per_dir=*/12, /*iseg=*/0);
        CHECK(find_input_connections(/*iseg=*/1) == expected_connections);
    }
}

TEST_CASE("cb_in_out_unidir_output_connections", "[vpr][cb_in_out]") {
    // Returns the output connections of an architecture whose segment has the given <cb> tags
    auto get_output_connections = [](const std::string& cbs) {
        t_test_arch arch;
        arch.segments = unidir_segment(cbs);
        const TestRRGraph rr_graph(arch, 160);
        return find_output_connections();
    };

    // Unidirectional wires are only driven at their start, so only the first entry of the output pattern
    // matters. The nodes are the same in all these graphs, so their connections can be compared directly.
    const std::vector<t_connection> full_connections = get_output_connections(cb("1 1 1 1"));
    REQUIRE_FALSE(full_connections.empty());
    CHECK(get_output_connections(cb("1 0 0 1")) == full_connections);
    CHECK(get_output_connections(cb_in("0 0 0 1")) == full_connections);
    CHECK(get_output_connections(cb_in("0 0 0 1") + cb_out("1 0 0 0")) == full_connections);
    CHECK(get_output_connections(cb_out("0 0 0 0")).empty());
}

TEST_CASE("cb_in_out_bidir", "[vpr][cb_in_out]") {
    t_test_arch arch;

    SECTION("Input pattern") {
        arch.segments = bidir_segment(cb_in("0 0 0 1"));
        const TestRRGraph rr_graph(arch, 160);
        check_input_connections({0, 0, 0, 1}, /*fc_per_dir=*/24);
    }
    SECTION("Output pattern") {
        arch.segments = bidir_segment(cb_out("0 1 0 0"));
        const TestRRGraph rr_graph(arch, 160);

        const std::vector<t_connection> connections = find_output_connections();
        CHECK_FALSE(connections.empty());
        for (const auto& [wire, pin] : connections) {
            REQUIRE(get_pattern_entry(wire, pin) == 1);
        }
        // The input pins still use the default (full) pattern
        check_input_connections({1, 1, 1, 1}, /*fc_per_dir=*/24);
    }
}

TEST_CASE("cb_in_out_tileable", "[vpr][cb_in_out]") {
    t_test_arch arch;
    arch.tileable = true;

    SECTION("A partial output pattern is an error") {
        arch.segments = unidir_segment(cb_out("1 0 0 0"));
        CHECK_THROWS_WITH(TestRRGraph(arch, 160), ContainsSubstring("not supported by the tileable"));
    }
    SECTION("A pattern shared by all pins is accepted") {
        arch.segments = unidir_segment(cb("1 0 0 1"));
        const TestRRGraph rr_graph(arch, 160);
        CHECK_FALSE(find_input_connections(/*iseg=*/0).empty());
    }
    SECTION("An input pattern is accepted") {
        arch.segments = unidir_segment(cb_in("1 0 0 1"));
        const TestRRGraph rr_graph(arch, 160);
        CHECK_FALSE(find_input_connections(/*iseg=*/0).empty());
    }
}

} // namespace

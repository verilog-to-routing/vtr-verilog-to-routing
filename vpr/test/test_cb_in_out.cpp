/**
 * @file
 * @brief Unit tests for the separate input and output <cb> patterns of a <segment>: architecture
 *        parsing, and the connections between wires and block pins in the RR graph.
 *
 * The tests replace the segments, the layout and the Fc values of test_direct_cut_arch.xml, whose
 * clb tiles are two grid rows high.
 */

#include "catch2/catch_test_macros.hpp"
#include "catch2/matchers/catch_matchers_string.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "arch_error.h"
#include "arch_util.h"
#include "globals.h"
#include "physical_types_util.h"
#include "read_xml_arch_file.h"
#include "vpr_api.h"
#include "vpr_error.h"

namespace {

using Catch::Matchers::ContainsSubstring;

constexpr const char kArchFile[] = "test_direct_cut_arch.xml";
constexpr const char kCircuitFile[] = "test_direct_cut_chain.blif";
constexpr const char kTmpArchFile[] = "test_cb_in_out_tmp_arch.xml";

/// Dimensions of the device used by the RR graph tests
constexpr int kGridWidth = 16;
constexpr int kGridHeight = 26;

/// Length of the segment whose <cb> patterns are tested
constexpr int kSegLength = 4;

/// @brief The parts of the test architecture which the tests change.
struct t_arch_variant {
    std::string segments;                                                                    ///< Content of the <segmentlist>
    std::string clb_fc = "in_type=\"abs\" in_val=\"24\" out_type=\"frac\" out_val=\"0.25\""; ///< Attributes of the <fc> of the clb
    std::string clb_size = "height=\"2\"";                                                   ///< Size attributes of the clb tile
    std::string pin_locations = "<pinlocations pattern=\"spread\"/>";                        ///< The <pinlocations> of the clb
    std::string extra_layout;                                                                ///< Extra content of the <fixed_layout>
    bool tileable = false;                                                                   ///< Whether to use the tileable RR graph builder
};

/// @brief Returns a unidirectional segment of length kSegLength with the given <cb> tags.
std::string unidir_segment(const std::string& cbs, const std::string& name = "L4") {
    return "<segment name=\"" + name + "\" freq=\"1.0\" length=\"4\" type=\"unidir\" Rmetal=\"0\" Cmetal=\"0\">"
                                       "<mux name=\"0\"/><sb type=\"pattern\">1 1 1 1 1</sb>"
           + cbs + "</segment>";
}

/// @brief Returns a bidirectional segment of length kSegLength with the given <cb> tags.
std::string bidir_segment(const std::string& cbs) {
    return "<segment name=\"L4\" freq=\"1.0\" length=\"4\" type=\"bidir\" Rmetal=\"0\" Cmetal=\"0\">"
           "<wire_switch name=\"bidir\"/><opin_switch name=\"bidir\"/><sb type=\"pattern\">1 1 1 1 1</sb>"
           + cbs + "</segment>";
}

/// @brief Replaces the only occurrence of `old_text` in `text`.
void replace_once(std::string& text, const std::string& old_text, const std::string& new_text) {
    const size_t pos = text.find(old_text);
    REQUIRE(pos != std::string::npos);
    REQUIRE(text.find(old_text, pos + 1) == std::string::npos);
    text.replace(pos, old_text.size(), new_text);
}

/// @brief Replaces the content between the tags <tag> and </tag>. Comments before <architecture> are skipped.
void replace_section(std::string& arch, const std::string& tag, const std::string& content) {
    const std::string open_tag = "<" + tag + ">";
    const size_t begin = arch.find(open_tag, arch.find("<architecture>"));
    REQUIRE(begin != std::string::npos);
    const size_t end = arch.find("</" + tag + ">", begin);
    REQUIRE(end != std::string::npos);
    arch.replace(begin + open_tag.size(), end - begin - open_tag.size(), content);
}

/// @brief Writes the given variant of the test architecture to kTmpArchFile.
void write_arch_variant(const t_arch_variant& variant) {
    std::ifstream base_file(kArchFile);
    REQUIRE(base_file.good());
    std::stringstream buffer;
    buffer << base_file.rdbuf();
    std::string arch = buffer.str();

    replace_section(arch, "segmentlist", variant.segments);
    replace_section(arch, "layout",
                    "<fixed_layout name=\"fixed\" width=\"" + std::to_string(kGridWidth) + "\" height=\"" + std::to_string(kGridHeight) + "\">"
                        + "<perimeter type=\"io\" priority=\"100\"/><corners type=\"EMPTY\" priority=\"101\"/><fill type=\"clb\" priority=\"10\"/>"
                        + variant.extra_layout + "</fixed_layout>");
    if (variant.tileable) {
        const size_t layout_pos = arch.find("<layout>", arch.find("<architecture>"));
        arch.replace(layout_pos, std::string("<layout>").size(), "<layout tileable=\"true\">");
    }
    replace_once(arch, "<fc in_type=\"frac\" in_val=\"0.15\" out_type=\"frac\" out_val=\"0.25\">", "<fc " + variant.clb_fc + ">");
    replace_once(arch, "<tile name=\"clb\" height=\"2\">", "<tile name=\"clb\" " + variant.clb_size + ">");
    replace_once(arch, "<pinlocations pattern=\"spread\"/>", variant.pin_locations);
    // Only used by the bidirectional segments
    replace_once(arch, "</switchlist>", "<switch type=\"tristate\" name=\"bidir\" R=\"94.8\" Cin=\"1.5e-14\" Cout=\"2.2e-13\" Tdel=\"6.6e-11\"/></switchlist>");

    std::ofstream out_file(kTmpArchFile);
    out_file << arch;
}

/**
 * @brief Clears the netlist state that vpr_free_all() keeps in the global context, so that flows
 *        run by different tests do not see each other's netlists.
 */
void reset_netlist_contexts() {
    g_vpr_ctx.mutable_atom().mutable_netlist() = AtomNetlist();
    g_vpr_ctx.mutable_atom().mutable_lookup() = AtomLookup();
    g_vpr_ctx.mutable_clustering().atoms_lookup.clear();
}

/// @brief Cleans up after a test that runs VPR when it goes out of scope, even if a check in the test throws.
struct t_test_cleanup {
    t_test_cleanup() { reset_netlist_contexts(); }
    ~t_test_cleanup() {
        reset_netlist_contexts();
        std::remove(kTmpArchFile);
    }
};

/// @brief Frees everything that vpr_init() allocated when it goes out of scope.
struct t_vpr_cleanup {
    t_arch& arch;           ///< The architecture loaded by vpr_init()
    t_vpr_setup& vpr_setup; ///< The setup loaded by vpr_init()
    ~t_vpr_cleanup() { vpr_free_all(arch, vpr_setup); }
};

/**
 * @brief Builds the RR graph of an architecture variant and runs `check` while it exists.
 * @return The message of the VPR error raised while building it, or an empty string.
 */
std::string build_rr_graph_and_check(const t_arch_variant& variant, int chan_width, const std::function<void()>& check) {
    const t_test_cleanup test_cleanup;
    write_arch_variant(variant);

    // Value-initialized: vpr_init does not set every option (e.g. doAP when a stage is given)
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    const std::string chan_width_str = std::to_string(chan_width);
    // --route: with a fixed device and no stage given, the AP flow would build the RR graph later
    const char* argv[] = {"test_vpr", kTmpArchFile, kCircuitFile, "--device", "fixed", "--route_chan_width", chan_width_str.c_str(), "--route"};
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
    const t_vpr_cleanup vpr_cleanup{arch, vpr_setup};

    try {
        vpr_create_device(vpr_setup, arch);
        check();
    } catch (const VprError& error) {
        return error.what();
    }
    return "";
}

/// @brief Returns the position of a pin along the channel of a wire next to it.
int pos_along_wire(const RRGraphView& rr_graph, RRNodeId wire, RRNodeId pin) {
    return (rr_graph.node_type(wire) == e_rr_type::CHANX) ? rr_graph.node_xlow(pin) : rr_graph.node_ylow(pin);
}

/// @brief Returns the offset of a pin from the start of a wire next to it, i.e. its entry in the <cb> pattern.
int cb_pattern_entry(const RRGraphView& rr_graph, RRNodeId wire, RRNodeId pin) {
    const bool is_chanx = rr_graph.node_type(wire) == e_rr_type::CHANX;
    const int low = is_chanx ? rr_graph.node_xlow(wire) : rr_graph.node_ylow(wire);
    const int high = is_chanx ? rr_graph.node_xhigh(wire) : rr_graph.node_yhigh(wire);
    const int pos = pos_along_wire(rr_graph, wire, pin);
    return (rr_graph.node_direction(wire) == Direction::DEC) ? high - pos : pos - low;
}

/// @brief Returns the (wire, IPIN) pairs of all connections from the wires of a segment in the current RR graph.
std::vector<std::pair<RRNodeId, RRNodeId>> find_input_connections(int iseg) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    std::vector<std::pair<RRNodeId, RRNodeId>> connections;
    for (RRNodeId wire : rr_graph.nodes()) {
        if (!is_chanxy(rr_graph.node_type(wire)) || device_ctx.rr_indexed_data[rr_graph.node_cost_index(wire)].seg_index != iseg) {
            continue;
        }
        for (RREdgeId edge : rr_graph.edge_range(wire)) {
            const RRNodeId pin = rr_graph.edge_sink_node(edge);
            if (rr_graph.node_type(pin) == e_rr_type::IPIN) {
                connections.push_back({wire, pin});
            }
        }
    }
    std::sort(connections.begin(), connections.end());
    return connections;
}

/// @brief The number of wires of each direction which drive a pin. Bidirectional wires count as INC.
struct t_fanin {
    int num_inc = 0; ///< Number of INC wires, or of all wires if they are bidirectional
    int num_dec = 0; ///< Number of DEC wires
    bool operator==(const t_fanin&) const = default;
};

/**
 * @brief Checks the connections from the wires of a segment of length kSegLength to every clb.I pin in the current RR graph.
 *
 * All connections must be at a 1 of `pattern`. Pins at least kSegLength - 1 tiles away from both
 * ends of their channel must have exactly the `expected` fan-in.
 *
 * If the only 1 is the last entry, the pins closer to an end are also checked: they can not be
 * reached by the wires which would start beyond it, and have the full fan-in from the others.
 *
 * @param pattern  The input pattern.
 * @param expected The expected fan-in of a pin.
 * @param cut_x    Position of a vertical interposer cut, which ends the x-directed channels, or -1.
 * @param iseg     Index of the segment in the <segmentlist>.
 */
void check_ipin_fanin(const std::vector<int>& pattern, const t_fanin& expected, int cut_x = -1, int iseg = 0) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    const bool is_far_end_only = (pattern == std::vector<int>{0, 0, 0, 1});

    // Count the fan-in of every input pin
    std::map<RRNodeId, t_fanin> fanins;
    int num_excluded_taps = 0;
    int num_far_end_taps_on_short_wires = 0;
    for (const auto& [wire, pin] : find_input_connections(iseg)) {
        num_excluded_taps += (pattern[cb_pattern_entry(rr_graph, wire, pin)] == 0) ? 1 : 0;
        num_far_end_taps_on_short_wires += (is_far_end_only && rr_graph.node_length(wire) != kSegLength) ? 1 : 0;
        if (rr_graph.node_direction(wire) == Direction::DEC) {
            fanins[pin].num_dec++;
        } else {
            fanins[pin].num_inc++;
        }
    }
    CHECK(num_excluded_taps == 0);
    CHECK(num_far_end_taps_on_short_wires == 0);

    int num_checked_pins = 0;
    int num_wrong_pins = 0;
    for (RRNodeId pin : rr_graph.nodes()) {
        if (rr_graph.node_type(pin) != e_rr_type::IPIN) {
            continue;
        }
        const int x = rr_graph.node_xlow(pin);
        const int y = rr_graph.node_ylow(pin);
        t_physical_tile_type_ptr type = device_ctx.grid.get_physical_type({x, y, rr_graph.node_layer_low(pin)});
        if (type->name != "clb" || block_type_pin_index_to_name(type, rr_graph.node_pin_num(pin), false).find(".I[") == std::string::npos) {
            continue;
        }

        // Each clb.I pin is on a single side: find the ends of the channel next to it
        const std::vector<e_side> sides = rr_graph.node_sides(pin);
        REQUIRE(sides.size() == 1);
        const bool is_chanx = (sides[0] == TOP || sides[0] == BOTTOM);
        const int pos = is_chanx ? x : y;
        int first_pos = 1;
        int last_pos = (is_chanx ? kGridWidth : kGridHeight) - 2;
        if (is_chanx && cut_x >= 0) {
            if (pos <= cut_x) {
                last_pos = cut_x;
            } else {
                first_pos = cut_x + 1;
            }
        }

        // The y-directed channel next to a vertical cut belongs to the tiles on its left, so the
        // pins on its right are disconnected from it
        if (cut_x >= 0 && sides[0] == LEFT && x == cut_x + 1) {
            num_checked_pins++;
            num_wrong_pins += (fanins[pin] == t_fanin()) ? 0 : 1;
            continue;
        }

        const bool is_far_from_first = pos - first_pos >= kSegLength - 1;
        const bool is_far_from_last = last_pos - pos >= kSegLength - 1;
        if (is_far_end_only) {
            t_fanin expected_here;
            expected_here.num_inc = is_far_from_first ? expected.num_inc : 0;
            expected_here.num_dec = is_far_from_last ? expected.num_dec : 0;
            num_checked_pins++;
            num_wrong_pins += (fanins[pin] == expected_here) ? 0 : 1;
        } else if (is_far_from_first && is_far_from_last) {
            num_checked_pins++;
            num_wrong_pins += (fanins[pin] == expected) ? 0 : 1;
        }
    }
    CHECK(num_checked_pins > 0);
    CHECK(num_wrong_pins == 0);
}

/// @brief Returns the (OPIN, wire) pairs of all output connections in the current RR graph.
std::set<std::pair<RRNodeId, RRNodeId>> find_output_connections() {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    std::set<std::pair<RRNodeId, RRNodeId>> connections;
    for (RRNodeId pin : rr_graph.nodes()) {
        if (rr_graph.node_type(pin) != e_rr_type::OPIN) {
            continue;
        }
        for (RREdgeId edge : rr_graph.edge_range(pin)) {
            const RRNodeId sink = rr_graph.edge_sink_node(edge);
            if (is_chanxy(rr_graph.node_type(sink))) {
                connections.insert({pin, sink});
            }
        }
    }
    return connections;
}

/// @brief Reads an architecture with the given segments and returns its first segment.
t_segment_inf parse_segment(const std::string& segments) {
    t_arch_variant variant;
    variant.segments = segments;
    write_arch_variant(variant);

    t_arch arch = t_arch();
    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;
    xml_read_arch(kTmpArchFile, /*timing_enabled=*/false, &arch, physical_tile_types, logical_block_types,
                  /*device_model_warnings=*/false);
    const t_segment_inf segment = arch.Segments.at(0);

    free_type_descriptors(logical_block_types);
    free_type_descriptors(physical_tile_types);
    free_arch(&arch);
    std::remove(kTmpArchFile);
    return segment;
}

/// @brief Returns the message of the architecture error raised by the given segments, or an empty string.
std::string parse_error_message(const std::string& segments) {
    std::string message;
    try {
        parse_segment(segments);
    } catch (const ArchFpgaError& error) {
        message = error.what();
    }
    std::remove(kTmpArchFile);
    return message;
}

TEST_CASE("cb_in_out_parse_valid", "[vpr][cb_in_out]") {
    const std::vector<bool> full = {true, true, true, true};

    SECTION("No <cb>") {
        const t_segment_inf segment = parse_segment(unidir_segment(""));
        CHECK(segment.cb_in == full);
        CHECK(segment.cb_out == full);
        CHECK_FALSE(segment.has_separate_cb_out);
    }
    SECTION("One <cb> for all pins") {
        const t_segment_inf segment = parse_segment(unidir_segment("<cb type=\"pattern\">1 0 0 1</cb>"));
        CHECK(segment.cb_in == std::vector<bool>{true, false, false, true});
        CHECK(segment.cb_out == segment.cb_in);
        CHECK_FALSE(segment.has_separate_cb_out);
    }
    SECTION("Only an input pattern") {
        const t_segment_inf segment = parse_segment(unidir_segment("<cb type=\"pattern\" pins=\"in\">0 0 0 1</cb>"));
        CHECK(segment.cb_in == std::vector<bool>{false, false, false, true});
        CHECK(segment.cb_out == full);
        CHECK_FALSE(segment.has_separate_cb_out);
    }
    SECTION("Only an output pattern") {
        const t_segment_inf segment = parse_segment(unidir_segment("<cb type=\"pattern\" pins=\"out\">1 0 0 0</cb>"));
        CHECK(segment.cb_in == full);
        CHECK(segment.cb_out == std::vector<bool>{true, false, false, false});
        CHECK(segment.has_separate_cb_out);
    }
    SECTION("Both patterns, in any order") {
        const t_segment_inf segment = parse_segment(unidir_segment("<cb type=\"pattern\" pins=\"out\">1 0 0 0</cb><cb type=\"pattern\" pins=\"in\">0 0 0 1</cb>"));
        CHECK(segment.cb_in == std::vector<bool>{false, false, false, true});
        CHECK(segment.cb_out == std::vector<bool>{true, false, false, false});
    }
    SECTION("No input connections") {
        const t_segment_inf segment = parse_segment(unidir_segment("<cb type=\"pattern\" pins=\"in\">0 0 0 0</cb>"));
        CHECK(segment.cb_in == std::vector<bool>(kSegLength, false));
    }
    SECTION("Output connections along a bidirectional segment") {
        const t_segment_inf segment = parse_segment(bidir_segment("<cb type=\"pattern\" pins=\"out\">0 1 1 0</cb>"));
        CHECK(segment.cb_out == std::vector<bool>{false, true, true, false});
    }
}

TEST_CASE("cb_in_out_parse_invalid", "[vpr][cb_in_out]") {
    const std::string shared_cb = "<cb type=\"pattern\">1 1 1 1</cb>";
    const std::string in_cb = "<cb type=\"pattern\" pins=\"in\">0 0 0 1</cb>";
    const std::string out_cb = "<cb type=\"pattern\" pins=\"out\">1 0 0 0</cb>";

    SECTION("Repeated patterns") {
        for (const std::string& cb : {shared_cb, in_cb, out_cb}) {
            CHECK_THAT(parse_error_message(unidir_segment(cb + cb)), ContainsSubstring("more than one <cb> for the same pins"));
        }
    }
    SECTION("A pattern for all pins together with a separate one") {
        CHECK_THAT(parse_error_message(unidir_segment(shared_cb + in_cb)), ContainsSubstring("which applies to all pins"));
        CHECK_THAT(parse_error_message(unidir_segment(out_cb + shared_cb)), ContainsSubstring("which applies to all pins"));
    }
    SECTION("Unknown pins") {
        CHECK_THAT(parse_error_message(unidir_segment("<cb type=\"pattern\" pins=\"both\">1 1 1 1</cb>")), ContainsSubstring("Invalid `pins` attribute 'both'"));
        CHECK_THAT(parse_error_message(unidir_segment("<cb type=\"pattern\" pins=\"\">1 1 1 1</cb>")), ContainsSubstring("Invalid `pins` attribute ''"));
    }
    SECTION("Output connections after the start of a unidirectional segment") {
        CHECK_THAT(parse_error_message(unidir_segment("<cb type=\"pattern\" pins=\"out\">1 0 0 1</cb>")), ContainsSubstring("only driven at their start"));
    }
}

TEST_CASE("cb_in_out_unidir_rr_graph", "[vpr][cb_in_out]") {
    const std::string far_end_cbs = "<cb type=\"pattern\" pins=\"in\">0 0 0 1</cb><cb type=\"pattern\" pins=\"out\">1 0 0 0</cb>";
    t_arch_variant variant;
    variant.segments = unidir_segment(far_end_cbs);

    SECTION("Tapped at the far end only") {
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}); }).empty());
    }
    SECTION("Fractional Fc_in is a fraction of all tracks of the segment") {
        variant.clb_fc = "in_type=\"frac\" in_val=\"0.15\" out_type=\"frac\" out_val=\"0.25\"";
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}); }).empty());
    }
    SECTION("Other partial patterns") {
        variant.segments = unidir_segment("<cb type=\"pattern\">1 0 0 1</cb>");
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({1, 0, 0, 1}, {12, 12}); }).empty());
        variant.segments = unidir_segment("<cb type=\"pattern\" pins=\"in\">1 0 1 0</cb>");
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({1, 0, 1, 0}, {12, 12}); }).empty());
    }
    SECTION("Channel width which is not a multiple of twice the segment length") {
        // 54 wires per direction, so 13 or 14 of them end at each location
        CHECK(build_rr_graph_and_check(variant, 108, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}); }).empty());
    }
    SECTION("Requests above the number of eligible wires are clipped") {
        // 80 wires per direction, so 20 of them end at each location
        variant.clb_fc = "in_type=\"abs\" in_val=\"60\" out_type=\"frac\" out_val=\"0.25\"";
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {20, 20}); }).empty());
    }
    SECTION("Tile with a width and height above 1") {
        variant.clb_size = "width=\"2\" height=\"2\"";
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}); }).empty());
    }
    SECTION("Interposer cut") {
        variant.extra_layout = "<interposer_cut x=\"8\"/>";
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}, /*cut_x=*/8); }).empty());
    }
    SECTION("Together with a fully populated segment of another length") {
        // Half of the 320 tracks are of each type
        const std::string full_segment = "<segment name=\"L2\" freq=\"1.0\" length=\"2\" type=\"unidir\" Rmetal=\"0\" Cmetal=\"0\">"
                                         "<mux name=\"0\"/><sb type=\"pattern\">1 1 1</sb><cb type=\"pattern\">1 1</cb></segment>";
        std::vector<std::pair<RRNodeId, RRNodeId>> full_segment_connections;
        variant.segments = unidir_segment(far_end_cbs) + full_segment;
        CHECK(build_rr_graph_and_check(variant, 320, [&] {
                  check_ipin_fanin({0, 0, 0, 1}, {12, 12});
                  full_segment_connections = find_input_connections(/*iseg=*/1);
              }).empty());
        CHECK_FALSE(full_segment_connections.empty());

        // The connections of the fully populated segment do not depend on the pattern of the other one.
        // The nodes are the same in both graphs, so they can be compared directly.
        variant.segments = unidir_segment("<cb type=\"pattern\">1 1 1 1</cb>") + full_segment;
        CHECK(build_rr_graph_and_check(variant, 320, [&] { CHECK(find_input_connections(/*iseg=*/1) == full_segment_connections); }).empty());
    }
    SECTION("Two segments of the same length with different patterns") {
        // Half of the 320 tracks are of each type
        variant.segments = unidir_segment(far_end_cbs) + unidir_segment("<cb type=\"pattern\" pins=\"in\">1 0 1 0</cb>", "L4b");
        CHECK(build_rr_graph_and_check(variant, 320, [] {
                  check_ipin_fanin({0, 0, 0, 1}, {12, 12}, /*cut_x=*/-1, /*iseg=*/0);
                  check_ipin_fanin({1, 0, 1, 0}, {12, 12}, /*cut_x=*/-1, /*iseg=*/1);
              }).empty());
    }
    SECTION("No input taps") {
        variant.segments = unidir_segment("<cb type=\"pattern\" pins=\"in\">0 0 0 0</cb>");
        CHECK(build_rr_graph_and_check(variant, 160, [] { CHECK(find_input_connections(/*iseg=*/0).empty()); }).empty());
    }
    SECTION("EMPTY tile inside the device") {
        variant.extra_layout = "<single type=\"EMPTY\" x=\"7\" y=\"7\" priority=\"200\"/>";
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}); }).empty());
    }
    SECTION("Wide tile at the device edge") {
        // Only the pins on the right side of this tile have nodes
        variant.clb_size = "width=\"2\" height=\"2\"";
        variant.extra_layout = "<region type=\"clb\" startx=\"0\" endx=\"1\" starty=\"5\" endy=\"8\" priority=\"200\"/>";
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {12, 12}); }).empty());
    }
    SECTION("Pins at several locations next to the same channel") {
        // The clb.I pins are on both sides of the channel inside the tile, and at both heights of its left side
        variant.segments = unidir_segment("<cb type=\"pattern\" pins=\"in\">1 0 1 1</cb>");
        variant.clb_fc = "in_type=\"abs\" in_val=\"80\" out_type=\"frac\" out_val=\"0.25\"";
        variant.pin_locations = "<pinlocations pattern=\"custom\">"
                                "<loc side=\"top\" yoffset=\"0\">clb.I</loc><loc side=\"bottom\" yoffset=\"1\">clb.I</loc>"
                                "<loc side=\"left\" yoffset=\"0\">clb.I</loc><loc side=\"left\" yoffset=\"1\">clb.I</loc>"
                                "<loc side=\"right\" yoffset=\"0\">clb.O clb.cout clb.clk</loc><loc side=\"bottom\" yoffset=\"0\">clb.cin</loc>"
                                "</pinlocations>";
        auto check_no_duplicates = [] {
            const std::vector<std::pair<RRNodeId, RRNodeId>> connections = find_input_connections(/*iseg=*/0);
            CHECK_FALSE(connections.empty());
            CHECK(std::adjacent_find(connections.begin(), connections.end()) == connections.end());
        };
        CHECK(build_rr_graph_and_check(variant, 160, check_no_duplicates).empty());
    }
}

TEST_CASE("cb_in_out_unidir_output_connections", "[vpr][cb_in_out]") {
    std::set<std::pair<RRNodeId, RRNodeId>> full_connections;
    std::set<std::pair<RRNodeId, RRNodeId>> connections;

    t_arch_variant variant;
    variant.segments = unidir_segment("<cb type=\"pattern\">1 1 1 1</cb>");
    REQUIRE(build_rr_graph_and_check(variant, 160, [&] { full_connections = find_output_connections(); }).empty());
    REQUIRE_FALSE(full_connections.empty());

    // Unidirectional wires are driven at their start, so only the first entry matters. The nodes
    // are the same in all these graphs, so they can be compared directly.
    for (const char* cbs : {"<cb type=\"pattern\" pins=\"in\">0 0 0 1</cb><cb type=\"pattern\" pins=\"out\">1 0 0 0</cb>",
                            "<cb type=\"pattern\" pins=\"in\">0 0 0 1</cb>",
                            "<cb type=\"pattern\">1 0 0 1</cb>"}) {
        variant.segments = unidir_segment(cbs);
        REQUIRE(build_rr_graph_and_check(variant, 160, [&] { connections = find_output_connections(); }).empty());
        CHECK(connections == full_connections);
    }

    // No output connections if the first entry is 0
    variant.segments = unidir_segment("<cb type=\"pattern\" pins=\"out\">0 0 0 0</cb>");
    REQUIRE(build_rr_graph_and_check(variant, 160, [&] { connections = find_output_connections(); }).empty());
    CHECK(connections.empty());
}

TEST_CASE("cb_in_out_bidir_rr_graph", "[vpr][cb_in_out]") {
    t_arch_variant variant;

    SECTION("Input pattern") {
        variant.segments = bidir_segment("<cb type=\"pattern\" pins=\"in\">0 0 0 1</cb>");
        CHECK(build_rr_graph_and_check(variant, 160, [] { check_ipin_fanin({0, 0, 0, 1}, {24, 0}); }).empty());
    }
    SECTION("Output pattern") {
        variant.segments = bidir_segment("<cb type=\"pattern\" pins=\"out\">0 1 0 0</cb>");
        auto check_outputs = [] {
            const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
            const std::set<std::pair<RRNodeId, RRNodeId>> connections = find_output_connections();
            CHECK_FALSE(connections.empty());
            CHECK(std::all_of(connections.begin(), connections.end(), [&](const std::pair<RRNodeId, RRNodeId>& connection) {
                return cb_pattern_entry(rr_graph, connection.second, connection.first) == 1;
            }));
            // The input pins still use the full pattern
            check_ipin_fanin({1, 1, 1, 1}, {24, 0});
        };
        CHECK(build_rr_graph_and_check(variant, 160, check_outputs).empty());
    }
}

TEST_CASE("cb_in_out_tileable_rr_graph", "[vpr][cb_in_out]") {
    t_arch_variant variant;
    variant.tileable = true;

    SECTION("A separate output pattern is an error") {
        variant.segments = unidir_segment("<cb type=\"pattern\" pins=\"out\">1 0 0 0</cb>");
        CHECK_THAT(build_rr_graph_and_check(variant, 160, [] {}), ContainsSubstring("not supported by the tileable"));
    }
    SECTION("A pattern shared by all pins is accepted") {
        variant.segments = unidir_segment("<cb type=\"pattern\">1 0 0 1</cb>");
        CHECK(build_rr_graph_and_check(variant, 160, [] {}).empty());
    }
    SECTION("An input pattern is accepted") {
        variant.segments = unidir_segment("<cb type=\"pattern\" pins=\"in\">1 0 0 1</cb>");
        CHECK(build_rr_graph_and_check(variant, 160, [] { CHECK_FALSE(find_input_connections(/*iseg=*/0).empty()); }).empty());
    }
}

} // namespace

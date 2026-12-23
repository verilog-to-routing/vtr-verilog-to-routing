/**
 * @file
 * @brief Unit tests for the filter attribute of the <from> and <to> tags of <wireconn>: switch
 *        block edges in the RR graph and architecture errors.
 *
 * The tests use test_direct_cut_arch.xml (one unidirectional L4 segment, 10x26 fixed layout
 * 'no_cut') with its switch block replaced by a custom one.
 */

#include "catch2/catch_test_macros.hpp"
#include "catch2/matchers/catch_matchers_string.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "arch_error.h"
#include "arch_util.h"
#include "globals.h"
#include "read_xml_arch_file.h"
#include "vpr_api.h"
#include "vpr_error.h"

namespace {

using Catch::Matchers::ContainsSubstring;

constexpr const char kArchFile[] = "test_direct_cut_arch.xml";
constexpr const char kCircuitFile[] = "test_direct_cut_chain.blif";
constexpr const char kTmpArchFile[] = "test_sb_wire_filter_tmp_arch.xml";

/// @brief A switch block edge: (index in source set, index in destination set), both before filtering.
using t_sb_edge = std::pair<int, int>;

/**
 * @brief Clears the netlist state that vpr_free_all() keeps in the global context, so that
 *        flows run by different tests do not see each other's netlists.
 */
void reset_netlist_contexts() {
    g_vpr_ctx.mutable_atom().mutable_netlist() = AtomNetlist();
    g_vpr_ctx.mutable_atom().mutable_lookup() = AtomLookup();
    g_vpr_ctx.mutable_clustering().atoms_lookup.clear();
}

/**
 * @brief Writes a copy of the test architecture to kTmpArchFile with a custom switch block that
 *        connects left to right with formula "t", using the given <wireconn>. `extra_tags` is
 *        added at the end of the <architecture>.
 */
void write_arch_variant(const std::string& wireconn, const std::string& extra_tags = "") {
    std::ifstream base_file(kArchFile);
    REQUIRE(base_file.good());
    std::stringstream buffer;
    buffer << base_file.rdbuf();
    std::string arch = buffer.str();

    auto replace = [&arch](const std::string& old_text, const std::string& new_text) {
        const size_t pos = arch.find(old_text);
        REQUIRE(pos != std::string::npos);
        arch.replace(pos, old_text.size(), new_text);
    };
    replace("<switch_block type=\"wilton\" fs=\"3\"/>", "<switch_block type=\"custom\"/>");
    replace("<segment freq=", "<segment name=\"L4\" freq=");
    replace("</segmentlist>",
            "</segmentlist><switchblocklist><switchblock name=\"sb\" type=\"unidir\">"
            "<switchblock_location type=\"EVERYWHERE\"/>"
            "<switchfuncs><func type=\"lr\" formula=\"t\"/></switchfuncs>"
                + wireconn + "</switchblock></switchblocklist>");
    replace("</architecture>", extra_tags + "</architecture>");

    std::ofstream out_file(kTmpArchFile);
    out_file << arch;
}

/// @brief An inline L4 to L4 <wireconn> with the given additional attributes.
std::string inline_wireconn(const std::string& attributes) {
    return "<wireconn from_type=\"L4\" to_type=\"L4\" from_switchpoint=\"0\" to_switchpoint=\"0\" to_order=\"fixed\" " + attributes + "/>";
}

/// @brief A <from> or <to> tag (given by `name`) for the L4 wires at switchpoint 0, with the given additional attributes.
std::string wire_set_tag(const std::string& name, const std::string& attributes = "") {
    return "<" + name + " type=\"L4\" switchpoint=\"0\" " + attributes + "/>";
}

/// @brief A <wireconn> with the given <from> and <to> tags, which uses fixed orders unless `from_order` is given.
std::string multinode_wireconn(const std::string& num_conns, const std::string& tags, const std::string& from_order = "fixed") {
    return "<wireconn num_conns=\"" + num_conns + "\" from_order=\"" + from_order + "\" to_order=\"fixed\">" + tags + "</wireconn>";
}

/**
 * @brief Builds the RR graph with the given <wireconn> and returns the left to right edges of
 *        the switch block at (4, 12), which is away from the device edges.
 */
std::set<t_sb_edge> build_sb_edges(const std::string& wireconn) {
    constexpr int sb_x = 4;
    constexpr int sb_y = 12;

    write_arch_variant(wireconn);

    // Value-initialized: vpr_init does not set every option (e.g. doAP when a stage is given)
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    // --route: with a fixed device and no stage given, the AP flow would build the RR graph later
    const char* argv[] = {"test_vpr", kTmpArchFile, kCircuitFile, "--device", "no_cut", "--route_chan_width", "160", "--route"};
    reset_netlist_contexts();
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
    vpr_create_device(vpr_setup, arch);

    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

    // Wires that end at the left side and start at the right side of the switch block, in track order
    std::vector<RRNodeId> src_wires;
    for (RRNodeId node : rr_graph.node_lookup().find_channel_nodes(0, sb_x, sb_y, e_rr_type::CHANX)) {
        if (rr_graph.node_direction(node) == Direction::INC && rr_graph.node_xhigh(node) == sb_x) {
            src_wires.push_back(node);
        }
    }
    std::vector<RRNodeId> dest_wires;
    for (RRNodeId node : rr_graph.node_lookup().find_channel_nodes(0, sb_x + 1, sb_y, e_rr_type::CHANX)) {
        if (rr_graph.node_direction(node) == Direction::INC && rr_graph.node_xlow(node) == sb_x + 1) {
            dest_wires.push_back(node);
        }
    }
    CHECK(src_wires.size() == 20);
    CHECK(dest_wires.size() == 20);

    std::set<t_sb_edge> sb_edges;
    for (size_t src_idx = 0; src_idx < src_wires.size(); src_idx++) {
        for (RREdgeId edge : rr_graph.edge_range(src_wires[src_idx])) {
            auto dest_iter = std::find(dest_wires.begin(), dest_wires.end(), rr_graph.edge_sink_node(edge));
            if (dest_iter != dest_wires.end()) {
                sb_edges.emplace(src_idx, dest_iter - dest_wires.begin());
            }
        }
    }

    vpr_free_all(arch, vpr_setup);
    reset_netlist_contexts();
    std::remove(kTmpArchFile);
    return sb_edges;
}

/// @brief Reads the architecture with the given <wireconn> and returns the message of the expected architecture error.
std::string arch_error_message(const std::string& wireconn, const std::string& extra_tags = "") {
    write_arch_variant(wireconn, extra_tags);

    t_arch arch = t_arch();
    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;
    std::string message;
    try {
        xml_read_arch(kTmpArchFile, /*timing_enabled=*/false, &arch, physical_tile_types, logical_block_types,
                      /*device_model_warnings=*/false);
    } catch (const ArchFpgaError& error) {
        message = error.what();
    }

    // The architecture may be partly read when the error is thrown
    free_type_descriptors(logical_block_types);
    free_type_descriptors(physical_tile_types);
    free_arch(&arch);
    std::remove(kTmpArchFile);
    return message;
}

/// @brief Builds the RR graph with the given <wireconn> and returns the message of the expected RR graph build error.
std::string rr_graph_error_message(const std::string& wireconn) {
    write_arch_variant(wireconn);

    // Value-initialized: vpr_init does not set every option (e.g. doAP when a stage is given)
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    const char* argv[] = {"test_vpr", kTmpArchFile, kCircuitFile, "--device", "no_cut", "--route_chan_width", "160", "--route"};
    reset_netlist_contexts();
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);

    std::string message;
    try {
        vpr_create_device(vpr_setup, arch);
    } catch (const VprError& error) {
        message = error.what();
    }

    vpr_free_all(arch, vpr_setup);
    reset_netlist_contexts();
    std::remove(kTmpArchFile);
    return message;
}

TEST_CASE("sb_wire_filter_edges", "[vpr][sb_wire_filter]") {
    SECTION("Filter on <from>") {
        // Source wires 1, 2, 5, 6, ..., 18 are kept, and drive destination wires 0 to 9 in order
        const std::set<t_sb_edge> expected_edges = {{1, 0}, {2, 1}, {5, 2}, {6, 3}, {9, 4}, {10, 5}, {13, 6}, {14, 7}, {17, 8}, {18, 9}};
        CHECK(build_sb_edges(multinode_wireconn("from", wire_set_tag("from", "filter=\"t%4==1 || t%4==2\"") + wire_set_tag("to"))) == expected_edges);
    }
    SECTION("Filter on <to>") {
        // Source wires 0 to 9 drive the odd destination wires in order
        const std::set<t_sb_edge> expected_edges = {{0, 1}, {1, 3}, {2, 5}, {3, 7}, {4, 9}, {5, 11}, {6, 13}, {7, 15}, {8, 17}, {9, 19}};
        CHECK(build_sb_edges(multinode_wireconn("to", wire_set_tag("from") + wire_set_tag("to", "filter=\"t%2==1\""))) == expected_edges);
    }
    SECTION("W is the number of wires of the tag itself") {
        // The first 10 source wires drive the first 5 destination wires, wrapping around
        const std::set<t_sb_edge> expected_edges = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 0}, {6, 1}, {7, 2}, {8, 3}, {9, 4}};
        CHECK(build_sb_edges(multinode_wireconn("from", wire_set_tag("from", "filter=\"t &lt; (W/2)\"") + wire_set_tag("to", "filter=\"t &lt; (W/4)\""))) == expected_edges);
    }
    SECTION("Arithmetic is evaluated before comparisons") {
        // Only the last source wire is kept
        const std::set<t_sb_edge> expected_edges = {{19, 0}};
        CHECK(build_sb_edges(multinode_wireconn("from", wire_set_tag("from", "filter=\"t==W-1\"") + wire_set_tag("to"))) == expected_edges);
    }
    SECTION("Each <from> has its own filter and indices") {
        const std::set<t_sb_edge> expected_edges = {{3, 0}, {0, 1}, {1, 2}};
        CHECK(build_sb_edges(multinode_wireconn("from", wire_set_tag("from", "filter=\"t==3\"") + wire_set_tag("from", "filter=\"t &lt; 2\"") + wire_set_tag("to")))
              == expected_edges);
    }
    SECTION("Shuffled from_order") {
        // The filter is applied before shuffling: the kept wires are known, but not which destination each one drives
        std::set<int> src_indices;
        std::set<int> dest_indices;
        for (const auto& [src_idx, dest_idx] : build_sb_edges(multinode_wireconn("from", wire_set_tag("from", "filter=\"t%4==1\"") + wire_set_tag("to"), "shuffled"))) {
            src_indices.insert(src_idx);
            dest_indices.insert(dest_idx);
        }
        CHECK(src_indices == std::set<int>{1, 5, 9, 13, 17});
        CHECK(dest_indices == std::set<int>{0, 1, 2, 3, 4});
    }
    SECTION("Filter that keeps every wire") {
        std::set<t_sb_edge> unfiltered_edges = build_sb_edges(inline_wireconn("num_conns=\"from\" from_order=\"fixed\""));
        CHECK(unfiltered_edges.size() == 20);
        CHECK(build_sb_edges(multinode_wireconn("from", wire_set_tag("from", "filter=\"1\"") + wire_set_tag("to", "filter=\"1\""))) == unfiltered_edges);
    }
    SECTION("Filter on <from> that keeps no wire") {
        CHECK(build_sb_edges(multinode_wireconn("to", wire_set_tag("from", "filter=\"0\"") + wire_set_tag("to"))).empty());
    }
    SECTION("Filter on <to> that keeps no wire") {
        CHECK(build_sb_edges(multinode_wireconn("from", wire_set_tag("from") + wire_set_tag("to", "filter=\"0\""))).empty());
    }
}

TEST_CASE("sb_wire_filter_errors", "[vpr][sb_wire_filter]") {
    SECTION("Filter on <from> that cannot be evaluated") {
        // 'i' is not a variable of the filter: reported when the RR graph is built
        std::string message = rr_graph_error_message(multinode_wireconn("from", wire_set_tag("from", "filter=\"i%2\"") + wire_set_tag("to")));
        CHECK_THAT(message, ContainsSubstring("Could not evaluate the filter \"i%2\" of a switch block <from> (t=0, W="));
        CHECK_THAT(message, ContainsSubstring("No value found for variable 'i'"));
    }
    SECTION("Filter on <to> with a modulo by zero") {
        std::string message = rr_graph_error_message(multinode_wireconn("from", wire_set_tag("from") + wire_set_tag("to", "filter=\"t%(W-W)\"")));
        CHECK_THAT(message, ContainsSubstring("Could not evaluate the filter \"t%(W-W)\" of a switch block <to> (t=0, W="));
        CHECK_THAT(message, ContainsSubstring("modulo by zero"));
    }
    SECTION("Filter that makes num_conns negative") {
        // Only one source wire is kept, so from-2 is -1
        CHECK_THAT(rr_graph_error_message(multinode_wireconn("from-2", wire_set_tag("from", "filter=\"t==0\"") + wire_set_tag("to"))),
                   ContainsSubstring("num_conns \"from-2\" of a switch block wireconn is negative (-1) with from=1"));
    }
    SECTION("Empty filter") {
        CHECK_THAT(arch_error_message(multinode_wireconn("from", wire_set_tag("from", "filter=\"\"") + wire_set_tag("to"))),
                   ContainsSubstring("filter of <from> must not be empty"));
    }
    SECTION("Whitespace-only filter") {
        CHECK_THAT(arch_error_message(multinode_wireconn("from", wire_set_tag("from") + wire_set_tag("to", "filter=\"  \""))),
                   ContainsSubstring("filter of <to> must not be empty"));
    }
    SECTION("Filter on an inline wireconn") {
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\" filter=\"1\"")), ContainsSubstring("filter"));
    }
    SECTION("Unknown attribute in a wireconn with <from> and <to> children") {
        CHECK_THAT(arch_error_message("<wireconn num_conns=\"from\" from_mask=\"t%4==1\">" + wire_set_tag("from") + wire_set_tag("to") + "</wireconn>"),
                   ContainsSubstring("from_mask"));
    }
    SECTION("Scatter-gather wireconn") {
        // The <sg_link_list> is parsed before <gather>, so it must be valid for the filter error to be reached
        const std::string scatter_gather_list = "<scatter_gather_list><sg_pattern name=\"sg\" type=\"unidir\">"
                                                "<sg_link_list><sg_link name=\"link\" x_offset=\"1\" seg_type=\"L4\"/></sg_link_list>"
                                                "<gather><wireconn num_conns=\"1\" from_order=\"fixed\" side=\"l\">"
                                                + wire_set_tag("from", "filter=\"1\"") + "</wireconn></gather></sg_pattern></scatter_gather_list>";
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\""), scatter_gather_list),
                   ContainsSubstring("filter is not supported in scatter-gather patterns"));
    }
}

} // namespace

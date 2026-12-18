/**
 * @file
 * @brief Unit tests for the from_filter attribute of <wireconn>: switch block edges in the
 *        RR graph and architecture errors.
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
constexpr const char kTmpArchFile[] = "test_sb_from_filter_tmp_arch.xml";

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

TEST_CASE("sb_from_filter_edges", "[vpr][sb_from_filter]") {
    // Source wires 1, 2, 5, 6, ..., 18 are kept, and drive destination wires 0 to 9 in order
    const std::set<t_sb_edge> filtered_edges = {{1, 0}, {2, 1}, {5, 2}, {6, 3}, {9, 4}, {10, 5}, {13, 6}, {14, 7}, {17, 8}, {18, 9}};

    SECTION("Inline wireconn") {
        CHECK(build_sb_edges(inline_wireconn("num_conns=\"from\" from_order=\"fixed\" from_filter=\"t%4==1 || t%4==2\"")) == filtered_edges);
    }
    SECTION("Wireconn with <from> and <to> children") {
        CHECK(build_sb_edges("<wireconn num_conns=\"from\" from_order=\"fixed\" to_order=\"fixed\" from_filter=\"t%4==1 || t%4==2\">"
                             "<from type=\"L4\" switchpoint=\"0\"/><to type=\"L4\" switchpoint=\"0\"/></wireconn>")
              == filtered_edges);
    }
    SECTION("Filter that keeps every wire") {
        std::set<t_sb_edge> unfiltered_edges = build_sb_edges(inline_wireconn("num_conns=\"from\" from_order=\"fixed\""));
        CHECK(unfiltered_edges.size() == 20);
        CHECK(build_sb_edges(inline_wireconn("num_conns=\"from\" from_order=\"fixed\" from_filter=\"1\"")) == unfiltered_edges);
    }
    SECTION("Filter that keeps no wire") {
        CHECK(build_sb_edges(inline_wireconn("num_conns=\"to\" from_order=\"fixed\" from_filter=\"0\"")).empty());
    }
}

TEST_CASE("sb_from_filter_errors", "[vpr][sb_from_filter]") {
    SECTION("Default from_order") {
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\" from_filter=\"1\"")),
                   ContainsSubstring("from_filter requires from_order=\"fixed\""));
    }
    SECTION("Shuffled from_order") {
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\" from_order=\"shuffled\" from_filter=\"1\"")),
                   ContainsSubstring("from_filter requires from_order=\"fixed\""));
    }
    SECTION("Filter that cannot be evaluated") {
        // 'i' is not a variable of the filter: reported when the RR graph is built
        std::string message = rr_graph_error_message(inline_wireconn("num_conns=\"from\" from_order=\"fixed\" from_filter=\"i%2\""));
        CHECK_THAT(message, ContainsSubstring("Could not evaluate from_filter \"i%2\" (t=0, W="));
        CHECK_THAT(message, ContainsSubstring("No value found for variable 'i'"));
    }
    SECTION("Filter that makes num_conns negative") {
        // Only one source wire is kept, so from-2 is -1
        CHECK_THAT(rr_graph_error_message(inline_wireconn("num_conns=\"from-2\" from_order=\"fixed\" from_filter=\"t==0\"")),
                   ContainsSubstring("num_conns \"from-2\" of a switch block wireconn is negative (-1) with from=1"));
    }
    SECTION("Filter with a modulo by zero") {
        std::string message = rr_graph_error_message(inline_wireconn("num_conns=\"from\" from_order=\"fixed\" from_filter=\"t%(W-W)\""));
        CHECK_THAT(message, ContainsSubstring("Could not evaluate from_filter \"t%(W-W)\" (t=0, W="));
        CHECK_THAT(message, ContainsSubstring("modulo by zero"));
    }
    SECTION("Empty filter") {
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\" from_order=\"fixed\" from_filter=\"\"")),
                   ContainsSubstring("from_filter must not be empty"));
    }
    SECTION("Whitespace-only filter") {
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\" from_order=\"fixed\" from_filter=\"  \"")),
                   ContainsSubstring("from_filter must not be empty"));
    }
    SECTION("Unknown attribute in a wireconn with <from> and <to> children") {
        CHECK_THAT(arch_error_message("<wireconn num_conns=\"from\" from_order=\"fixed\" to_order=\"fixed\" from_mask=\"t%4==1\">"
                                      "<from type=\"L4\" switchpoint=\"0\"/><to type=\"L4\" switchpoint=\"0\"/></wireconn>"),
                   ContainsSubstring("from_mask"));
    }
    SECTION("Scatter-gather wireconn") {
        const std::string scatter_gather_list = "<scatter_gather_list><sg_pattern name=\"sg\" type=\"unidir\"><gather>"
                                                "<wireconn num_conns=\"1\" from_type=\"L4\" from_switchpoint=\"0\" from_order=\"fixed\" from_filter=\"1\" side=\"l\"/>"
                                                "</gather></sg_pattern></scatter_gather_list>";
        CHECK_THAT(arch_error_message(inline_wireconn("num_conns=\"from\""), scatter_gather_list),
                   ContainsSubstring("from_filter is not supported in scatter-gather patterns"));
    }
}

} // namespace

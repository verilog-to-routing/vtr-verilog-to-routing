/**
 * @file
 * @brief Unit tests for <direct_cut>: architecture parsing, RR graph direct edges,
 *        placement legality and the early check for macros that cannot be placed.
 *
 * test_direct_cut_arch.xml has two-row clb tiles (roots on odd rows 1-23 in its 10x26
 * fixed layouts) and a carry chain direct 'adder_carry' with a y_offset of -2.
 * test_direct_cut_chain.blif packs into one carry chain macro of 3 clb.
 */

#include "catch2/catch_test_macros.hpp"
#include "catch2/matchers/catch_matchers_string.hpp"

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "arch_error.h"
#include "arch_util.h"
#include "globals.h"
#include "move_utils.h"
#include "place_macro.h"
#include "place_util.h"
#include "read_xml_arch_file.h"
#include "verify_placement.h"
#include "vpr_api.h"
#include "vpr_error.h"

namespace {

using Catch::Matchers::ContainsSubstring;

constexpr const char kArchFile[] = "test_direct_cut_arch.xml";
constexpr const char kCircuitFile[] = "test_direct_cut_chain.blif";
constexpr const char kTmpArchFile[] = "test_direct_cut_tmp_arch.xml";

/**
 * @brief Clears the netlist state that vpr_free_all() keeps in the global context (atom
 *        netlist and lookup, cluster -> atoms lookup), so that flows run by different tests
 *        do not see each other's netlists. Called before and after each test that runs VPR.
 */
void reset_netlist_contexts() {
    g_vpr_ctx.mutable_atom().mutable_netlist() = AtomNetlist();
    g_vpr_ctx.mutable_atom().mutable_lookup() = AtomLookup();
    g_vpr_ctx.mutable_clustering().atoms_lookup.clear();
}

/**
 * @brief Writes a copy of the test architecture to kTmpArchFile with its <layout> section
 *        replaced by `layout`, extra <direct>s added to the <directlist>, and optionally
 *        the tileable RR graph enabled.
 */
void write_arch_variant(const std::string& layout, const std::string& extra_directs = "", bool tileable = false) {
    std::ifstream base_file(kArchFile);
    REQUIRE(base_file.good());
    std::stringstream buffer;
    buffer << base_file.rdbuf();
    std::string arch = buffer.str();

    // Search after <architecture>: the header comment also mentions the layout tags
    const size_t layout_begin = arch.find("<layout>", arch.find("<architecture>"));
    const std::string layout_close = "</layout>";
    const size_t layout_end = arch.find(layout_close, layout_begin) + layout_close.size();
    REQUIRE(layout_begin != std::string::npos);
    std::string new_layout = layout;
    if (tileable) {
        new_layout.replace(new_layout.find("<layout>"), std::string("<layout>").size(), "<layout tileable=\"true\">");
    }
    arch.replace(layout_begin, layout_end - layout_begin, new_layout);

    const size_t directlist_end = arch.find("</directlist>");
    REQUIRE(directlist_end != std::string::npos);
    arch.insert(directlist_end, extra_directs);

    std::ofstream out_file(kTmpArchFile);
    out_file << arch;
}

/// @brief The body of a 10x26 fixed layout like those of the test architecture, plus `extra` tags.
std::string fixed_layout(const std::string& name, const std::string& extra) {
    return "<fixed_layout name=\"" + name + "\" width=\"10\" height=\"26\">"
                                            "<perimeter type=\"io\" priority=\"100\"/>"
                                            "<corners type=\"EMPTY\" priority=\"101\"/>"
                                            "<col type=\"clb\" startx=\"1\" starty=\"1\" repeatx=\"1\" priority=\"10\"/>"
           + extra + "</fixed_layout>";
}

/// @brief Reads kTmpArchFile. Throws ArchFpgaError on an architecture error.
void read_tmp_arch(t_arch& arch,
                   std::vector<t_physical_tile_type>& physical_tile_types,
                   std::vector<t_logical_block_type>& logical_block_types) {
    xml_read_arch(kTmpArchFile, /*timing_enabled=*/false, &arch, physical_tile_types, logical_block_types,
                  /*device_model_warnings=*/false);
}

/// @brief Reads kTmpArchFile and returns the error message of the expected architecture error.
std::string arch_error_message() {
    t_arch arch = t_arch();
    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;
    std::string message;
    try {
        read_tmp_arch(arch, physical_tile_types, logical_block_types);
    } catch (const ArchFpgaError& error) {
        message = error.what();
    }
    return message;
}

TEST_CASE("direct_cut_parse_valid", "[vpr][direct_cut]") {
    const std::string extra_direct = "<direct name=\"clb_right\" from_pin=\"clb.O[0:0]\" to_pin=\"clb.I[0:0]\" x_offset=\"1\" y_offset=\"0\" z_offset=\"0\"/>";
    write_arch_variant(
        "<layout>"
        // In <auto_layout>: a y cut with repeat, listing two directs
        "<auto_layout aspect_ratio=\"1.0\">"
        "<perimeter type=\"io\" priority=\"100\"/>"
        "<col type=\"clb\" startx=\"1\" starty=\"1\" repeatx=\"1\" priority=\"10\"/>"
        "<direct_cut directs=\"adder_carry  clb_right\" y=\"8\" repeat=\"H/2\"/>"
        "</auto_layout>"
            // In <fixed_layout>: an x cut with along_* attributes
            + fixed_layout("fixed", "<direct_cut directs=\"clb_right\" x=\"W/2\" along_start=\"2\" along_end=\"5\" along_repeat=\"8\"/>")
            // In a <layer>
            + "<fixed_layout name=\"layered\" width=\"10\" height=\"26\"><layer die=\"0\">"
              "<perimeter type=\"io\" priority=\"100\"/>"
              "<col type=\"clb\" startx=\"1\" starty=\"1\" repeatx=\"1\" priority=\"10\"/>"
              "<direct_cut directs=\"adder_carry\" y=\"4\"/>"
              "</layer></fixed_layout>"
              "</layout>",
        extra_direct);

    t_arch arch = t_arch();
    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;
    read_tmp_arch(arch, physical_tile_types, logical_block_types);

    REQUIRE(arch.directs.size() == 2);
    REQUIRE(arch.grid_layouts.size() == 3);

    const t_direct_cut_inf& auto_cut = arch.grid_layouts[0].layers[0].direct_cuts.at(0);
    CHECK(auto_cut.direct_names == std::vector<std::string>{"adder_carry", "clb_right"});
    CHECK(auto_cut.direct_indices == std::vector<int>{0, 1});
    CHECK(auto_cut.dim == e_interposer_cut_type::HORZ);
    CHECK(auto_cut.loc == "8");
    CHECK(auto_cut.repeat == "H/2");
    CHECK(auto_cut.along_start == "0");
    CHECK(auto_cut.along_end == "W-1");
    CHECK(auto_cut.along_repeat.empty());

    const t_direct_cut_inf& fixed_cut = arch.grid_layouts[1].layers[0].direct_cuts.at(0);
    CHECK(fixed_cut.direct_indices == std::vector<int>{1});
    CHECK(fixed_cut.dim == e_interposer_cut_type::VERT);
    CHECK(fixed_cut.loc == "W/2");
    CHECK(fixed_cut.repeat.empty());
    CHECK(fixed_cut.along_start == "2");
    CHECK(fixed_cut.along_end == "5");
    CHECK(fixed_cut.along_repeat == "8");

    const t_direct_cut_inf& layer_cut = arch.grid_layouts[2].layers[0].direct_cuts.at(0);
    CHECK(layer_cut.direct_indices == std::vector<int>{0});
    CHECK(layer_cut.along_end == "W-1");

    free_type_descriptors(logical_block_types);
    free_type_descriptors(physical_tile_types);
    free_arch(&arch);
    std::remove(kTmpArchFile);
}

TEST_CASE("direct_cut_parse_invalid", "[vpr][direct_cut]") {
    auto layout_with = [](const std::string& cut) {
        return "<layout>" + fixed_layout("fixed", cut) + "</layout>";
    };

    SECTION("Both x and y") {
        write_arch_variant(layout_with("<direct_cut directs=\"adder_carry\" x=\"4\" y=\"4\"/>"));
        CHECK_THAT(arch_error_message(), ContainsSubstring("exactly one of the `x` or `y` attributes"));
    }
    SECTION("Neither x nor y") {
        write_arch_variant(layout_with("<direct_cut directs=\"adder_carry\"/>"));
        CHECK_THAT(arch_error_message(), ContainsSubstring("exactly one of the `x` or `y` attributes"));
    }
    SECTION("Unknown direct name") {
        write_arch_variant(layout_with("<direct_cut directs=\"adder_cary\" y=\"4\"/>"));
        CHECK_THAT(arch_error_message(), ContainsSubstring("refers to direct 'adder_cary', which is not defined"));
    }
    SECTION("Non-positive repeat") {
        write_arch_variant(layout_with("<direct_cut directs=\"adder_carry\" y=\"4\" repeat=\"0\"/>"));
        CHECK_THAT(arch_error_message(), ContainsSubstring("`repeat` attribute of a <direct_cut> must be positive"));
    }
    SECTION("Position outside a fixed-size device") {
        // Valid positions are [0, H-2] = [0, 24]
        write_arch_variant(layout_with("<direct_cut directs=\"adder_carry\" y=\"25\"/>"));
        CHECK_THAT(arch_error_message(), ContainsSubstring("is outside the device"));
    }
    SECTION("Unknown attribute") {
        write_arch_variant(layout_with("<direct_cut directs=\"adder_carry\" y=\"4\" offset=\"1\"/>"));
        CHECK_THAT(arch_error_message(), ContainsSubstring("offset"));
    }
    std::remove(kTmpArchFile);
}

TEST_CASE("direct_cut_through_multi_row_tile", "[vpr][direct_cut]") {
    // The clb tiles cover rows (1, 2), (3, 4), ...: a cut at y=3 lies between rows 3 and 4,
    // inside a clb tile. This is reported when the device grid is built.
    write_arch_variant("<layout>" + fixed_layout("bad", "<direct_cut directs=\"adder_carry\" y=\"3\"/>") + "</layout>");

    // Value-initialized: vpr_init does not set every option (e.g. doAP when a stage is given)
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    const char* argv[] = {"test_vpr", kTmpArchFile, kCircuitFile, "--device", "bad", "--route_chan_width", "40"};
    reset_netlist_contexts();
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);

    std::string message;
    try {
        vpr_create_device_grid(vpr_setup, arch);
    } catch (const ArchFpgaError& error) {
        message = error.what();
    }
    CHECK_THAT(message, ContainsSubstring("passes through tile 'clb'"));

    vpr_free_all(arch, vpr_setup);
    reset_netlist_contexts();
    std::remove(kTmpArchFile);
}

/// @brief A direct edge in the RR graph: (root x, root y) of its driving and receiving tiles.
using t_direct_edge = std::tuple<int, int, int, int>;

/**
 * @brief Builds the device and RR graph of the given layout and returns its direct edges.
 *        Only directs create OPIN -> IPIN edges.
 */
std::set<t_direct_edge> build_direct_edges(const char* arch_file, const char* layout) {
    // Value-initialized: vpr_init does not set every option (e.g. doAP when a stage is given)
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    // --route: with a fixed device and no stage given, the AP flow would build the RR graph later
    const char* argv[] = {"test_vpr", arch_file, kCircuitFile, "--device", layout, "--route_chan_width", "40", "--route"};
    reset_netlist_contexts();
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
    vpr_create_device(vpr_setup, arch);

    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    std::set<t_direct_edge> direct_edges;
    size_t num_direct_edges = 0;
    for (RRNodeId node : rr_graph.nodes()) {
        if (rr_graph.node_type(node) != e_rr_type::OPIN) {
            continue;
        }
        for (RREdgeId edge : rr_graph.edge_range(node)) {
            RRNodeId sink = rr_graph.edge_sink_node(edge);
            if (rr_graph.node_type(sink) != e_rr_type::IPIN) {
                continue;
            }
            t_physical_tile_loc from = device_ctx.grid.get_root_location({rr_graph.node_xlow(node), rr_graph.node_ylow(node), rr_graph.node_layer_low(node)});
            t_physical_tile_loc to = device_ctx.grid.get_root_location({rr_graph.node_xlow(sink), rr_graph.node_ylow(sink), rr_graph.node_layer_low(sink)});
            direct_edges.insert({from.x, from.y, to.x, to.y});
            num_direct_edges++;
        }
    }
    // The carry chain is one bit wide: one edge per link
    CHECK(num_direct_edges == direct_edges.size());

    vpr_free_all(arch, vpr_setup);
    reset_netlist_contexts();
    return direct_edges;
}

/// @brief Checks the direct edges of the uncut and cut (every 8 rows) layouts of an architecture.
void check_rr_graph_direct_edges(const char* arch_file) {
    std::set<t_direct_edge> uncut_edges = build_direct_edges(arch_file, "no_cut");
    std::set<t_direct_edge> cut_edges = build_direct_edges(arch_file, "cut_8");

    // Without cuts: in each of the 8 clb columns, links from every clb root y = 3, 5, ..., 23 to y - 2
    CHECK(uncut_edges.size() == 8 * 11);

    // The cuts between rows 8/9 and 16/17 remove the links 9 -> 7 and 17 -> 15 of every column
    // (the cut between rows 24/25 has no clb above it); every other link is kept.
    std::set<t_direct_edge> removed;
    for (int x = 1; x <= 8; x++) {
        removed.insert({x, 9, x, 7});
        removed.insert({x, 17, x, 15});
    }
    for (const t_direct_edge& edge : uncut_edges) {
        CHECK(cut_edges.count(edge) == (removed.count(edge) ? 0u : 1u));
    }
    CHECK(cut_edges.size() == uncut_edges.size() - removed.size());
}

TEST_CASE("direct_cut_rr_graph", "[vpr][direct_cut]") {
    SECTION("Classic RR graph") {
        check_rr_graph_direct_edges(kArchFile);
    }
    SECTION("Tileable RR graph") {
        std::ifstream base_file(kArchFile);
        std::stringstream buffer;
        buffer << base_file.rdbuf();
        std::string arch = buffer.str();
        const size_t layout_begin = arch.find("<layout>", arch.find("<architecture>"));
        const size_t layout_end = arch.find("</layout>", layout_begin) + std::string("</layout>").size();
        const std::string layout = arch.substr(layout_begin, layout_end - layout_begin);
        write_arch_variant(layout, "", /*tileable=*/true);
        check_rr_graph_direct_edges(kTmpArchFile);
        std::remove(kTmpArchFile);
    }
}

/// @brief A t_pl_macro of num_members clb members linked like a chain of 'adder_carry' (index 0).
t_pl_macro make_chain_macro(size_t num_members) {
    t_pl_macro macro;
    macro.direct_idx = 0;
    for (size_t i = 0; i < num_members; i++) {
        macro.members.push_back({ClusterBlockId(i), t_pl_offset(0, -2 * static_cast<int>(i), 0, 0)});
        if (i > 0) {
            macro.direct_links.push_back({macro.members[i - 1].offset, macro.members[i].offset, 0});
        }
    }
    return macro;
}

TEST_CASE("direct_cut_placement", "[vpr][direct_cut]") {
    // Value-initialized: vpr_init does not set every option (e.g. doAP when a stage is given)
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    const char* argv[] = {"test_vpr", kArchFile, kCircuitFile, "--device", "cut_8", "--pack", "--place"};
    reset_netlist_contexts();
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
    REQUIRE(vpr_flow(vpr_setup, arch));

    const DeviceGrid& grid = g_vpr_ctx.device().grid;
    const ClusteredNetlist& clb_nlist = g_vpr_ctx.clustering().clb_nlist;
    const PlaceMacros& place_macros = *g_vpr_ctx.placement().place_macros;
    BlkLocRegistry& blk_loc_registry = g_vpr_ctx.mutable_placement().mutable_blk_loc_registry();

    // The chain is one macro of 3 clb, linked by 'adder_carry' between consecutive members
    REQUIRE(place_macros.macros().size() == 1);
    const t_pl_macro& macro = place_macros[0];
    REQUIRE(macro.members.size() == 3);
    CHECK(macro.direct_idx == 0);
    CHECK(macro.direct_links.size() == 2);

    // Head positions in column 1: the members are at y, y - 2 and y - 4. The cut between
    // rows 8 and 9 splits the macro if its head is at y = 9 or 11.
    const std::vector<std::pair<int, bool>> head_rows_legal = {{5, true}, {7, true}, {9, false}, {11, false}, {13, true}};

    SECTION("macro_can_be_placed and macro_spans_direct_cut") {
        for (auto [y, legal] : head_rows_legal) {
            t_pl_loc head(1, y, 0, 0);
            CHECK(macro_spans_direct_cut(macro, head, grid) == !legal);
            CHECK(macro_can_be_placed(macro, head, /*check_all_legality=*/false, blk_loc_registry) == legal);
        }
    }

    SECTION("is_legal_swap_to_location") {
        for (auto [y, legal] : head_rows_legal) {
            // Moving the head, or a later member, implies the same head position
            CHECK(is_legal_swap_to_location(macro.members[0].blk_index, t_pl_loc(1, y, 0, 0), blk_loc_registry, place_macros) == legal);
            CHECK(is_legal_swap_to_location(macro.members[2].blk_index, t_pl_loc(1, y - 4, 0, 0), blk_loc_registry, place_macros) == legal);
        }
    }

    SECTION("verify_placement reports a macro placed across a cut") {
        vtr::vector<ClusterBlockId, PartitionRegion> no_constraints(clb_nlist.blocks().size());
        CHECK(verify_placement(blk_loc_registry, place_macros, clb_nlist, grid, no_constraints) == 0);

        // Move the macro by hand to a free column with its head at y = 9, across the cut
        int free_x = -1;
        for (int x = 1; x <= 8 && free_x < 0; x++) {
            bool column_free = true;
            for (int y : {5, 7, 9}) {
                column_free &= !blk_loc_registry.grid_blocks().block_at_location(t_pl_loc(x, y, 0, 0)).is_valid();
            }
            if (column_free) {
                free_x = x;
            }
        }
        REQUIRE(free_x > 0);
        for (const t_pl_macro_member& member : macro.members) {
            t_pl_loc old_loc = blk_loc_registry.block_locs()[member.blk_index].loc;
            blk_loc_registry.mutable_grid_blocks().set_block_at_location(old_loc, ClusterBlockId::INVALID());
        }
        for (const t_pl_macro_member& member : macro.members) {
            blk_loc_registry.set_block_location(member.blk_index, t_pl_loc(free_x, 9, 0, 0) + member.offset);
        }
        CHECK(verify_placement(blk_loc_registry, place_macros, clb_nlist, grid, no_constraints) == 1);
    }

    SECTION("Early check: the longest uncut span is 4 clb") {
        std::vector<t_logical_block_type_ptr> clb_types(5, clb_nlist.block_type(macro.members[0].blk_index));

        t_pl_macro fits = make_chain_macro(4);
        clb_types.resize(4);
        CHECK(max_placeable_macro_members(fits, clb_types, grid) == 4);

        t_pl_macro too_long = make_chain_macro(5);
        clb_types.resize(5, clb_types[0]);
        CHECK(max_placeable_macro_members(too_long, clb_types, grid) == 4);

        // The design's own macro fits, so the check passes
        CHECK_NOTHROW(check_place_macros_fit_device(place_macros, clb_nlist, grid, arch.directs));
    }

    vpr_free_all(arch, vpr_setup);
    reset_netlist_contexts();
}

} // namespace

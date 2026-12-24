/**
 * @file
 * @brief Unit test for the direction of the wires driven by output pins: `out_dir` of <fc> and
 *        <default_fc>, and `dir` of <fc_override>.
 *
 * Big picture
 * -----------
 * By default, an output pin drives unidirectional wires in pairs of one increasing (INC) and one decreasing
 * (DEC) wire. With `inc` or `dec`, it only drives wires in that direction. With `alternate`, each pin drives
 * one direction, and the directions alternate between the pins that a port has on each side of the tile.
 *
 * Test strategy
 * -------------
 * The test goes from the architecture file to the RR graph: it writes an architecture that uses the feature,
 * builds its RR graph, and compares the number of INC and DEC wires driven by each output pin of three tiles
 * with values worked out by hand. One architecture covers all the cases, since each port tests different ones:
 *
 *   Port     | Direction                      | Fc        | What it tests
 *   ---------|--------------------------------|-----------|------------------------------------------------------
 *   clb.O    | alternate, inherited from <fc> | frac 0.05 | Pins are ordered by position before bit index; a pin
 *            | by an override without `dir`   |           | at two positions of a side has one direction there;
 *            |                                |           | the fraction is of all the tracks (0.05 * 40 = 2 wires)
 *   clb.cout | dec, from an override          | abs 8     | Fc is clipped to the 5 DEC wires that start at the pin
 *   io.inpad | alternate, from <default_fc>   | abs 1     | Odd Fc; the 3 instances of the io form one sequence
 *
 * The test also checks that connections are spread evenly: among the wires that start at the same position in the
 * same direction, the numbers of output pins that drive each wire differ by at most 1. This requires a separate
 * round-robin counter per direction, since INC and DEC wires are not driven in pairs.
 *
 * With `alternate`, the top and right sides start with INC, and the bottom and left sides with DEC. The O pins
 * are on the right and left sides of the clb. The inpad pins are on all sides of the io, but only one side is
 * next to a channel: the top one for ios at the bottom of the device, and the bottom one for ios at the top.
 *
 * The architecture is test_direct_cut_arch.xml with other Fc values and clb pin locations. Its clb is two rows
 * high, and all its wires have length 4: with a channel width of 40 (20 INC and 20 DEC tracks), 20 / 4 = 5 wires
 * start in each direction at every channel position.
 */

#include "catch2/catch_test_macros.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "globals.h"
#include "physical_types_util.h"
#include "vpr_api.h"

namespace {

constexpr const char kBaseArchFile[] = "test_direct_cut_arch.xml";
constexpr const char kCircuitFile[] = "test_direct_cut_chain.blif";
constexpr const char kTmpArchFile[] = "test_fc_out_dir_tmp_arch.xml";

/// @brief Number of wires of each direction that an output pin drives.
struct t_wire_counts {
    int inc = 0;
    int dec = 0;
    bool operator==(const t_wire_counts&) const = default;
};

/// @brief Wires driven by each output pin of a tile, by pin name. Pins that do not drive wires are left out.
using t_num_driven_wires = std::map<std::string, t_wire_counts>;

/// @brief Replaces the first occurrence of a text in the architecture.
void replace_text(std::string& arch, const std::string& old_text, const std::string& new_text) {
    const size_t pos = arch.find(old_text);
    REQUIRE(pos != std::string::npos);
    arch.replace(pos, old_text.size(), new_text);
}

/// @brief Writes the architecture described at the top of this file to kTmpArchFile.
void write_test_arch() {
    std::ifstream base_file(kBaseArchFile);
    REQUIRE(base_file.good());
    std::stringstream buffer;
    buffer << base_file.rdbuf();
    std::string arch = buffer.str();

    // clb.O: the override has no `dir`, so it inherits `alternate` from <fc>
    replace_text(arch,
                 R"(<fc in_type="frac" in_val="0.15" out_type="frac" out_val="0.25">)",
                 R"(<fc in_type="frac" in_val="0.15" out_type="abs" out_val="2" out_dir="alternate">
                    <fc_override port_name="O" fc_type="frac" fc_val="0.05"/>)");
    // clb.cout
    replace_text(arch,
                 R"(<fc_override port_name="cout" fc_type="frac" fc_val="0"/>)",
                 R"(<fc_override port_name="cout" fc_type="abs" fc_val="8" dir="dec"/>)");
    // io.inpad: remove the <fc> of the io, so that it uses <default_fc>
    replace_text(arch, R"(<fc in_type="frac" in_val="1.00" out_type="frac" out_val="0.25"/>)", "");
    replace_text(arch,
                 "</device>",
                 R"(<default_fc in_type="frac" in_val="1.0" out_type="abs" out_val="1" out_dir="alternate"/></device>)");
    // On the right side, the order by position (O[1], O[0]) is not the order by bit index.
    // On the left side, O[2] is at two positions.
    replace_text(arch,
                 R"(<pinlocations pattern="spread"/>)",
                 R"(<pinlocations pattern="custom">
                      <loc side="right" yoffset="0">clb.O[1]</loc>
                      <loc side="right" yoffset="1">clb.O[0]</loc>
                      <loc side="left" yoffset="0">clb.O[2]</loc>
                      <loc side="left" yoffset="1">clb.O[2] clb.O[3]</loc>
                      <loc side="bottom" yoffset="0">clb.cout clb.I clb.cin clb.clk</loc>
                    </pinlocations>)");

    std::ofstream out_file(kTmpArchFile);
    out_file << arch;
}

/// @brief Counts the wires driven by the output pins of the tile with its root at (x, y), from the RR graph.
t_num_driven_wires count_driven_wires(int x, int y) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    const t_physical_tile_loc tile_loc(x, y, 0);

    t_num_driven_wires num_driven_wires;
    for (RRNodeId opin : rr_graph.nodes()) {
        if (rr_graph.node_type(opin) != e_rr_type::OPIN
            || grid.get_root_location({rr_graph.node_xlow(opin), rr_graph.node_ylow(opin), 0}) != tile_loc) {
            continue;
        }

        const std::string pin_name = block_type_pin_index_to_name(grid.get_physical_type(tile_loc), rr_graph.node_pin_num(opin), /*is_flat=*/false);
        for (RREdgeId edge : rr_graph.edge_range(opin)) {
            // Skip the direct connections to input pins: only wires have a direction
            const RRNodeId sink = rr_graph.edge_sink_node(edge);
            const e_rr_type sink_type = rr_graph.node_type(sink);
            if (sink_type != e_rr_type::CHANX && sink_type != e_rr_type::CHANY) {
                continue;
            }

            if (rr_graph.node_direction(sink) == Direction::INC) {
                ++num_driven_wires[pin_name].inc;
            } else {
                ++num_driven_wires[pin_name].dec;
            }
        }
    }
    return num_driven_wires;
}

/// @brief Checks that output pins are spread evenly over the wires that start at the same position in the same direction.
void check_even_spreading() {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

    // Number of output pins that drive each wire
    std::map<RRNodeId, int> num_drivers;
    for (RRNodeId opin : rr_graph.nodes()) {
        if (rr_graph.node_type(opin) == e_rr_type::OPIN) {
            for (RREdgeId edge : rr_graph.edge_range(opin)) {
                ++num_drivers[rr_graph.edge_sink_node(edge)];
            }
        }
    }

    // Group the wires by channel type, direction and start position. INC wires start at their low end, and DEC
    // wires at their high end.
    std::map<std::tuple<e_rr_type, Direction, int, int>, std::vector<int>> num_drivers_per_group;
    for (RRNodeId wire : rr_graph.nodes()) {
        const e_rr_type type = rr_graph.node_type(wire);
        if (type == e_rr_type::CHANX || type == e_rr_type::CHANY) {
            const Direction dir = rr_graph.node_direction(wire);
            const int start_x = (dir == Direction::INC) ? rr_graph.node_xlow(wire) : rr_graph.node_xhigh(wire);
            const int start_y = (dir == Direction::INC) ? rr_graph.node_ylow(wire) : rr_graph.node_yhigh(wire);
            num_drivers_per_group[{type, dir, start_x, start_y}].push_back(num_drivers[wire]);
        }
    }

    for (const auto& [group, counts] : num_drivers_per_group) {
        const auto [min_count, max_count] = std::ranges::minmax(counts);
        CHECK(max_count - min_count <= 1);
    }
}

/// @brief Clears the netlist state that vpr_free_all() keeps in the global context, so that tests do not affect each other.
void reset_netlist_contexts() {
    g_vpr_ctx.mutable_atom().mutable_netlist() = AtomNetlist();
    g_vpr_ctx.mutable_atom().mutable_lookup() = AtomLookup();
    g_vpr_ctx.mutable_clustering().atoms_lookup.clear();
}

TEST_CASE("fc_out_dir_rr_graph", "[vpr][fc_out_dir]") {
    write_test_arch();

    // Build the RR graph. The options are value-initialized since vpr_init does not set all of them.
    t_vpr_setup vpr_setup = t_vpr_setup();
    t_arch arch = t_arch();
    t_options options = t_options();
    const char* argv[] = {"test_vpr", kTmpArchFile, kCircuitFile, "--device", "no_cut", "--route_chan_width", "40", "--route"};
    reset_netlist_contexts();
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
    vpr_create_device(vpr_setup, arch);

    // A clb far from the device edges
    const t_num_driven_wires expected_clb = {
        {"clb.O[1]", {2, 0}}, // Right side, lower row: first of its side
        {"clb.O[0]", {0, 2}}, // Right side, upper row
        {"clb.O[2]", {0, 4}}, // Left side, both rows: first of its side, with 2 wires at each position
        {"clb.O[3]", {2, 0}}, // Left side, upper row
        {"clb.cout[0]", {0, 5}},
    };
    CHECK(count_driven_wires(5, 9) == expected_clb);

    // An io at the bottom of the device, which drives the channel above it from its top side
    const t_num_driven_wires expected_bottom_io = {
        {"io[0].inpad[0]", {1, 0}},
        {"io[1].inpad[0]", {0, 1}},
        {"io[2].inpad[0]", {1, 0}},
    };
    CHECK(count_driven_wires(5, 0) == expected_bottom_io);

    // An io at the top of the device, which drives the channel below it from its bottom side
    const t_num_driven_wires expected_top_io = {
        {"io[0].inpad[0]", {0, 1}},
        {"io[1].inpad[0]", {1, 0}},
        {"io[2].inpad[0]", {0, 1}},
    };
    CHECK(count_driven_wires(5, 25) == expected_top_io);

    check_even_spreading();

    vpr_free_all(arch, vpr_setup);
    reset_netlist_contexts();
    std::remove(kTmpArchFile);
}

} // namespace

#include "catch2/catch_test_macros.hpp"
#include "catch2/matchers/catch_matchers_string.hpp"

#include "read_xml_arch_file.h"
#include "physical_types.h"
#include "scatter_gather_types.h"
#include "globals.h"
#include "physical_types_util.h"
#include "rr_graph_cost.h"
#include "router_lookahead.h"
#include "router_lookahead_constants.h"
#include "router_lookahead_map_utils.h"
#include "connection_router_interface.h"
#include "vpr_api.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

using Catch::Matchers::ContainsSubstring;

static constexpr const char kBaseArchFile[] = "test_read_arch_metadata.xml";
static constexpr const char kLocalSgArchFile[] = "test_local_sg_arch.xml";

// Switches used by the local patterns below, added after the switches of kBaseArchFile
static constexpr const char kLocalSgSwitches[] = R"(
    <switch type="mux" name="local_mux" R="551" Cin=".77e-15" Cout="4e-15" Tdel="40e-12" mux_trans_size="2.630740" buf_size="27.645901"/>
    <switch type="mux" name="local_to_ipin" R="2231.5" Cout="0." Cin="1.47e-15" Tdel="30e-12" mux_trans_size="1.222260" buf_size="auto"/>
  </switchlist>)";

/// A valid two-level local pattern. Tests replace parts of it to check the errors of the parser.
static constexpr const char kValidLocalSg[] = R"(
  <scatter_gather_list>
    <sg_pattern name="l1" type="unidir">
      <gather>
        <wireconn num_conns="4" from_type="L4" from_switchpoint="0,1,2,3" side="rltb"/>
        <pinconn num_conns="2" from_pin="clb.O"/>
      </gather>
      <scatter>
        <wireconn num_conns="2" to_type="L4" to_switchpoint="0" side="rltb"/>
        <pinconn num_conns="2" to_pin="clb.I[9:2]" switch_override="local_to_ipin"/>
      </scatter>
      <sg_link_list>
        <sg_link name="local" mux="local_mux"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" tile="clb" num="W/10" sg_link_name="local"/>
    </sg_pattern>
    <sg_pattern name="l2" type="unidir">
      <gather>
        <sgconn num_conns="3" from_sg="l1"/>
        <sgconn num_conns="1" from_sg="l2" switch_override="0"/>
      </gather>
      <scatter>
        <wireconn num_conns="2" to_type="L4" to_switchpoint="0" side="rltb"/>
      </scatter>
      <sg_link_list>
        <sg_link name="local" mux="local_mux"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" tile="clb" num="4" sg_link_name="local" distribution="shuffle" width_offset="0"/>
    </sg_pattern>
  </scatter_gather_list>
</architecture>)";

/// Replaces the first occurrence of `from` in `str` by `to`. `from` must occur in `str`.
static void replace_first(std::string& str, const std::string& from, const std::string& to) {
    size_t pos = str.find(from);
    REQUIRE(pos != std::string::npos);
    str.replace(pos, from.size(), to);
}

/**
 * @brief Returns the content of kBaseArchFile with the local switches and the given <scatter_gather_list> added.
 *
 * @param sg_list_xml The <scatter_gather_list> tag (or nothing), followed by the closing </architecture> tag.
 */
static std::string arch_xml_with_sg(const std::string& sg_list_xml) {
    std::ifstream base_file(kBaseArchFile);
    std::stringstream buffer;
    buffer << base_file.rdbuf();
    std::string arch_xml = buffer.str();

    replace_first(arch_xml, "\n  </switchlist>", kLocalSgSwitches);

    const std::string arch_end = "\n</architecture>";
    size_t pos = arch_xml.rfind(arch_end);
    REQUIRE(pos != std::string::npos);
    arch_xml.replace(pos, arch_end.size(), sg_list_xml);

    return arch_xml;
}

/**
 * @brief Reads kBaseArchFile with the local switches and the given <scatter_gather_list> added.
 *
 * @param sg_list_xml The <scatter_gather_list> tag, followed by the closing </architecture> tag.
 * @param arch Receives the parsed architecture.
 * @param physical_tile_types Receives the physical tile types of the architecture.
 */
static void read_arch_with_sg(const std::string& sg_list_xml, t_arch& arch, std::vector<t_physical_tile_type>& physical_tile_types) {
    {
        std::ofstream sg_file(kLocalSgArchFile);
        sg_file << arch_xml_with_sg(sg_list_xml);
    }

    std::vector<t_logical_block_type> logical_block_types;
    try {
        xml_read_arch(kLocalSgArchFile, /*timing_enabled=*/false,
                      &arch, physical_tile_types, logical_block_types, /*device_model_warnings=*/true);
    } catch (...) {
        std::remove(kLocalSgArchFile);
        throw;
    }
    std::remove(kLocalSgArchFile);
}

/**
 * @brief Returns kValidLocalSg with its first occurrence of `from` replaced by `to`.
 */
static std::string valid_local_sg_with(const std::string& from, const std::string& to) {
    std::string sg_list_xml = kValidLocalSg;
    size_t pos = sg_list_xml.find(from);
    REQUIRE(pos != std::string::npos);
    sg_list_xml.replace(pos, from.size(), to);
    return sg_list_xml;
}

/// Parses the architecture and checks that the parser fails with a message containing `expected_message`.
static void require_sg_error(const std::string& sg_list_xml, const std::string& expected_message) {
    t_arch arch;
    std::vector<t_physical_tile_type> physical_tile_types;
    REQUIRE_THROWS_WITH(read_arch_with_sg(sg_list_xml, arch, physical_tile_types), ContainsSubstring(expected_message));
}

TEST_CASE("read_arch_local_sg", "[vpr]") {
    SECTION("A valid local pattern is parsed") {
        t_arch arch;
        std::vector<t_physical_tile_type> physical_tile_types;
        read_arch_with_sg(kValidLocalSg, arch, physical_tile_types);

        REQUIRE(arch.scatter_gather_patterns.size() == 2);
        const t_scatter_gather_pattern& l1 = arch.scatter_gather_patterns[0];
        const t_scatter_gather_pattern& l2 = arch.scatter_gather_patterns[1];
        REQUIRE(l1.is_local());
        REQUIRE(l2.is_local());

        // Link: a mux, no segment
        REQUIRE(l1.sg_links.size() == 1);
        REQUIRE(l1.sg_links[0].mux_index.has_value());
        REQUIRE(l1.sg_links[0].seg_type.empty());

        // Gather: a wire specification and a pin specification covering all of clb.O
        REQUIRE(l1.gather_conns.size() == 2);
        REQUIRE(l1.gather_conns[0].kind == e_sg_conn_kind::WIRE);
        REQUIRE(l1.gather_conns[0].wireconn.num_conns_formula == "4");
        const t_sg_conn& gather_pins = l1.gather_conns[1];
        REQUIRE(gather_pins.kind == e_sg_conn_kind::PIN);
        REQUIRE(gather_pins.wireconn.switch_override_indx == DEFAULT_SWITCH);
        const t_physical_tile_type& clb = physical_tile_types[gather_pins.tile_type_index];
        REQUIRE(clb.name == "clb");
        REQUIRE(gather_pins.tile_pins.size() == 20);
        REQUIRE(gather_pins.tile_pins.front() == clb.find_pin("O", 0));
        REQUIRE(gather_pins.tile_pins.back() == clb.find_pin("O", 19));

        // Scatter: a pin range, in increasing pin order, with its switch
        const t_sg_conn& scatter_pins = l1.scatter_conns[1];
        REQUIRE(scatter_pins.kind == e_sg_conn_kind::PIN);
        REQUIRE(scatter_pins.tile_pins.size() == 8);
        REQUIRE(scatter_pins.tile_pins.front() == clb.find_pin("I", 2));
        REQUIRE(scatter_pins.tile_pins.back() == clb.find_pin("I", 9));
        REQUIRE(arch.switches[scatter_pins.wireconn.switch_override_indx].name == "local_to_ipin");

        // Location: tile, default distribution and no offsets
        REQUIRE(l1.sg_locations.size() == 1);
        REQUIRE(l1.sg_locations[0].tile_type_index == clb.index);
        REQUIRE(l1.sg_locations[0].distribution == e_sg_distribution::ROTATE);
        REQUIRE_FALSE(l1.sg_locations[0].width_offset.has_value());
        REQUIRE_FALSE(l1.sg_locations[0].height_offset.has_value());
        REQUIRE(l1.sg_locations[0].num == "W/10");

        // Gather from other local patterns, including itself
        REQUIRE(l2.gather_conns.size() == 2);
        REQUIRE(l2.gather_conns[0].kind == e_sg_conn_kind::SG);
        REQUIRE(l2.gather_conns[0].sg_name == "l1");
        REQUIRE(l2.gather_conns[0].wireconn.switch_override_indx == DEFAULT_SWITCH);
        REQUIRE(l2.gather_conns[1].sg_name == "l2");
        REQUIRE(arch.switches[l2.gather_conns[1].wireconn.switch_override_indx].name == "0");
        REQUIRE(l2.sg_locations[0].distribution == e_sg_distribution::SHUFFLE);
        REQUIRE(l2.sg_locations[0].width_offset == 0);
    }

    SECTION("A local link must not set seg_type") {
        require_sg_error(valid_local_sg_with(R"(<sg_link name="local" mux="local_mux"/>)",
                                             R"(<sg_link name="local" mux="local_mux" seg_type="L4"/>)"),
                         "seg_type");
    }

    SECTION("A pattern cannot mix local and non-local links") {
        require_sg_error(valid_local_sg_with(R"(<sg_link name="local" mux="local_mux"/>)",
                                             R"(<sg_link name="local" mux="local_mux"/><sg_link name="far" x_offset="2" mux="local_mux" seg_type="L4"/>)"),
                         "cannot mix");
    }

    SECTION("A local pattern must be unidirectional") {
        require_sg_error(valid_local_sg_with(R"(<sg_pattern name="l1" type="unidir">)", R"(<sg_pattern name="l1" type="bidir">)"),
                         "unidir");
    }

    SECTION("A local location must name a tile") {
        require_sg_error(valid_local_sg_with(R"(tile="clb" num="W/10")", R"(num="W/10")"),
                         "tile");
    }

    SECTION("An unknown tile is an error") {
        require_sg_error(valid_local_sg_with(R"(tile="clb" num="W/10")", R"(tile="dsp" num="W/10")"),
                         "dsp");
    }

    SECTION("An unknown distribution is an error") {
        require_sg_error(valid_local_sg_with(R"(distribution="shuffle")", R"(distribution="spread")"),
                         "spread");
    }

    SECTION("An offset outside the tile is an error") {
        require_sg_error(valid_local_sg_with(R"(width_offset="0")", R"(width_offset="1")"),
                         "width_offset");
    }

    SECTION("An unknown port is an error") {
        require_sg_error(valid_local_sg_with(R"(from_pin="clb.O")", R"(from_pin="clb.Q")"),
                         "no port named 'Q'");
    }

    SECTION("Gathered pins must be output pins") {
        require_sg_error(valid_local_sg_with(R"(from_pin="clb.O")", R"(from_pin="clb.I")"),
                         "must be an output port");
    }

    SECTION("Scattered pins must be input pins") {
        require_sg_error(valid_local_sg_with(R"(to_pin="clb.I[9:2]")", R"(to_pin="clb.O[9:2]")"),
                         "must be an input port");
    }

    SECTION("A pin range outside the port is an error") {
        require_sg_error(valid_local_sg_with(R"(to_pin="clb.I[9:2]")", R"(to_pin="clb.I[33:2]")"),
                         "outside port");
    }

    SECTION("A pin of a tile without local muxes is an error") {
        require_sg_error(valid_local_sg_with(R"(from_pin="clb.O")", R"(from_pin="io.inpad")"),
                         "none of its <sg_location> tags uses that tile");
    }

    SECTION("Scattered pins need a switch") {
        require_sg_error(valid_local_sg_with(R"( switch_override="local_to_ipin")", ""),
                         "switch_override");
    }

    SECTION("An empty switch name is an error") {
        require_sg_error(valid_local_sg_with(R"(switch_override="local_to_ipin")", R"(switch_override="")"),
                         "must name a switch");
        require_sg_error(valid_local_sg_with(R"(<sgconn num_conns="1" from_sg="l2" switch_override="0"/>)",
                                             R"(<sgconn num_conns="1" from_sg="l2" switch_override=""/>)"),
                         "must name a switch");
    }

    SECTION("num_conns of a local pattern can only use W") {
        // 'from' and 'to' are only defined for non-local patterns
        require_sg_error(valid_local_sg_with(R"(<wireconn num_conns="4" from_type="L4")", R"(<wireconn num_conns="from" from_type="L4")"),
                         "'from' and 'to' are only defined for the num_conns of non-local patterns");
        require_sg_error(valid_local_sg_with(R"(<wireconn num_conns="2" to_type="L4")", R"(<wireconn num_conns="2*to" to_type="L4")"),
                         "Invalid num_conns '2*to' of <wireconn>");
        require_sg_error(valid_local_sg_with(R"(<pinconn num_conns="2" from_pin="clb.O"/>)", R"(<pinconn num_conns="from" from_pin="clb.O"/>)"),
                         "Invalid num_conns 'from' of <pinconn>");
        require_sg_error(valid_local_sg_with(R"(<sgconn num_conns="3" from_sg="l1"/>)", R"(<sgconn num_conns="to" from_sg="l1"/>)"),
                         "Invalid num_conns 'to' of <sgconn>");

        // A formula in W is valid
        t_arch arch;
        std::vector<t_physical_tile_type> physical_tile_types;
        REQUIRE_NOTHROW(read_arch_with_sg(valid_local_sg_with(R"(<wireconn num_conns="4" from_type="L4")", R"(<wireconn num_conns="W/25" from_type="L4")"),
                                          arch, physical_tile_types));
    }

    SECTION("Pattern names must be unique") {
        require_sg_error(valid_local_sg_with(R"(<sg_pattern name="l2" type="unidir">)", R"(<sg_pattern name="l1" type="unidir">)"),
                         "Duplicate scatter-gather pattern name 'l1'");
    }

    SECTION("<sg_link> names must be unique within a pattern") {
        require_sg_error(valid_local_sg_with(R"(<sg_link name="local" mux="local_mux"/>)",
                                             R"(<sg_link name="local" mux="local_mux"/>
        <sg_link name="local" mux="local_mux"/>)"),
                         "Duplicate <sg_link> name 'local'");
    }

    SECTION("Unknown <sg_location> attributes are errors for every type") {
        // An unknown attribute (e.g. a misspelling)
        require_sg_error(valid_local_sg_with(R"(distribution="shuffle")", R"(distribution_mode="shuffle")"),
                         "Unexpected attribute 'distribution_mode'");
        // A coordinate attribute is only allowed with type="XY_SPECIFIED"
        require_sg_error(valid_local_sg_with(R"(num="W/10" sg_link_name="local")", R"(num="W/10" sg_link_name="local" startx="2")"),
                         "Unexpected attribute 'startx'");
    }

    SECTION("<sg_location> must name an <sg_link> of its pattern") {
        require_sg_error(valid_local_sg_with(R"(num="W/10" sg_link_name="local")", R"(num="W/10" sg_link_name="missing")"),
                         "The sg_link_name 'missing' of <sg_location> is not the name of an <sg_link>");
    }

    SECTION("num of a local <sg_location> must be a formula in W") {
        require_sg_error(valid_local_sg_with(R"(num="W/10")", R"(num="from")"),
                         "Invalid num 'from' of <sg_location>");
        require_sg_error(valid_local_sg_with(R"(num="W/10")", R"(num="W/")"),
                         "Invalid num 'W/' of <sg_location>");

        // Whether num is negative depends on W, so it is checked when the RR graph is built, not by the parser
        t_arch arch;
        std::vector<t_physical_tile_type> physical_tile_types;
        REQUIRE_NOTHROW(read_arch_with_sg(valid_local_sg_with(R"(num="W/10")", R"(num="W-150")"), arch, physical_tile_types));
    }

    SECTION("An unknown switch is an error") {
        require_sg_error(valid_local_sg_with(R"(switch_override="local_to_ipin")", R"(switch_override="missing")"),
                         "'missing' is not a valid switch name");
    }

    SECTION("<sgconn> must name a local pattern") {
        require_sg_error(valid_local_sg_with(R"(from_sg="l1")", R"(from_sg="l3")"),
                         "names 'l3'");
    }

    SECTION("<sgconn> is not allowed in <scatter>") {
        require_sg_error(valid_local_sg_with(R"(<wireconn num_conns="2" to_type="L4" to_switchpoint="0" side="rltb"/>
      </scatter>
      <sg_link_list>
        <sg_link name="local" mux="local_mux"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" tile="clb" num="4")",
                                             R"(<sgconn num_conns="1" from_sg="l1"/>
      </scatter>
      <sg_link_list>
        <sg_link name="local" mux="local_mux"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" tile="clb" num="4")"),
                         "sgconn");
    }

    SECTION("A pattern that gathers from itself cannot replicate") {
        require_sg_error(valid_local_sg_with(R"(distribution="shuffle")", R"(distribution="replicate")"),
                         "cannot use distribution 'replicate'");
    }

    SECTION("Local-only tags are not allowed in non-local patterns") {
        require_sg_error(valid_local_sg_with(R"(<sg_link name="local" mux="local_mux"/>)",
                                             R"(<sg_link name="local" x_offset="2" mux="local_mux" seg_type="L4"/>)"),
                         "<pinconn> and <sgconn> are only allowed");
    }
}

/*
 * RR graph tests: build the RR graph of a small fixed grid and check the local muxes.
 */

static constexpr const char kRrArchFile[] = "test_local_sg_rr_graph.xml";

/**
 * Local patterns used by the RR graph tests. With --route_chan_width 100, every clb tile gets:
 * - 4 'l1' muxes (ptc 0-3), each driven by 3 wires and 2 clb.O pins, and driving 2 wires and 2 of the 8 pins
 *   of clb.I[9:2]. With 'rotate', the 4 muxes use all 8 pins of clb.I[9:2] exactly once.
 * - 4 'l2' muxes (ptc 4-7), each driven by 3 'l1' muxes and 1 other 'l2' mux, and driving 1 wire and 1 pin of
 *   clb.I[32:20]. With 'rotate', each 'l1' mux drives exactly 3 'l2' muxes, and the 'l2' muxes form one ring.
 */
static constexpr const char kRrLocalSg[] = R"(
  <scatter_gather_list>
    <sg_pattern name="l1" type="unidir">
      <gather>
        <wireconn num_conns="3" from_type="L4" from_switchpoint="0,1,2,3" side="rltb"/>
        <pinconn num_conns="2" from_pin="clb.O"/>
      </gather>
      <scatter>
        <wireconn num_conns="2" to_type="L4" to_switchpoint="0" side="rltb"/>
        <pinconn num_conns="2" to_pin="clb.I[9:2]" switch_override="local_to_ipin"/>
      </scatter>
      <sg_link_list>
        <sg_link name="local" mux="local_mux"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" tile="clb" num="W/25" sg_link_name="local"/>
    </sg_pattern>
    <sg_pattern name="l2" type="unidir">
      <gather>
        <sgconn num_conns="3" from_sg="l1"/>
        <sgconn num_conns="1" from_sg="l2" switch_override="0"/>
      </gather>
      <scatter>
        <wireconn num_conns="1" to_type="L4" to_switchpoint="0" side="rltb"/>
        <pinconn num_conns="1" to_pin="clb.I[32:20]" switch_override="local_to_ipin"/>
      </scatter>
      <sg_link_list>
        <sg_link name="local" mux="local_mux"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" tile="clb" num="4" sg_link_name="local"/>
    </sg_pattern>
  </scatter_gather_list>
</architecture>)";

static constexpr int kNumL1Muxes = 4;
static constexpr int kNumL2Muxes = 4;

/// An edge of the RR graph, with the name of its switch so that graphs with different switch lists can be compared.
typedef std::tuple<RRNodeId, RRNodeId, std::string> t_named_edge;

/// The parts of an RR graph that the tests check, copied out so that the graph can be freed.
struct t_rr_graph_summary {
    /// Per node: type, layer, xlow, ylow, xhigh, ylow, ptc, capacity, cost index
    std::vector<std::tuple<e_rr_type, int, int, int, int, int, int, int, short>> nodes;
    std::vector<t_named_edge> edges;
    /// [grid location] -> tile type name
    std::map<std::pair<int, int>, std::string> tile_names;
    /// [grid location] -> MUX nodes found by the spatial lookup
    std::map<std::pair<int, int>, std::vector<RRNodeId>> mux_nodes;
    /// clb pins: name of the port of each pin
    std::vector<std::string> clb_pin_port;
    /// clb pins: index of each pin in its port
    std::vector<int> clb_pin_index_in_port;
};

/**
 * @brief Builds the RR graph of kBaseArchFile (with a fixed 8x8 grid and a named L4 segment) plus
 *        sg_list_xml at channel width 100, calls `body` while the RR graph exists, then frees it.
 *
 * @param sg_list_xml The <scatter_gather_list> tag (or nothing), followed by the closing </architecture> tag.
 * @param arch_edits Further (from, to) replacements applied to the architecture (after the fixed grid and the
 *        segment name are set), each to the first occurrence of `from`.
 * @param body Called with the VPR setup once the RR graph is built (the graph is in g_vpr_ctx).
 */
static void with_local_sg_rr_graph(const std::string& sg_list_xml,
                                   const std::vector<std::pair<std::string, std::string>>& arch_edits,
                                   const std::function<void(const t_vpr_setup&)>& body) {
    std::string arch_xml = arch_xml_with_sg(sg_list_xml);

    // A fixed grid, so that every run has the same tiles, and a segment name for the <wireconn> tags
    size_t layout_start = arch_xml.find("<layout>");
    size_t layout_end = arch_xml.find("</layout>");
    REQUIRE(layout_start != std::string::npos);
    REQUIRE(layout_end != std::string::npos);
    arch_xml.replace(layout_start, layout_end + std::string("</layout>").size() - layout_start,
                     R"(<layout>
    <fixed_layout name="local_sg_test" width="8" height="8">
      <perimeter type="io" priority="100"/>
      <corners type="EMPTY" priority="101"/>
      <fill type="clb" priority="10"/>
    </fixed_layout>
  </layout>)");
    replace_first(arch_xml, R"(<segment freq="1.000000" length="4")", R"(<segment name="L4" freq="1.000000" length="4")");

    // Applied last, so that they can also change the fixed grid above
    for (const auto& [from, to] : arch_edits) {
        replace_first(arch_xml, from, to);
    }

    {
        std::ofstream rr_arch_file(kRrArchFile);
        rr_arch_file << arch_xml;
    }

    {
        t_vpr_setup vpr_setup;
        t_arch arch;
        t_options options;
        const char* argv[] = {
            "test_vpr",
            kRrArchFile,
            "wire.eblif",
            "--device",
            "local_sg_test",
            "--route_chan_width",
            "100"};
        vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
        try {
            vpr_create_device(vpr_setup, arch);
            // vpr_create_device() does not build the RR graph in every flow (e.g. a fixed device with the
            // analytical placement flow), so build it explicitly
            vpr_create_rr_graph(vpr_setup, arch, /*chan_width_fac=*/100, /*is_flat=*/false);

            body(vpr_setup);
        } catch (...) {
            // Leave no state behind for the next test, also when a test expects building to fail
            vpr_free_all(arch, vpr_setup);
            std::remove(kRrArchFile);
            throw;
        }

        vpr_free_all(arch, vpr_setup);
    }
    std::remove(kRrArchFile);
}

/**
 * @brief Builds the RR graph like with_local_sg_rr_graph() and returns a summary of it.
 *
 * @param sg_list_xml The <scatter_gather_list> tag (or nothing), followed by the closing </architecture> tag.
 * @param arch_edits Further (from, to) replacements applied to the architecture, each to the first occurrence of `from`.
 */
static t_rr_graph_summary build_rr_graph_summary(const std::string& sg_list_xml,
                                                 const std::vector<std::pair<std::string, std::string>>& arch_edits = {}) {
    t_rr_graph_summary summary;
    with_local_sg_rr_graph(sg_list_xml, arch_edits, [&summary](const t_vpr_setup& /*vpr_setup*/) {
        const DeviceContext& device_ctx = g_vpr_ctx.device();
        const RRGraphView& rr_graph = device_ctx.rr_graph;

        for (RRNodeId node : rr_graph.nodes()) {
            summary.nodes.emplace_back(rr_graph.node_type(node), rr_graph.node_layer_low(node),
                                       rr_graph.node_xlow(node), rr_graph.node_ylow(node),
                                       rr_graph.node_xhigh(node), rr_graph.node_yhigh(node),
                                       rr_graph.node_ptc_num(node), rr_graph.node_capacity(node),
                                       (short)size_t(rr_graph.node_cost_index(node)));
            for (t_edge_size edge : rr_graph.edges(node)) {
                RRSwitchId switch_id = RRSwitchId(rr_graph.edge_switch(node, edge));
                summary.edges.emplace_back(node, rr_graph.edge_sink_node(node, edge), rr_graph.rr_switch_inf(switch_id).name);
            }
        }

        for (const t_physical_tile_loc loc : device_ctx.grid.all_locations()) {
            summary.tile_names[{loc.x, loc.y}] = device_ctx.grid.get_physical_type(loc)->name;
            summary.mux_nodes[{loc.x, loc.y}] = rr_graph.node_lookup().find_grid_nodes_at_all_sides(loc.layer_num, loc.x, loc.y, e_rr_type::MUX);
        }

        for (const t_physical_tile_type& tile_type : device_ctx.physical_tile_types) {
            if (tile_type.name != "clb") {
                continue;
            }
            for (int pin = 0; pin < tile_type.num_pins; pin++) {
                // e.g. "clb.I[5]"
                std::string pin_name = block_type_pin_index_to_name(&tile_type, pin, /*is_flat=*/false);
                size_t bracket = pin_name.find('[');
                REQUIRE(bracket != std::string::npos);
                summary.clb_pin_port.push_back(pin_name.substr(0, bracket));
                summary.clb_pin_index_in_port.push_back(std::stoi(pin_name.substr(bracket + 1)));
            }
        }
    });

    return summary;
}

/// Type of a node of the summary.
static e_rr_type node_type(const t_rr_graph_summary& summary, RRNodeId node) {
    return std::get<0>(summary.nodes[size_t(node)]);
}

/// ptc of a node of the summary.
static int node_ptc(const t_rr_graph_summary& summary, RRNodeId node) {
    return std::get<6>(summary.nodes[size_t(node)]);
}

/// True for CHANX and CHANY nodes.
static bool is_wire(e_rr_type type) {
    return type == e_rr_type::CHANX || type == e_rr_type::CHANY;
}

/**
 * @brief Reads kBaseArchFile with the given <scatter_gather_list> and the clb's Fc set to `clb_fc`, and returns
 *        get_pins_reaching_general_routing() for the clb.
 */
static std::vector<bool> clb_pins_reaching_routing(const std::string& sg_list_xml, const std::string& clb_fc, t_arch& arch, std::vector<t_physical_tile_type>& physical_tile_types) {
    std::string arch_xml = arch_xml_with_sg(sg_list_xml);
    const std::string base_fc = R"(<fc in_type="frac" in_val="0.15" out_type="frac" out_val="0.10"/>)";
    size_t clb_pos = arch_xml.find(R"(<tile name="clb">)");
    REQUIRE(clb_pos != std::string::npos);
    size_t fc_pos = arch_xml.find(base_fc, clb_pos);
    REQUIRE(fc_pos != std::string::npos);
    arch_xml.replace(fc_pos, base_fc.size(), clb_fc);

    {
        std::ofstream arch_file(kLocalSgArchFile);
        arch_file << arch_xml;
    }
    std::vector<t_logical_block_type> logical_block_types;
    xml_read_arch(kLocalSgArchFile, /*timing_enabled=*/false,
                  &arch, physical_tile_types, logical_block_types, /*device_model_warnings=*/true);
    std::remove(kLocalSgArchFile);

    for (const t_physical_tile_type& tile : physical_tile_types) {
        if (tile.name == "clb") {
            return get_pins_reaching_general_routing(&tile, arch.scatter_gather_patterns);
        }
    }
    FAIL("No clb tile");
    return {};
}

TEST_CASE("local_sg_pins_reaching_general_routing", "[vpr]") {
    const std::string zero_fc = R"(<fc in_type="frac" in_val="0" out_type="frac" out_val="0"/>)";
    t_arch arch;
    std::vector<t_physical_tile_type> physical_tile_types;

    SECTION("With a non-zero Fc, every input and output pin reaches general routing") {
        std::vector<bool> reaches = clb_pins_reaching_routing("\n</architecture>",
                                                              R"(<fc in_type="frac" in_val="0.15" out_type="frac" out_val="0.10"/>)",
                                                              arch, physical_tile_types);
        const t_physical_tile_type& clb = *std::ranges::find(physical_tile_types, "clb", &t_physical_tile_type::name);
        for (int ipin = 0; ipin < 33; ipin++) {
            REQUIRE(reaches[clb.find_pin("I", ipin)]);
        }
        for (int ipin = 0; ipin < 20; ipin++) {
            REQUIRE(reaches[clb.find_pin("O", ipin)]);
        }
    }

    SECTION("With Fc = 0 and no local pattern, no pin reaches general routing") {
        std::vector<bool> reaches = clb_pins_reaching_routing("\n</architecture>", zero_fc, arch, physical_tile_types);
        REQUIRE(std::ranges::find(reaches, true) == reaches.end());
    }

    SECTION("With Fc = 0, exactly the pins of the local patterns' <pinconn>s reach general routing") {
        // kValidLocalSg gathers from clb.O and scatters to clb.I[9:2]
        std::vector<bool> reaches = clb_pins_reaching_routing(kValidLocalSg, zero_fc, arch, physical_tile_types);
        const t_physical_tile_type& clb = *std::ranges::find(physical_tile_types, "clb", &t_physical_tile_type::name);
        for (int ipin = 0; ipin < 33; ipin++) {
            INFO("clb.I[" << ipin << "]");
            REQUIRE(reaches[clb.find_pin("I", ipin)] == (ipin >= 2 && ipin <= 9));
        }
        for (int ipin = 0; ipin < 20; ipin++) {
            REQUIRE(reaches[clb.find_pin("O", ipin)]);
        }
        REQUIRE_FALSE(reaches[clb.find_pin("clk", 0)]);
    }
}

TEST_CASE("local_sg_rr_graph", "[vpr]") {
    const t_rr_graph_summary summary = build_rr_graph_summary(kRrLocalSg);

    // Incoming and outgoing edges of every MUX node
    std::map<RRNodeId, std::vector<t_named_edge>> mux_fanin;
    std::map<RRNodeId, std::vector<t_named_edge>> mux_fanout;
    for (const t_named_edge& edge : summary.edges) {
        auto [from_node, to_node, switch_name] = edge;
        REQUIRE(from_node != to_node);
        if (node_type(summary, to_node) == e_rr_type::MUX) {
            mux_fanin[to_node].push_back(edge);
        }
        if (node_type(summary, from_node) == e_rr_type::MUX) {
            mux_fanout[from_node].push_back(edge);
        }
    }

    // Pin choices of every mux of the first clb tile, to compare with the other clb tiles:
    // [mux ptc] -> sorted ptcs of its OPIN fan-in, then of its IPIN fan-out
    std::map<int, std::pair<std::vector<int>, std::vector<int>>> first_tile_pins;
    int num_clb_tiles = 0;

    for (const auto& [loc, tile_name] : summary.tile_names) {
        const std::vector<RRNodeId>& muxes = summary.mux_nodes.at(loc);
        if (tile_name != "clb") {
            REQUIRE(muxes.empty());
            continue;
        }
        num_clb_tiles++;

        // ptcs 0 to 7: the l1 muxes, then the l2 muxes
        REQUIRE(muxes.size() == kNumL1Muxes + kNumL2Muxes);
        std::map<int, RRNodeId> mux_by_ptc;
        for (RRNodeId mux : muxes) {
            const auto& [type, layer, xlow, ylow, xhigh, yhigh, ptc, capacity, cost_index] = summary.nodes[size_t(mux)];
            REQUIRE(xlow == loc.first);
            REQUIRE(xhigh == loc.first);
            REQUIRE(ylow == loc.second);
            REQUIRE(yhigh == loc.second);
            REQUIRE(capacity == 1);
            REQUIRE(cost_index == MUX_COST_INDEX);
            mux_by_ptc[ptc] = mux;
        }
        REQUIRE(mux_by_ptc.size() == muxes.size());
        REQUIRE(mux_by_ptc.begin()->first == 0);
        REQUIRE(mux_by_ptc.rbegin()->first == kNumL1Muxes + kNumL2Muxes - 1);

        std::set<int> l1_ipins;
        std::map<RRNodeId, int> l1_uses_by_l2;
        std::map<RRNodeId, RRNodeId> l2_ring_next;
        std::map<int, std::pair<std::vector<int>, std::vector<int>>> tile_pins;

        for (const auto& [ptc, mux] : mux_by_ptc) {
            const bool is_l1 = (ptc < kNumL1Muxes);
            std::map<e_rr_type, int> num_fanin;
            std::map<e_rr_type, int> num_fanout;
            std::vector<int> opins;
            std::vector<int> ipins;

            for (const auto& [from_node, to_node, switch_name] : mux_fanin[mux]) {
                const e_rr_type from_type = node_type(summary, from_node);
                num_fanin[is_wire(from_type) ? e_rr_type::CHANX : from_type]++;

                if (from_type == e_rr_type::MUX && !is_l1 && node_ptc(summary, from_node) >= kNumL1Muxes) {
                    // l2 -> l2: the self-referencing <sgconn>, with its switch_override
                    REQUIRE(switch_name == "0");
                    l2_ring_next[from_node] = mux;
                } else {
                    REQUIRE(switch_name == "local_mux");
                }
                if (from_type == e_rr_type::MUX && !is_l1 && node_ptc(summary, from_node) < kNumL1Muxes) {
                    l1_uses_by_l2[from_node]++;
                }
                if (from_type == e_rr_type::OPIN) {
                    REQUIRE(summary.clb_pin_port[node_ptc(summary, from_node)] == "clb.O");
                    opins.push_back(node_ptc(summary, from_node));
                }
            }

            for (const auto& [from_node, to_node, switch_name] : mux_fanout[mux]) {
                const e_rr_type to_type = node_type(summary, to_node);
                num_fanout[is_wire(to_type) ? e_rr_type::CHANX : to_type]++;

                if (to_type == e_rr_type::IPIN) {
                    REQUIRE(switch_name == "local_to_ipin");
                    const int pin = node_ptc(summary, to_node);
                    const int index_in_port = summary.clb_pin_index_in_port[pin];
                    REQUIRE(summary.clb_pin_port[pin] == "clb.I");
                    if (is_l1) {
                        REQUIRE((index_in_port >= 2 && index_in_port <= 9));
                        l1_ipins.insert(pin);
                    } else {
                        REQUIRE((index_in_port >= 20 && index_in_port <= 32));
                    }
                    ipins.push_back(pin);
                } else if (is_wire(to_type)) {
                    // The wire's own driving switch
                    REQUIRE(switch_name == "0");
                }
            }

            if (is_l1) {
                REQUIRE(num_fanin[e_rr_type::CHANX] == 3);
                REQUIRE(num_fanin[e_rr_type::OPIN] == 2);
                REQUIRE(num_fanin.size() == 2);
                REQUIRE(num_fanout[e_rr_type::CHANX] == 2);
                REQUIRE(num_fanout[e_rr_type::IPIN] == 2);
            } else {
                REQUIRE(num_fanin[e_rr_type::MUX] == 4);
                REQUIRE(num_fanin.size() == 1);
                REQUIRE(num_fanout[e_rr_type::CHANX] == 1);
                REQUIRE(num_fanout[e_rr_type::IPIN] == 1);
            }

            std::ranges::sort(opins);
            std::ranges::sort(ipins);
            tile_pins[ptc] = {opins, ipins};
        }

        // rotate: the 4 l1 muxes use the 8 pins of clb.I[9:2] exactly once each
        REQUIRE(l1_ipins.size() == 8);

        // rotate: every l1 mux drives exactly 3 l2 muxes (4 l2 muxes x 3 inputs over 4 l1 muxes)
        REQUIRE(l1_uses_by_l2.size() == kNumL1Muxes);
        for (const auto& [l1_mux, num_uses] : l1_uses_by_l2) {
            REQUIRE(num_uses == 3);
        }

        // Self-reference with rotate and 1 connection: the l2 muxes form one ring through all of them. Walking
        // the ring from one l2 mux must visit every l2 mux once before getting back to it (e.g. two separate
        // 2-mux rings would also get back to the start after 4 steps, but visit only 2 muxes).
        REQUIRE(l2_ring_next.size() == kNumL2Muxes);
        const RRNodeId ring_start = mux_by_ptc.at(kNumL1Muxes);
        std::set<RRNodeId> ring_visited;
        RRNodeId ring_node = ring_start;
        for (int i = 0; i < kNumL2Muxes; i++) {
            ring_visited.insert(ring_node);
            ring_node = l2_ring_next.at(ring_node);
        }
        REQUIRE(ring_visited.size() == kNumL2Muxes);
        REQUIRE(ring_node == ring_start);

        // Every clb tile makes the same pin choices (same random seeds, same candidate lists)
        if (first_tile_pins.empty()) {
            first_tile_pins = tile_pins;
        } else {
            REQUIRE(tile_pins == first_tile_pins);
        }
    }

    REQUIRE(num_clb_tiles == 6 * 6);
}

/**
 * clb tiles of height 3. clb.I[16:0] are at height offsets 0 and 2 (so their averaged offset, 1, is a location
 * where they are not), the other pins are at height offset 1. Every grid location of a clb gets its local muxes.
 */
static const std::vector<std::pair<std::string, std::string>> kTallClbEdits = {
    {R"(<tile name="clb">)", R"(<tile name="clb" height="3">)"},
    {R"(<pinlocations pattern="spread"/>)", R"(<pinlocations pattern="custom">
          <loc side="left" yoffset="0">clb.I[16:0] clb.clk</loc>
          <loc side="left" yoffset="2">clb.I[16:0]</loc>
          <loc side="right" yoffset="1">clb.I[32:17] clb.O</loc>
        </pinlocations>)"}};

TEST_CASE("local_sg_rr_graph_tall_tile", "[vpr]") {
    const t_rr_graph_summary summary = build_rr_graph_summary(kRrLocalSg, kTallClbEdits);

    std::map<RRNodeId, std::map<e_rr_type, int>> mux_num_fanin;
    std::map<RRNodeId, std::map<e_rr_type, int>> mux_num_fanout;
    for (const auto& [from_node, to_node, switch_name] : summary.edges) {
        if (node_type(summary, to_node) == e_rr_type::MUX) {
            mux_num_fanin[to_node][node_type(summary, from_node)]++;
        }
        if (node_type(summary, from_node) == e_rr_type::MUX) {
            mux_num_fanout[from_node][node_type(summary, to_node)]++;
        }
    }

    // No pin connection is lost, whether the pin is at the mux's own location, at another location of the tile,
    // or at several locations
    int num_clb_locations = 0;
    for (const auto& [loc, tile_name] : summary.tile_names) {
        if (tile_name != "clb") {
            continue;
        }
        num_clb_locations++;

        const std::vector<RRNodeId>& muxes = summary.mux_nodes.at(loc);
        REQUIRE(muxes.size() == kNumL1Muxes + kNumL2Muxes);
        for (RRNodeId mux : muxes) {
            if (node_ptc(summary, mux) < kNumL1Muxes) {
                REQUIRE(mux_num_fanin[mux][e_rr_type::OPIN] == 2);
                REQUIRE(mux_num_fanout[mux][e_rr_type::IPIN] == 2);
            } else {
                REQUIRE(mux_num_fanout[mux][e_rr_type::IPIN] == 1);
            }
        }
    }
    REQUIRE(num_clb_locations > 0);
}

/// A connection of a local mux: whether it is a fanin, the type and ptc of the other node, and that node's offset in the tile
typedef std::tuple<bool, e_rr_type, int, int, int> t_tile_mux_conn;

/// A local mux of a tile: its width and height offsets in the tile, and its ptc
typedef std::tuple<int, int, int> t_tile_mux;

/**
 * @brief Returns the pin and mux connections of the local muxes of every clb, by clb root location.
 *
 * The connections to wires are left out: they differ between tiles near the edge of the device and the others.
 */
static std::map<std::pair<int, int>, std::map<t_tile_mux, std::multiset<t_tile_mux_conn>>> clb_local_mux_conns() {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    const DeviceGrid& grid = device_ctx.grid;

    std::map<std::pair<int, int>, std::map<t_tile_mux, std::multiset<t_tile_mux_conn>>> conns_by_clb;
    auto add_conn = [&](RRNodeId mux, RRNodeId other, bool is_fanin) {
        const t_physical_tile_loc loc(rr_graph.node_xlow(mux), rr_graph.node_ylow(mux), rr_graph.node_layer_low(mux));
        if (grid.get_physical_type(loc)->name != "clb") {
            return;
        }
        const int root_x = loc.x - grid.get_width_offset(loc);
        const int root_y = loc.y - grid.get_height_offset(loc);
        const t_tile_mux tile_mux(loc.x - root_x, loc.y - root_y, rr_graph.node_ptc_num(mux));
        conns_by_clb[{root_x, root_y}][tile_mux].emplace(is_fanin, rr_graph.node_type(other), rr_graph.node_ptc_num(other),
                                                         rr_graph.node_xlow(other) - root_x, rr_graph.node_ylow(other) - root_y);
    };

    for (RRNodeId from_node : rr_graph.nodes()) {
        for (t_edge_size edge : rr_graph.edges(from_node)) {
            RRNodeId to_node = rr_graph.edge_sink_node(from_node, edge);
            const e_rr_type from_type = rr_graph.node_type(from_node);
            const e_rr_type to_type = rr_graph.node_type(to_node);
            if (from_type == e_rr_type::MUX && !is_chanxy(to_type) && to_type != e_rr_type::CHANZ) {
                add_conn(from_node, to_node, /*is_fanin=*/false);
            }
            if (to_type == e_rr_type::MUX && !is_chanxy(from_type) && from_type != e_rr_type::CHANZ) {
                add_conn(to_node, from_node, /*is_fanin=*/true);
            }
        }
    }
    return conns_by_clb;
}

TEST_CASE("local_sg_tall_tile_pin_sharing", "[vpr]") {
    // clb tiles of height 3, with the local muxes of kRrLocalSg (4 l1 and 4 l2 muxes) at each of their 3 locations.
    // The muxes of a tile are numbered across the tile, so the muxes at different locations of a tile use
    // different pins, while every clb tile connects its muxes the same way.

    SECTION("rotate") {
        with_local_sg_rr_graph(kRrLocalSg, kTallClbEdits, [](const t_vpr_setup& /*vpr_setup*/) {
            const auto conns_by_clb = clb_local_mux_conns();
            REQUIRE(conns_by_clb.size() > 1);
            for (const auto& [root, conns_by_mux] : conns_by_clb) {
                // Every clb connects its local muxes exactly like the first one
                REQUIRE(conns_by_mux == conns_by_clb.begin()->second);

                // The 12 l2 muxes each drive one pin of clb.I[32:20] (13 pins): with tile-wide numbering they
                // drive 12 different pins. With per-location numbering, every location would drive the same 4 pins.
                std::set<int> l2_pins;
                int num_l2_pin_conns = 0;
                for (const auto& [tile_mux, conns] : conns_by_mux) {
                    for (const auto& [is_fanin, type, ptc, dx, dy] : conns) {
                        if (std::get<2>(tile_mux) >= kNumL1Muxes && !is_fanin && type == e_rr_type::IPIN) {
                            l2_pins.insert(ptc);
                            num_l2_pin_conns++;
                        }
                    }
                }
                REQUIRE(num_l2_pin_conns == 3 * kNumL2Muxes);
                REQUIRE(l2_pins.size() == 3 * kNumL2Muxes);
            }
        });
    }

    SECTION("shuffle") {
        std::vector<std::pair<std::string, std::string>> shuffle_edits = kTallClbEdits;
        shuffle_edits.emplace_back(R"(num="W/25" sg_link_name="local"/>)", R"(num="W/25" sg_link_name="local" distribution="shuffle"/>)");
        shuffle_edits.emplace_back(R"(num="4" sg_link_name="local"/>)", R"(num="4" sg_link_name="local" distribution="shuffle"/>)");
        with_local_sg_rr_graph(kRrLocalSg, shuffle_edits, [](const t_vpr_setup& /*vpr_setup*/) {
            const auto conns_by_clb = clb_local_mux_conns();
            REQUIRE(conns_by_clb.size() > 1);
            for (const auto& [root, conns_by_mux] : conns_by_clb) {
                // Every clb connects its local muxes exactly like the first one
                REQUIRE(conns_by_mux == conns_by_clb.begin()->second);

                // The random choices continue across the locations of the tile: the l1 muxes at its first two
                // locations drive different pins (with per-location choices, they would drive the same ones)
                auto l1_ipins_at = [&conns_by_mux](int height_offset) {
                    std::vector<std::multiset<int>> pins_by_mux;
                    for (int ptc = 0; ptc < kNumL1Muxes; ptc++) {
                        std::multiset<int>& pins = pins_by_mux.emplace_back();
                        for (const auto& [is_fanin, type, pin, dx, dy] : conns_by_mux.at({0, height_offset, ptc})) {
                            if (!is_fanin && type == e_rr_type::IPIN) {
                                pins.insert(pin);
                            }
                        }
                    }
                    return pins_by_mux;
                };
                REQUIRE(l1_ipins_at(0) != l1_ipins_at(1));
            }
        });
    }
}

TEST_CASE("local_sg_router_lookahead", "[vpr]") {
    // The 'l2' muxes of kRrLocalSg form a ring that the clb output pins reach through the 'l1' muxes, so this
    // also checks that computing the lookahead terminates when muxes feed each other in a cycle.
    with_local_sg_rr_graph(kRrLocalSg, {}, [](const t_vpr_setup& vpr_setup) {
        const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

        std::unique_ptr<RouterLookahead> lookahead = make_router_lookahead(vpr_setup.RoutingArch,
                                                                           e_router_lookahead::MAP,
                                                                           /*write_lookahead=*/"",
                                                                           /*read_lookahead=*/"",
                                                                           vpr_setup.Segments,
                                                                           /*is_flat=*/false,
                                                                           vpr_setup.RouterOpts.route_verbosity,
                                                                           vpr_setup.RouterOpts.device_model_warnings,
                                                                           vpr_setup.RouterOpts.router_lookahead_interposer_base_cut_multiplier);

        // Both delay and congestion matter at this criticality
        t_conn_cost_params params;
        params.criticality = 0.7;

        std::vector<RRNodeId> muxes = rr_graph.node_lookup().find_grid_nodes_at_all_sides(/*layer=*/0, 2, 2, e_rr_type::MUX);
        std::vector<RRNodeId> sinks = rr_graph.node_lookup().find_grid_nodes_at_all_sides(/*layer=*/0, 5, 5, e_rr_type::SINK);
        REQUIRE(muxes.size() == size_t(kNumL1Muxes + kNumL2Muxes));
        REQUIRE_FALSE(sinks.empty());

        // The lookahead has no estimate for MUX nodes yet, so it returns 0
        for (RRNodeId mux : muxes) {
            REQUIRE(lookahead->get_expected_cost(mux, sinks.front(), params, /*R_upstream=*/0.) == 0.f);
            auto [delay_cost, cong_cost] = lookahead->get_expected_delay_and_cong(mux, sinks.front(), params, /*R_upstream=*/0.);
            REQUIRE(delay_cost == 0.f);
            REQUIRE(cong_cost == 0.f);
        }
    });
}

TEST_CASE("local_sg_router_lookahead_src_opin", "[vpr]") {
    // OPIN -> MUX -> IPIN paths are not direct connections in the SOURCE/OPIN lookahead.
    // kValidLocalSg gathers clb outputs into muxes that drive clb inputs of the same tile.
    with_local_sg_rr_graph(kValidLocalSg, {}, [](const t_vpr_setup& vpr_setup) {
        const DeviceContext& device_ctx = g_vpr_ctx.device();
        const RRGraphView& rr_graph = device_ctx.rr_graph;

        // Find an OPIN of the clb at (2, 2) that drives a mux that drives an IPIN, and the delay of that path
        RRNodeId feedback_opin;
        float feedback_path_delay = 0.;
        for (RRNodeId opin : rr_graph.node_lookup().find_grid_nodes_at_all_sides(/*layer=*/0, 2, 2, e_rr_type::OPIN)) {
            for (t_edge_size opin_edge : rr_graph.edges(opin)) {
                RRNodeId mux = rr_graph.edge_sink_node(opin, opin_edge);
                if (rr_graph.node_type(mux) != e_rr_type::MUX) {
                    continue;
                }
                for (t_edge_size mux_edge : rr_graph.edges(mux)) {
                    if (rr_graph.node_type(rr_graph.edge_sink_node(mux, mux_edge)) == e_rr_type::IPIN) {
                        feedback_opin = opin;
                        feedback_path_delay = rr_graph.rr_switch_inf(RRSwitchId(rr_graph.edge_switch(opin, opin_edge))).Tdel_max
                                              + rr_graph.rr_switch_inf(RRSwitchId(rr_graph.edge_switch(mux, mux_edge))).Tdel_max;
                    }
                }
            }
        }
        REQUIRE(feedback_opin.is_valid());
        REQUIRE(feedback_path_delay > 0.);

        // No SOURCE/OPIN of the clb reaches a SINK, since the clb has no direct connections.
        // Each still reaches wires, possibly through the muxes.
        const t_physical_tile_type_ptr clb_type = device_ctx.grid.get_physical_type({2, 2, 0});
        util::t_src_opin_delays src_opin_delays = util::compute_router_src_opin_lookahead(/*is_flat=*/false,
                                                                                          vpr_setup.RouterOpts.route_verbosity,
                                                                                          vpr_setup.RouterOpts.device_model_warnings);
        for (const std::vector<std::map<int, util::t_reachable_wire_inf>>& ptc_delays : src_opin_delays[0][clb_type->index]) {
            for (const std::map<int, util::t_reachable_wire_inf>& layer_delays : ptc_delays) {
                for (const util::t_reachable_wire_inf& reachable_wire_inf : layer_delays | std::views::values) {
                    REQUIRE(reachable_wire_inf.wire_rr_type != e_rr_type::SINK);
                }
            }
        }
        const int feedback_ptc = rr_graph.node_ptc_num(feedback_opin);
        REQUIRE_FALSE(src_opin_delays[0][clb_type->index][feedback_ptc][0].empty());

        // The estimate from the OPIN to a sink in another tile costs more than the feedback path
        std::unique_ptr<RouterLookahead> lookahead = make_router_lookahead(vpr_setup.RoutingArch,
                                                                           e_router_lookahead::MAP,
                                                                           /*write_lookahead=*/"",
                                                                           /*read_lookahead=*/"",
                                                                           vpr_setup.Segments,
                                                                           /*is_flat=*/false,
                                                                           vpr_setup.RouterOpts.route_verbosity,
                                                                           vpr_setup.RouterOpts.device_model_warnings,
                                                                           vpr_setup.RouterOpts.router_lookahead_interposer_base_cut_multiplier);
        t_conn_cost_params params;
        params.criticality = 1.;
        std::vector<RRNodeId> far_sinks = rr_graph.node_lookup().find_grid_nodes_at_all_sides(/*layer=*/0, 5, 5, e_rr_type::SINK);
        REQUIRE_FALSE(far_sinks.empty());
        auto [far_delay_cost, far_cong_cost] = lookahead->get_expected_delay_and_cong(feedback_opin, far_sinks.front(), params, /*R_upstream=*/0.);
        REQUIRE(far_delay_cost > feedback_path_delay);
        REQUIRE(far_delay_cost < ROUTER_LOOKAHEAD_NO_PATH_SENTINEL);
    });
}

/**
 * @brief Checks that adding local patterns to an architecture only appends MUX nodes and their edges: every
 *        other node keeps its ID and data, and the edges between other nodes are exactly the same.
 *
 * @param base_sg_list_xml The <scatter_gather_list> of the architecture without the local patterns (or nothing),
 *        followed by the closing </architecture> tag.
 * @param local_sg_list_xml The same with the local patterns added.
 * @param arch_edits Further replacements applied to both architectures (see with_local_sg_rr_graph()).
 * @param num_local_muxes Number of MUX nodes the local patterns create.
 */
static void check_local_sg_isolation(const std::string& base_sg_list_xml,
                                     const std::string& local_sg_list_xml,
                                     const std::vector<std::pair<std::string, std::string>>& arch_edits,
                                     size_t num_local_muxes) {
    const t_rr_graph_summary base = build_rr_graph_summary(base_sg_list_xml, arch_edits);
    const t_rr_graph_summary local = build_rr_graph_summary(local_sg_list_xml, arch_edits);

    const size_t num_base_nodes = base.nodes.size();
    REQUIRE(local.nodes.size() == num_base_nodes + num_local_muxes);
    for (size_t node = 0; node < local.nodes.size(); node++) {
        if (node < num_base_nodes) {
            REQUIRE(local.nodes[node] == base.nodes[node]);
        } else {
            REQUIRE(std::get<0>(local.nodes[node]) == e_rr_type::MUX);
        }
    }

    std::vector<t_named_edge> local_edges_without_muxes;
    for (const t_named_edge& edge : local.edges) {
        if (size_t(std::get<0>(edge)) < num_base_nodes && size_t(std::get<1>(edge)) < num_base_nodes) {
            local_edges_without_muxes.push_back(edge);
        }
    }

    std::vector<t_named_edge> base_edges = base.edges;
    std::ranges::sort(base_edges);
    std::ranges::sort(local_edges_without_muxes);
    REQUIRE(local_edges_without_muxes == base_edges);
}

/// A non-local pattern instantiated everywhere and by two interposer cuts (see kInterposerEdits).
static constexpr const char kNonLocalSgPattern[] = R"(
    <sg_pattern name="interposer_sg" type="unidir">
      <gather>
        <wireconn num_conns="10" from_type="L4" from_switchpoint="0,1,2,3" side="rltb"/>
      </gather>
      <scatter>
        <wireconn num_conns="10" to_type="L4" to_switchpoint="0" side="rltb"/>
      </scatter>
      <sg_link_list>
        <sg_link name="L_UP" y_offset="2" mux="0" seg_type="int_wire"/>
        <sg_link name="L_DOWN" y_offset="-2" mux="0" seg_type="int_wire"/>
        <sg_link name="L_RIGHT" x_offset="2" mux="0" seg_type="int_wire"/>
        <sg_link name="L_LEFT" x_offset="-2" mux="0" seg_type="int_wire"/>
      </sg_link_list>
      <sg_location type="EVERYWHERE" num="2" sg_link_name="L_RIGHT"/>
    </sg_pattern>
  </scatter_gather_list>)";

/**
 * The wire type of kNonLocalSgPattern, and an x and a y interposer cut that use kNonLocalSgPattern.
 * The cuts remove all edges from the channels below (left of) a cut to the pins above (right of) it, so
 * check_rr_graph logs 'has no fanin' errors for those pins. They are not fatal, as in the interposer regression tests.
 */
static const std::vector<std::pair<std::string, std::string>> kInterposerEdits = {
    {"</segmentlist>", R"(<segment name="int_wire" freq="0" length="2" type="unidir" Rmetal="101" Cmetal="22.5e-15">
      <mux name="0"/>
    </segment>
  </segmentlist>)"},
    {R"(<fill type="clb" priority="10"/>)", R"(<fill type="clb" priority="10"/>
      <interposer_cut y="3">
        <interdie_wire sg_name="interposer_sg" sg_link="L_UP" offset_start="-1" offset_end="-1" offset_increment="1" num="W/25"/>
        <interdie_wire sg_name="interposer_sg" sg_link="L_DOWN" offset_start="1" offset_end="1" offset_increment="1" num="W/25"/>
      </interposer_cut>
      <interposer_cut x="3">
        <interdie_wire sg_name="interposer_sg" sg_link="L_RIGHT" offset_start="-1" offset_end="-1" offset_increment="1" num="W/25"/>
        <interdie_wire sg_name="interposer_sg" sg_link="L_LEFT" offset_start="1" offset_end="1" offset_increment="1" num="W/25"/>
      </interposer_cut>)"}};

TEST_CASE("local_sg_rr_graph_isolation", "[vpr]") {
    const size_t num_local_muxes = 36 * (kNumL1Muxes + kNumL2Muxes);

    SECTION("No other scatter-gather patterns") {
        check_local_sg_isolation("\n</architecture>", kRrLocalSg, {}, num_local_muxes);
    }

    SECTION("Non-local scatter-gather patterns and interposer cuts") {
        // The local patterns come first in the file, before the non-local pattern
        std::string base_sg_list_xml = std::string("\n  <scatter_gather_list>") + kNonLocalSgPattern + "\n</architecture>";
        std::string local_sg_list_xml = kRrLocalSg;
        replace_first(local_sg_list_xml, "\n  </scatter_gather_list>", kNonLocalSgPattern);

        check_local_sg_isolation(base_sg_list_xml, local_sg_list_xml, kInterposerEdits, num_local_muxes);
    }
}

TEST_CASE("local_sg_tileable_rr_graph", "[vpr]") {
    // The tileable RR graph generator (also used by CRR) does not build scatter-gather patterns, so using
    // them with it is an error rather than silently building a graph without them
    const std::vector<std::pair<std::string, std::string>> tileable_layout = {{"<layout>", R"(<layout tileable="true">)"}};

    // Without patterns, the tileable layout builds
    with_local_sg_rr_graph("\n</architecture>", tileable_layout, [](const t_vpr_setup& /*vpr_setup*/) {
        REQUIRE_FALSE(g_vpr_ctx.device().rr_graph.empty());
    });

    REQUIRE_THROWS_WITH(with_local_sg_rr_graph(kRrLocalSg, tileable_layout, [](const t_vpr_setup& /*vpr_setup*/) noexcept {}),
                        ContainsSubstring("not supported by the tileable RR graph generator"));
}

} // namespace

#include "catch2/catch_test_macros.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "connection_router_interface.h"
#include "globals.h"
#include "router_lookahead.h"
#include "router_lookahead_constants.h"
#include "router_lookahead_interposer.h"
#include "router_lookahead_map.h"
#include "router_lookahead_map_utils.h"
#include "router_lookahead_separable.h"
#include "vpr_api.h"

extern t_wire_cost_map f_wire_cost_map;

namespace {

static constexpr const char kBaseArchFile[] = "test_read_arch_metadata.xml";
static constexpr const char kCollapseArchFile[] = "test_lookahead_collapse_arch.xml";
static constexpr const char kLookaheadSerdesBin[] = "test_lookahead_collapse_map.bin";

static void replace_first(std::string& str, const std::string& from, const std::string& to) {
    size_t pos = str.find(from);
    REQUIRE(pos != std::string::npos);
    str.replace(pos, from.size(), to);
}

static std::string build_heterogeneous_arch_xml() {
    std::ifstream base_file(kBaseArchFile);
    REQUIRE(base_file.good());
    std::stringstream buffer;
    buffer << base_file.rdbuf();
    std::string arch_xml = buffer.str();

    // Fixed 10x10 grid with a horizontal interposer cut at y = 4.
    const size_t layout_start = arch_xml.find("<layout>");
    const size_t layout_end = arch_xml.find("</layout>");
    REQUIRE(layout_start != std::string::npos);
    REQUIRE(layout_end != std::string::npos);
    arch_xml.replace(layout_start, layout_end + std::string("</layout>").size() - layout_start,
                     R"(<layout>
    <fixed_layout name="collapse_test" width="10" height="10">
      <perimeter type="io" priority="100"/>
      <corners type="EMPTY" priority="101"/>
      <fill type="clb" priority="10"/>
      <interposer_cut y="4">
        <interdie_wire sg_name="interposer_sg" sg_link="L_UP" offset_start="-1" offset_end="-1" offset_increment="1" num="W/25"/>
        <interdie_wire sg_name="interposer_sg" sg_link="L_DOWN" offset_start="1" offset_end="1" offset_increment="1" num="W/25"/>
      </interposer_cut>
    </fixed_layout>
  </layout>)");

    // 4 segments: H4 (X-only), V4 (Y-only), L2 (BOTH_AXIS), and int_wire (freq=0, BOTH_AXIS in XML but CHANY-only in RR graph).
    const size_t seg_start = arch_xml.find("<segmentlist>");
    const size_t seg_end = arch_xml.find("</segmentlist>");
    REQUIRE(seg_start != std::string::npos);
    REQUIRE(seg_end != std::string::npos);
    arch_xml.replace(seg_start, seg_end + std::string("</segmentlist>").size() - seg_start,
                     R"(<segmentlist>
    <segment name="H4" axis="x" freq="0.5" length="4" type="unidir" Rmetal="101" Cmetal="22.5e-15">
      <mux name="0"/>
      <sb type="pattern">1 1 1 1 1</sb>
      <cb type="pattern">1 1 1 1</cb>
    </segment>
    <segment name="V4" axis="y" freq="0.5" length="4" type="unidir" Rmetal="101" Cmetal="22.5e-15">
      <mux name="0"/>
      <sb type="pattern">1 1 1 1 1</sb>
      <cb type="pattern">1 1 1 1</cb>
    </segment>
    <segment name="L2" freq="0.5" length="2" type="unidir" Rmetal="101" Cmetal="22.5e-15">
      <mux name="0"/>
      <sb type="pattern">1 1 1</sb>
      <cb type="pattern">1 1</cb>
    </segment>
    <segment name="int_wire" freq="0" length="2" type="unidir" Rmetal="101" Cmetal="22.5e-15">
      <mux name="0"/>
      <sb type="pattern">1 1 1</sb>
      <cb type="pattern">1 1</cb>
    </segment>
  </segmentlist>)");

    // Add scatter_gather_list driving the horizontal interposer cut along Y.
    replace_first(arch_xml, "\n</architecture>", R"(
  <scatter_gather_list>
    <sg_pattern name="interposer_sg" type="unidir">
      <gather>
        <wireconn num_conns="4" from_type="V4" from_switchpoint="0,1,2,3" side="rltb"/>
      </gather>
      <scatter>
        <wireconn num_conns="4" to_type="V4" to_switchpoint="0" side="rltb"/>
      </scatter>
      <sg_link_list>
        <sg_link name="L_UP" y_offset="2" mux="0" seg_type="int_wire"/>
        <sg_link name="L_DOWN" y_offset="-2" mux="0" seg_type="int_wire"/>
      </sg_link_list>
    </sg_pattern>
  </scatter_gather_list>
</architecture>)");

    return arch_xml;
}

TEST_CASE("lookahead_active_cost_index_collapse_equivalence", "[vpr]") {
    {
        std::ofstream arch_out(kCollapseArchFile);
        arch_out << build_heterogeneous_arch_xml();
    }

    t_vpr_setup vpr_setup;
    t_arch arch;
    t_options options;
    const char* argv[] = {
        "test_vpr",
        kCollapseArchFile,
        "wire.eblif",
        "--device",
        "collapse_test",
        "--route_chan_width",
        "100"};
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);

    try {
        vpr_create_device(vpr_setup, arch);
        vpr_create_rr_graph(vpr_setup, arch, /*chan_width_fac=*/100, /*is_flat=*/false);

        const DeviceContext& device_ctx = g_vpr_ctx.device();
        const RRGraphView& rr_graph = device_ctx.rr_graph;

        // Collect all active (chan_type, seg_index, direction) and (chan_type, seg_index) combinations from the RR graph,
        // along with one representative RR node per active (cost_index, direction) tuple.
        std::set<std::tuple<e_rr_type, int>> active_chan_seg;
        std::set<std::tuple<e_rr_type, int, Direction>> active_chan_seg_dir;
        std::map<std::pair<RRIndexedDataId, Direction>, RRNodeId> sample_nodes_by_cost_dir;
        RRNodeId target_sink = RRNodeId::INVALID();
        RRNodeId same_side_sink = RRNodeId::INVALID();

        for (RRNodeId node : rr_graph.nodes()) {
            const e_rr_type type = rr_graph.node_type(node);
            if (type == e_rr_type::SINK) {
                if (!same_side_sink.is_valid() && rr_graph.node_ylow(node) <= 3 && rr_graph.node_xlow(node) >= 2) {
                    same_side_sink = node;
                }
                if (!target_sink.is_valid() && rr_graph.node_ylow(node) >= 6 && rr_graph.node_xlow(node) >= 6) {
                    target_sink = node;
                }
                continue;
            }
            if (!is_chanxy(type) && !is_chanz(type)) {
                continue;
            }
            const RRIndexedDataId cost_idx = rr_graph.node_cost_index(node);
            const int seg_idx = device_ctx.rr_indexed_data[cost_idx].seg_index;
            const Direction dir = rr_graph.node_direction(node);

            active_chan_seg.emplace(type, seg_idx);
            active_chan_seg_dir.emplace(type, seg_idx, dir);
            sample_nodes_by_cost_dir.try_emplace({cost_idx, dir}, node);
        }
        REQUIRE(target_sink.is_valid());
        REQUIRE(same_side_sink.is_valid());
        REQUIRE(active_chan_seg.size() == 5);
        REQUIRE(active_chan_seg_dir.size() == 10);

        // 1. Verify MapLookahead collapsed 5D indexing and entry-by-entry equivalence.
        std::unique_ptr<RouterLookahead> map_lookahead = make_router_lookahead(
            vpr_setup.RoutingArch,
            e_router_lookahead::MAP,
            /*write_lookahead=*/"",
            /*read_lookahead=*/"",
            vpr_setup.Segments,
            /*is_flat=*/false,
            vpr_setup.RouterOpts.route_verbosity,
            vpr_setup.RouterOpts.device_model_warnings,
            vpr_setup.RouterOpts.router_lookahead_interposer_base_cut_multiplier);

        const util::WireSliceMap& map_slice_map = get_wire_cost_slice_map();
        // Dense would allocate 2 chan_types * 4 segments = 8 slices; active is 5.
        REQUIRE(map_slice_map.num_slices() == active_chan_seg.size());
        REQUIRE(f_wire_cost_map.dim_size(2) == active_chan_seg.size());
        REQUIRE(f_wire_cost_map.dim_size(2) < 2 * vpr_setup.Segments.size());

        // Inactive combinations (CHANX V4, CHANY H4, CHANX int_wire) must not exist in the slice map.
        REQUIRE(map_slice_map.slice_for_chan_seg(e_rr_type::CHANX, 1) == -1);
        REQUIRE(map_slice_map.slice_for_chan_seg(e_rr_type::CHANY, 0) == -1);
        REQUIRE(map_slice_map.slice_for_chan_seg(e_rr_type::CHANX, 3) == -1);
        REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANX, 1, 0, 0, 0, 0).valid());
        REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANY, 0, 0, 0, 0, 0).valid());
        REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANX, 3, 0, 0, 0, 0).valid());

        InterposerLookahead interposer_lookahead(rr_graph,
                                                 device_ctx.grid,
                                                 device_ctx,
                                                 vpr_setup.RouterOpts.router_lookahead_interposer_base_cut_multiplier);

        t_conn_cost_params params;
        params.criticality = 0.65f;

        // Every active (cost_index, direction) wire node must resolve to the exact collapsed slice entry.
        for (const auto& [cost_dir, wire_node] : sample_nodes_by_cost_dir) {
            const RRIndexedDataId cost_idx = cost_dir.first;
            const e_rr_type rr_type = rr_graph.node_type(wire_node);
            const int seg_idx = device_ctx.rr_indexed_data[cost_idx].seg_index;
            const int slice_idx = map_slice_map.slice_for_cost_index(cost_idx);
            REQUIRE(slice_idx >= 0);
            REQUIRE(slice_idx == map_slice_map.slice_for_chan_seg(rr_type, seg_idx));

            for (RRNodeId sink : {same_side_sink, target_sink}) {
                auto [dx, dy] = util::get_xy_deltas(wire_node, sink);
                dx = std::abs(dx);
                dy = std::abs(dy);
                const util::Cost_Entry table_entry = f_wire_cost_map[0][0][slice_idx][dx][dy];
                const util::Cost_Entry fn_entry = get_wire_cost_entry(rr_type, seg_idx, 0, dx, dy, 0);
                REQUIRE(table_entry.delay == fn_entry.delay);
                REQUIRE(table_entry.congestion == fn_entry.congestion);

                const auto [cut_delay, cut_cong] = interposer_lookahead.get_interposer_lookahead_cost(wire_node, sink);
                const float expected_delay = (table_entry.delay + cut_delay) * params.criticality;
                const float expected_cong = (table_entry.congestion + cut_cong) * (1.0f - params.criticality);

                const auto [got_delay, got_cong] = map_lookahead->get_expected_delay_and_cong(wire_node, sink, params, /*R_upstream=*/0.f);
                REQUIRE(got_delay == expected_delay);
                REQUIRE(got_cong == expected_cong);
            }
        }

#ifdef VTR_ENABLE_CAPNPROTO
        // 2. Verify MapLookahead serialization round-trip preserves all active queries and OPIN delays.
        write_router_lookahead(kLookaheadSerdesBin);
        std::unique_ptr<RouterLookahead> loaded_map_lookahead = make_router_lookahead(
            vpr_setup.RoutingArch,
            e_router_lookahead::MAP,
            /*write_lookahead=*/"",
            /*read_lookahead=*/kLookaheadSerdesBin,
            vpr_setup.Segments,
            /*is_flat=*/false,
            vpr_setup.RouterOpts.route_verbosity,
            vpr_setup.RouterOpts.device_model_warnings,
            vpr_setup.RouterOpts.router_lookahead_interposer_base_cut_multiplier);
        std::remove(kLookaheadSerdesBin);

        for (const auto& [cost_dir, wire_node] : sample_nodes_by_cost_dir) {
            (void)cost_dir;
            for (RRNodeId sink : {same_side_sink, target_sink}) {
                const auto [orig_d, orig_c] = map_lookahead->get_expected_delay_and_cong(wire_node, sink, params, 0.f);
                const auto [load_d, load_c] = loaded_map_lookahead->get_expected_delay_and_cong(wire_node, sink, params, 0.f);
                REQUIRE(load_d == orig_d);
                REQUIRE(load_c == orig_c);
            }
        }
        const t_physical_tile_type_ptr clb_type = device_ctx.grid.get_physical_type({2, 2, 0});
        REQUIRE(loaded_map_lookahead->get_opin_distance_min_delay(clb_type->index, {2, 2, 0}, {3, 3, 0})
                == map_lookahead->get_opin_distance_min_delay(clb_type->index, {2, 2, 0}, {3, 3, 0}));
#endif

        // 3. Verify SeparableLookahead collapsed 5D indexing and entry-by-entry equivalence.
        std::unique_ptr<RouterLookahead> sep_base = make_router_lookahead(
            vpr_setup.RoutingArch,
            e_router_lookahead::SEPARABLE,
            /*write_lookahead=*/"",
            /*read_lookahead=*/"",
            vpr_setup.Segments,
            /*is_flat=*/false,
            vpr_setup.RouterOpts.route_verbosity,
            vpr_setup.RouterOpts.device_model_warnings,
            vpr_setup.RouterOpts.router_lookahead_interposer_base_cut_multiplier);

        const auto& sep_lookahead = static_cast<const SeparableLookahead&>(*sep_base);
        const util::DirWireSliceMap& sep_slice_map = sep_lookahead.wire_slice_map();
        // Dense would allocate 2 chan_types * 4 segments * 3 dirs = 24 slices; active is 10.
        REQUIRE(sep_slice_map.num_slices() == active_chan_seg_dir.size());
        REQUIRE(sep_lookahead.x_wire_cost_map().dim_size(2) == active_chan_seg_dir.size());
        REQUIRE(sep_lookahead.y_wire_cost_map().dim_size(2) == active_chan_seg_dir.size());
        REQUIRE(sep_slice_map.num_slices() < 2 * vpr_setup.Segments.size() * 3);

        for (const auto& [cost_dir, wire_node] : sample_nodes_by_cost_dir) {
            const RRIndexedDataId cost_idx = cost_dir.first;
            const Direction dir = cost_dir.second;
            const int slice_idx = sep_slice_map.slice_for_cost_dir(cost_idx, dir);
            REQUIRE(slice_idx >= 0);
            REQUIRE(sep_slice_map.slice_for_cost_dir(cost_idx, Direction::BIDIR) == -1);

            const auto [from_x, from_y] = util::get_adjusted_rr_position(wire_node);
            for (RRNodeId sink : {same_side_sink, target_sink}) {
                const auto [to_x, to_y] = util::get_adjusted_rr_position(sink);
                const util::Cost_Entry x_entry = sep_lookahead.x_wire_cost_map()[0][0][slice_idx][from_x][to_x];
                const util::Cost_Entry y_entry = sep_lookahead.y_wire_cost_map()[0][0][slice_idx][from_y][to_y];

                const float sum_d = x_entry.delay + y_entry.delay;
                const float sum_c = x_entry.congestion + y_entry.congestion;

                const auto [got_d, got_c] = sep_base->get_expected_delay_and_cong(wire_node, sink, params, /*R_upstream=*/0.f);
                if (!std::isfinite(sum_d) || !std::isfinite(sum_c)
                    || sum_d == ROUTER_LOOKAHEAD_NO_PATH_SENTINEL
                    || sum_c == ROUTER_LOOKAHEAD_NO_PATH_SENTINEL) {
                    const auto [fallback_d, fallback_c] = map_lookahead->get_expected_delay_and_cong(wire_node, sink, params, 0.f);
                    REQUIRE(got_d == fallback_d);
                    REQUIRE(got_c == fallback_c);
                } else {
                    REQUIRE(got_d == sum_d * params.criticality);
                    REQUIRE(got_c == sum_c * (1.0f - params.criticality));
                }
            }
        }
    } catch (...) {
        vpr_free_all(arch, vpr_setup);
        std::remove(kCollapseArchFile);
        std::remove(kLookaheadSerdesBin);
        throw;
    }

    vpr_free_all(arch, vpr_setup);
    std::remove(kCollapseArchFile);
    std::remove(kLookaheadSerdesBin);
}

} // namespace

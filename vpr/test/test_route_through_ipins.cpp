#include "catch2/catch_test_macros.hpp"

#include "globals.h"
#include "physical_types.h"
#include "route_common.h"
#include "route_utils.h"
#include "router_delay_profiling.h"
#include "vpr_api.h"
#include "vpr_utils.h"

#include <algorithm>
#include <filesystem>

namespace {

// In this architecture a flip-flop whose LUT also drives a load outside the cluster can only leave the
// cluster through the LUT of another BLE in its "wire" mode, which lut_and_reg.blif needs.
constexpr const char kArchFile[] = "../../vtr_flow/arch/reg_test_archs/k4_N4_90nm_ff_feedback.xml";
constexpr const char kCircuitFile[] = "../../vtr_flow/benchmarks/microbenchmarks/lut_and_reg.blif";

/**
 * After flat-routing lut_and_reg.blif, checks the intra-cluster IPINs the connection routers may expand
 * outside the target's tile (RoutingContext::route_through_ipins): the inputs of the LUTs the packer put
 * in wire mode are among them, and the inputs of the LUTs holding logic, which the cluster crossbar's
 * feedback also reaches, are not.
 */
TEST_CASE("flat_router_route_through_ipins", "[vpr]") {
    t_options options;
    t_arch arch;
    t_vpr_setup vpr_setup;
    const char* argv[] = {
        "test_vpr",
        kArchFile,
        kCircuitFile,
        "--route_chan_width", "40",
        "--flat_routing", "on",
        "--timing_analysis", "off"};
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
    bool flow_succeeded = vpr_flow(vpr_setup, arch);
    REQUIRE(flow_succeeded);

    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;
    const ClusteredNetlist& clb_nlist = g_vpr_ctx.clustering().clb_nlist;
    const vtr::vector<RRNodeId, bool>& route_through_ipins = g_vpr_ctx.routing().route_through_ipins;
    REQUIRE(route_through_ipins.size() == rr_graph.num_nodes());
    const vtr::vector<RRNodeId, bool> recomputed = find_route_through_ipins(rr_graph);
    CHECK(std::equal(route_through_ipins.begin(), route_through_ipins.end(), recomputed.begin(), recomputed.end()));

    size_t num_wire_lut_inputs = 0;
    size_t num_logic_lut_inputs = 0;
    for (RRNodeId node : rr_graph.nodes()) {
        if (route_through_ipins[node]) {
            // Only intra-cluster IPINs are route-through IPINs
            CHECK(rr_graph.node_type(node) == e_rr_type::IPIN);
            CHECK(!is_inter_cluster_node(rr_graph, node));
        }
        if (rr_graph.node_type(node) != e_rr_type::IPIN || is_inter_cluster_node(rr_graph, node)) {
            continue;
        }

        auto [clb, pb_pin] = get_rr_node_cluster_blk_id_pb_graph_pin(node);
        REQUIRE(pb_pin != nullptr);
        const t_pb_graph_node* pb_node = pb_pin->parent_node;
        if (pb_node->pb_type->class_type != LUT_CLASS || pb_pin->port->type != IN_PORT) {
            continue;
        }
        // The primitive LUT inside a LUT pb_type: its inputs lead to SINKs only
        if (pb_node->is_primitive()) {
            CHECK(!route_through_ipins[node]);
            continue;
        }
        const t_pb* lut_pb = clb_nlist.block_pb(clb)->find_pb(pb_node);
        if (lut_pb == nullptr) {
            continue;
        }
        // The wire mode of a LUT is the mode without children
        REQUIRE(lut_pb->mode >= 0);
        REQUIRE(lut_pb->mode < pb_node->pb_type->num_modes);
        bool is_wire_mode = pb_node->pb_type->modes[lut_pb->mode].num_pb_type_children == 0;
        if (is_wire_mode) {
            num_wire_lut_inputs++;
            CHECK(route_through_ipins[node]);
        } else {
            num_logic_lut_inputs++;
            CHECK(!route_through_ipins[node]);
        }
    }
    // The circuit needs a route-through, and has LUTs holding logic
    CHECK(num_wire_lut_inputs > 0);
    CHECK(num_logic_lut_inputs > 0);

    free_routing_structs();
    vpr_free_all(arch, vpr_setup);

    // Remove the files the flow wrote
    for (const char* file : {"lut_and_reg.net", "lut_and_reg.net.post_routing", "lut_and_reg.place", "lut_and_reg.route",
                             "packing_pin_util.rpt", "chanx_occupancy.txt", "chany_occupancy.txt"}) {
        std::filesystem::remove(file);
    }
}

} // namespace

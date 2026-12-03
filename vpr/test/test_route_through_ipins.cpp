#include "catch2/catch_test_macros.hpp"

#include "globals.h"
#include "physical_types.h"
#include "route_common.h"
#include "route_utils.h"
#include "router_delay_profiling.h"
#include "vpr_api.h"
#include "vpr_utils.h"

#include <filesystem>

namespace {

// In this architecture a flip-flop whose LUT also drives a load outside the cluster can only leave the
// cluster through the LUT of another BLE in its "wire" mode, which lut_and_reg.blif needs.
constexpr const char kArchFile[] = "../../vtr_flow/arch/reg_test_archs/k4_N4_90nm_ff_feedback.xml";
constexpr const char kCircuitFile[] = "../../vtr_flow/benchmarks/microbenchmarks/lut_and_reg.blif";

/**
 * Flat-routes lut_and_reg.blif, which is only routable through a route-through, and checks the IPINs
 * recorded in DeviceContext::rr_route_through_nets: they are intra-cluster IPINs carrying their net in the
 * packer's routing, they include inputs of the LUT the packer put in wire mode and no input of a LUT
 * holding logic, and the router routes the net through them.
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
    const std::unordered_map<RRNodeId, AtomNetId>& route_through_nets = g_vpr_ctx.device().rr_route_through_nets;
    REQUIRE(!route_through_nets.empty());

    size_t num_wire_lut_inputs = 0;
    size_t num_routed_through = 0;
    for (const auto& [node, net] : route_through_nets) {
        // Only intra-cluster IPINs are recorded, with the net the packer routes through them
        REQUIRE(rr_graph.node_type(node) == e_rr_type::IPIN);
        REQUIRE(!is_inter_cluster_node(rr_graph, node));
        auto [clb, pb_pin] = get_rr_node_cluster_blk_id_pb_graph_pin(node);
        REQUIRE(pb_pin != nullptr);
        const t_pb_routes& pb_route = clb_nlist.block_pb(clb)->pb_route;
        REQUIRE(pb_route.count(pb_pin->pin_count_in_cluster) == 1);
        CHECK(pb_route[pb_pin->pin_count_in_cluster].atom_net_id == net);

        // A LUT's inputs are only recorded if it is in its wire mode (the mode without children)
        const t_pb_graph_node* pb_node = pb_pin->parent_node;
        if (pb_node->pb_type->class_type == LUT_CLASS) {
            CHECK(!pb_node->is_primitive());
            const t_pb* lut_pb = clb_nlist.block_pb(clb)->find_pb(pb_node);
            REQUIRE(lut_pb != nullptr);
            CHECK(pb_node->pb_type->modes[lut_pb->mode].num_pb_type_children == 0);
            num_wire_lut_inputs++;
        }

        // The router took the route-through
        const vtr::optional<RouteTree>& tree = get_route_tree_from_atom_net_id(net);
        REQUIRE(tree);
        for (const RouteTreeNode& rt_node : tree->all_nodes()) {
            if (rt_node.inode == node) {
                num_routed_through++;
                break;
            }
        }
    }
    CHECK(num_wire_lut_inputs > 0);
    CHECK(num_routed_through > 0);

    free_routing_structs();
    vpr_free_all(arch, vpr_setup);

    // Remove the files the flow wrote
    for (const char* file : {"lut_and_reg.net", "lut_and_reg.net.post_routing", "lut_and_reg.place", "lut_and_reg.route",
                             "packing_pin_util.rpt", "chanx_occupancy.txt", "chany_occupancy.txt"}) {
        std::filesystem::remove(file);
    }
}

} // namespace

#include "catch2/catch_test_macros.hpp"
#include "catch2/matchers/catch_matchers_string.hpp"

#include "read_xml_arch_file.h"
#include "rr_metadata.h"
#include "rr_graph_writer.h"
#include "arch_util.h"
#include "vpr_api.h"
#include "echo_files.h"
#include <cstring>
#include <fstream>
#include <random>
#include <vector>

namespace {

using Catch::Matchers::Equals;

static constexpr const char kArchFile[] = "test_read_arch_metadata.xml";
static constexpr const char kRrGraphFile[] = "test_read_rrgraph_metadata.xml";

TEST_CASE("read_arch_metadata", "[vpr]") {
    t_arch arch;
    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;

    xml_read_arch(kArchFile, /*timing_enabled=*/false,
                  &arch, physical_tile_types, logical_block_types, /*device_model_warnings=*/true);

    auto type_str = arch.strings.intern_string("type");
    auto pb_type_type = arch.strings.intern_string("pb_type_type");
    auto single = arch.strings.intern_string("single");
    auto mode_str = arch.strings.intern_string("mode");
    auto interconnect_str = arch.strings.intern_string("interconnect");

    bool found_perimeter_meta = false;
    bool found_single_meta = false;
    for (const auto& grid_def : arch.grid_layouts) {
        for (const auto& loc_def : grid_def.layers.at(0).loc_defs) {
            if (loc_def.block_type == "io") {
                REQUIRE(loc_def.meta != nullptr);
                REQUIRE(loc_def.meta->has(type_str));
                auto* value = loc_def.meta->one(type_str);
                REQUIRE(value != nullptr);
                CHECK_THAT(value->as_string().get(&arch.strings), Equals("io"));
                found_perimeter_meta = true;
            }

            if (loc_def.block_type == "clb" && loc_def.x.start_expr == "5" && loc_def.y.start_expr == "5") {
                REQUIRE(loc_def.meta != nullptr);
                REQUIRE(loc_def.meta->has(single));
                auto* value = loc_def.meta->one(single);
                REQUIRE(value != nullptr);
                CHECK_THAT(value->as_string().get(&arch.strings), Equals("clb"));
                found_single_meta = true;
            }
        }
    }

    CHECK(found_perimeter_meta);
    CHECK(found_single_meta);

    bool found_pb_type = false;
    bool found_mode = false;
    bool found_direct = false;

    for (const t_logical_block_type& type : logical_block_types) {
        if (type.name == "io") {
            found_pb_type = true;
            REQUIRE(type.pb_type != nullptr);
            REQUIRE(type.pb_type->meta.has(pb_type_type));
            auto* pb_type_value = type.pb_type->meta.one(pb_type_type);
            REQUIRE(pb_type_value != nullptr);
            CHECK_THAT(pb_type_value->as_string().get(&arch.strings), Equals("pb_type = io"));

            REQUIRE(!type.pb_type->is_primitive());
            REQUIRE(type.pb_type->modes != nullptr);

            for (int imode = 0; imode < type.pb_type->num_modes; ++imode) {
                if (strcmp("inpad", type.pb_type->modes[imode].name) == 0) {
                    found_mode = true;
                    const auto* mode = &type.pb_type->modes[imode];

                    REQUIRE(mode->meta.has(mode_str));
                    auto* mode_value = mode->meta.one(mode_str);
                    REQUIRE(mode_value != nullptr);
                    CHECK_THAT(mode_value->as_string().get(&arch.strings), Equals("inpad"));

                    CHECK(mode->num_interconnect > 0);
                    REQUIRE(mode->interconnect != nullptr);

                    for (int iint = 0; iint < mode->num_interconnect; ++iint) {
                        if (mode->interconnect[iint].name == "inpad") {
                            found_direct = true;
                            REQUIRE(mode->interconnect[iint].meta.has(interconnect_str));
                            auto* interconnect_value = mode->interconnect[iint].meta.one(interconnect_str);
                            REQUIRE(interconnect_value != nullptr);
                            CHECK_THAT(interconnect_value->as_string().get(&arch.strings), Equals("inpad_iconnect"));
                            break;
                        }
                    }
                    break;
                }
            }
            break;
        }
    }

    CHECK(found_pb_type);
    CHECK(found_mode);
    CHECK(found_direct);

    free_type_descriptors(logical_block_types);
    free_type_descriptors(physical_tile_types);
    free_arch(&arch);
}

TEST_CASE("read_rr_graph_metadata", "[vpr]") {
    /* TODO: All the inode should use RRNodeId */
    int src_inode = -1;
    int sink_inode = -1;
    short switch_id = -1;

    {
        t_vpr_setup vpr_setup;
        t_arch arch;
        t_options options;
        const char* argv[] = {
            "test_vpr",
            kArchFile,
            "wire.eblif",
            "--route_chan_width",
            "100"};
        vpr_init(sizeof(argv) / sizeof(argv[0]), argv,
                 &options, &vpr_setup, &arch);
        vpr_setup.RouterOpts.read_rr_edge_metadata = true;
        vpr_create_device(vpr_setup, arch);

        const auto& device_ctx = g_vpr_ctx.device();
        auto& mutable_device_ctx = g_vpr_ctx.mutable_device();
        const auto& rr_graph = device_ctx.rr_graph;
        auto& rr_graph_builder = mutable_device_ctx.rr_graph_builder;
        bool echo_enabled = getEchoEnabled() && isEchoFileEnabled(E_ECHO_RR_GRAPH_INDEXED_DATA);
        const char* echo_file_name = getEchoFileName(E_ECHO_RR_GRAPH_INDEXED_DATA);

        for (RRNodeId inode : device_ctx.rr_graph.nodes()) {
            if ((rr_graph.node_type(inode) == e_rr_type::CHANX || rr_graph.node_type(inode) == e_rr_type::CHANY) && rr_graph.num_edges(inode) > 0) {
                src_inode = size_t(inode);
                break;
            }
        }

        REQUIRE(src_inode >= 0);
        sink_inode = size_t(rr_graph.edge_sink_node(RRNodeId(src_inode), 0));
        switch_id = rr_graph.edge_switch(RRNodeId(src_inode), 0);

        vpr::add_rr_node_metadata(rr_graph_builder.rr_node_metadata(), src_inode, "node", "test node", device_ctx.arch);
        vpr::add_rr_edge_metadata(rr_graph_builder.rr_edge_metadata(), src_inode, sink_inode, switch_id, "edge", "test edge", device_ctx.arch);

        write_rr_graph(&mutable_device_ctx.rr_graph_builder,
                       &mutable_device_ctx.rr_graph,
                       device_ctx.physical_tile_types,
                       &mutable_device_ctx.rr_indexed_data,
                       mutable_device_ctx.rr_rc_data,
                       device_ctx.grid,
                       device_ctx.arch_switch_inf,
                       device_ctx.arch,
                       &mutable_device_ctx.chan_width,
                       kRrGraphFile,
                       echo_enabled,
                       echo_file_name,
                       vpr_setup.RouterOpts.route_verbosity,
                       false,
                       vpr_setup.RouterOpts.device_model_warnings);
        vpr_free_all(arch, vpr_setup);
    }

    REQUIRE(src_inode != -1);
    REQUIRE(sink_inode != -1);
    REQUIRE(switch_id != -1);

    t_vpr_setup vpr_setup;
    t_arch arch;
    t_options options;
    const char* argv[] = {
        "test_vpr",
        kArchFile,
        "wire.eblif",
        "--route_chan_width",
        "100",
        "--reorder_rr_graph_nodes_seed",
        "1",
        "--reorder_rr_graph_nodes_algorithm",
        "random_shuffle", // Tests node reordering with metadata
        "--read_rr_graph",
        kRrGraphFile,
    };

    vpr_init(sizeof(argv) / sizeof(argv[0]), argv,
             &options, &vpr_setup, &arch);
    vpr_setup.RouterOpts.read_rr_edge_metadata = true;
    vpr_create_device(vpr_setup, arch);

    const auto& device_ctx = g_vpr_ctx.device();

    // recompute ordering from 'random_shuffle'
    std::vector<int> src_order(device_ctx.rr_graph.num_nodes()); // new id -> old id
    std::iota(src_order.begin(), src_order.end(), 0);            // Initialize to [0, 1, 2 ...]
    std::mt19937 g(1);
    std::shuffle(src_order.begin(), src_order.end(), g);

    CHECK(device_ctx.rr_graph_builder.rr_node_metadata_size() == 1);
    CHECK(device_ctx.rr_graph_builder.rr_edge_metadata_size() == 1);

    auto node = arch.strings.intern_string("node");
    auto edge = arch.strings.intern_string("edge");

    for (const auto& node_meta : device_ctx.rr_graph.rr_node_metadata_data()) {
        CHECK(src_order[node_meta.first] == src_inode);
        REQUIRE(node_meta.second.has(node));
        auto* value = node_meta.second.one(node);
        REQUIRE(value != nullptr);
        CHECK_THAT(value->as_string().get(&arch.strings), Equals("test node"));
    }

    for (const auto& edge_meta : device_ctx.rr_graph.rr_edge_metadata_data()) {
        CHECK(src_order[std::get<0>(edge_meta.first)] == src_inode);
        CHECK(src_order[std::get<1>(edge_meta.first)] == sink_inode);
        CHECK(std::get<2>(edge_meta.first) == switch_id);

        REQUIRE(edge_meta.second.has(edge));
        auto* value = edge_meta.second.one(edge);
        REQUIRE(value != nullptr);
        CHECK_THAT(value->as_string().get(&arch.strings), Equals("test edge"));
    }
    vpr_free_all(arch, vpr_setup);
}

TEST_CASE("read_rr_edge_override", "[vpr]") {

    const std::string RR_GRAPH_NAME = "test_read_rr_edge_override";
    const std::string RR_EDGE_OVERRIDE_FILENAME = "test_read_rr_edge_override.txt";
    const std::array<std::string, 2> file_extensions{".xml", ".bin"};

    // We test both xml and binary file formats
    for (const std::string& file_extension : file_extensions) {
        std::string rr_graph_filename = RR_GRAPH_NAME + file_extension;
        std::string overridden_rr_graph_filename = RR_GRAPH_NAME + "_overridden" + file_extension;

        RRNodeId src_inode = RRNodeId::INVALID();
        RRNodeId sink_inode = RRNodeId::INVALID();
        short switch_id = -1;

        { // Generate an RR graph and write it out
            t_vpr_setup vpr_setup;
            t_arch arch;
            t_options options;
            const char* argv[] = {
                "test_vpr",
                kArchFile,
                "wire.eblif",
                "--route_chan_width",
                "100"};
            vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
            vpr_create_device(vpr_setup, arch);

            const auto& device_ctx = g_vpr_ctx.device();
            auto& mutable_device_ctx = g_vpr_ctx.mutable_device();
            const auto& rr_graph = device_ctx.rr_graph;
            bool echo_enabled = getEchoEnabled() && isEchoFileEnabled(E_ECHO_RR_GRAPH_INDEXED_DATA);
            const char* echo_file_name = getEchoFileName(E_ECHO_RR_GRAPH_INDEXED_DATA);

            for (const RRNodeId inode : device_ctx.rr_graph.nodes()) {
                if ((rr_graph.node_type(inode) == e_rr_type::CHANX || rr_graph.node_type(inode) == e_rr_type::CHANY) && rr_graph.num_edges(inode) > 0) {
                    src_inode = inode;
                    break;
                }
            }

            REQUIRE(src_inode.is_valid());
            sink_inode = rr_graph.edge_sink_node(RRNodeId(src_inode), 0);
            switch_id = rr_graph.edge_switch(RRNodeId(src_inode), 0);

            write_rr_graph(&mutable_device_ctx.rr_graph_builder,
                           &mutable_device_ctx.rr_graph,
                           device_ctx.physical_tile_types,
                           &mutable_device_ctx.rr_indexed_data,
                           mutable_device_ctx.rr_rc_data,
                           device_ctx.grid,
                           device_ctx.arch_switch_inf,
                           device_ctx.arch,
                           &mutable_device_ctx.chan_width,
                           rr_graph_filename.c_str(),
                           echo_enabled,
                           echo_file_name,
                           vpr_setup.RouterOpts.route_verbosity,
                           false,
                           vpr_setup.RouterOpts.device_model_warnings);

            vpr_free_all(arch, vpr_setup);
        }

        REQUIRE(src_inode.is_valid());
        REQUIRE(sink_inode.is_valid());
        REQUIRE(switch_id != -1);

        { // Override edge attributes
            t_vpr_setup vpr_setup;
            t_arch arch;
            t_options options;
            const char* argv[] = {
                "test_vpr",
                kArchFile,
                "wire.eblif",
                "--route_chan_width",
                "100",
                "--read_rr_graph",
                rr_graph_filename.c_str(),
                "--read_rr_edge_override",
                RR_EDGE_OVERRIDE_FILENAME.c_str()};

            vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
            vpr_create_device(vpr_setup, arch);

            const auto& device_ctx = g_vpr_ctx.device();
            auto& mutable_device_ctx = g_vpr_ctx.mutable_device();
            bool echo_enabled = getEchoEnabled() && isEchoFileEnabled(E_ECHO_RR_GRAPH_INDEXED_DATA);
            const char* echo_file_name = getEchoFileName(E_ECHO_RR_GRAPH_INDEXED_DATA);

            write_rr_graph(&mutable_device_ctx.rr_graph_builder,
                           &mutable_device_ctx.rr_graph,
                           device_ctx.physical_tile_types,
                           &mutable_device_ctx.rr_indexed_data,
                           mutable_device_ctx.rr_rc_data,
                           device_ctx.grid,
                           device_ctx.arch_switch_inf,
                           device_ctx.arch,
                           &mutable_device_ctx.chan_width,
                           overridden_rr_graph_filename.c_str(),
                           echo_enabled,
                           echo_file_name,
                           vpr_setup.RouterOpts.route_verbosity,
                           false,
                           vpr_setup.RouterOpts.device_model_warnings);

            vpr_free_all(arch, vpr_setup);
        }

        { // Verify overridden values
            t_vpr_setup vpr_setup;
            t_arch arch;
            t_options options;
            const char* argv[] = {
                "test_vpr",
                kArchFile,
                "wire.eblif",
                "--route_chan_width",
                "100",
                "--read_rr_graph",
                overridden_rr_graph_filename.c_str()};

            vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
            vpr_create_device(vpr_setup, arch);

            const auto& device_ctx = g_vpr_ctx.device();
            const auto& rr_graph = device_ctx.rr_graph;

            // Returns the switch used by the given edge
            auto edge_switch_inf = [&rr_graph](RREdgeId edge_id) -> const t_rr_switch_inf& {
                return rr_graph.rr_switch_inf((RRSwitchId)rr_graph.edge_switch(edge_id));
            };
            auto check_edge_delays = [&edge_switch_inf](RREdgeId edge_id, float Tdel_min, float Tdel_max) {
                const t_rr_switch_inf& sw = edge_switch_inf(edge_id);
                REQUIRE(sw.Tdel_min == Tdel_min);
                REQUIRE(sw.Tdel_max == Tdel_max);
            };

            // A single delay is used as both the min and max delay
            check_edge_delays((RREdgeId)12, 5.9e-11f, 5.9e-11f);
            check_edge_delays((RREdgeId)1586, 4.2e-11f, 4.2e-11f);
            check_edge_delays((RREdgeId)1111, 7.1e-11f, 7.1e-11f);
            check_edge_delays((RREdgeId)1324, 9.4e-11f, 9.4e-11f);
            check_edge_delays(rr_graph.rr_nodes().edge_id((RRNodeId)645, (RRNodeId)127), 7.3e-11f, 7.3e-11f);
            check_edge_delays(rr_graph.rr_nodes().edge_id((RRNodeId)544, (RRNodeId)45), 8.3e-11f, 8.3e-11f);
            check_edge_delays(rr_graph.rr_nodes().edge_id((RRNodeId)37, (RRNodeId)511), 9.5e-11f, 9.5e-11f);

            // Separate min and max delays
            check_edge_delays((RREdgeId)100, 4.0e-11f, 6.0e-11f);
            check_edge_delays((RREdgeId)200, 5.0e-11f, 6.0e-11f);
            check_edge_delays((RREdgeId)300, 0.f, 6.5e-11f);
            check_edge_delays((RREdgeId)400, 7.7e-11f, 7.7e-11f);
            check_edge_delays(rr_graph.rr_nodes().edge_id((RRNodeId)591, (RRNodeId)347), 7.5e-11f, 7.9e-11f);

            // Switches that only differ in their min delay are not merged
            REQUIRE(rr_graph.edge_switch((RREdgeId)100) != rr_graph.edge_switch((RREdgeId)200));

            // A single delay replaces both the min and max delay of a switch with separate min and max delays
            check_edge_delays((RREdgeId)500, 6.6e-11f, 6.6e-11f);

            vpr_free_all(arch, vpr_setup);
        }
    }
}

// An edge whose delay is overridden gets a new switch. Its metadata is keyed by
// (source node, sink node, switch), so it must be re-keyed to the new switch,
// both in memory and when the overridden RR graph is written out.
TEST_CASE("read_rr_edge_override_keeps_edge_metadata", "[vpr]") {
    const std::string rr_graph_filename = "test_read_rr_edge_override_metadata.xml";
    const std::string overridden_rr_graph_filename = "test_read_rr_edge_override_metadata_overridden.xml";
    const std::string rr_edge_override_filename = "test_read_rr_edge_override_metadata.txt";
    // No switch in the architecture has this delay, so the override creates a new switch
    constexpr float kOverrideTdel = 1.234e-11f;

    RRNodeId src_inode = RRNodeId::INVALID();
    RRNodeId sink_inode = RRNodeId::INVALID();
    short orig_switch_id = -1;

    { // Generate an RR graph, attach metadata to one edge and write it out
        t_vpr_setup vpr_setup;
        t_arch arch;
        t_options options;
        const char* argv[] = {
            "test_vpr",
            kArchFile,
            "wire.eblif",
            "--route_chan_width",
            "100"};
        vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
        vpr_setup.RouterOpts.read_rr_edge_metadata = true;
        vpr_create_device(vpr_setup, arch);

        const DeviceContext& device_ctx = g_vpr_ctx.device();
        DeviceContext& mutable_device_ctx = g_vpr_ctx.mutable_device();
        const RRGraphView& rr_graph = device_ctx.rr_graph;
        bool echo_enabled = getEchoEnabled() && isEchoFileEnabled(E_ECHO_RR_GRAPH_INDEXED_DATA);
        const char* echo_file_name = getEchoFileName(E_ECHO_RR_GRAPH_INDEXED_DATA);

        for (const RRNodeId inode : rr_graph.nodes()) {
            if ((rr_graph.node_type(inode) == e_rr_type::CHANX || rr_graph.node_type(inode) == e_rr_type::CHANY) && rr_graph.num_edges(inode) > 0) {
                src_inode = inode;
                break;
            }
        }
        REQUIRE(src_inode.is_valid());
        sink_inode = rr_graph.edge_sink_node(src_inode, 0);
        orig_switch_id = rr_graph.edge_switch(src_inode, 0);

        vpr::add_rr_edge_metadata(mutable_device_ctx.rr_graph_builder.rr_edge_metadata(),
                                  size_t(src_inode), size_t(sink_inode), orig_switch_id,
                                  "fasm_features", "test edge", device_ctx.arch);

        write_rr_graph(&mutable_device_ctx.rr_graph_builder,
                       &mutable_device_ctx.rr_graph,
                       device_ctx.physical_tile_types,
                       &mutable_device_ctx.rr_indexed_data,
                       mutable_device_ctx.rr_rc_data,
                       device_ctx.grid,
                       device_ctx.arch_switch_inf,
                       device_ctx.arch,
                       &mutable_device_ctx.chan_width,
                       rr_graph_filename.c_str(),
                       echo_enabled,
                       echo_file_name,
                       vpr_setup.RouterOpts.route_verbosity,
                       false,
                       vpr_setup.RouterOpts.device_model_warnings);
        vpr_free_all(arch, vpr_setup);
    }

    {
        std::ofstream override_file(rr_edge_override_filename);
        override_file << "(" << size_t(src_inode) << ", " << size_t(sink_inode) << ") " << kOverrideTdel << "\n";
    }

    // Returns the metadata value of the edge from src_inode to sink_inode, or nullptr if it has none
    auto find_edge_metadata = [&](const t_arch& arch) -> const t_metadata_value* {
        const DeviceContext& device_ctx = g_vpr_ctx.device();
        const RREdgeId edge = device_ctx.rr_graph.rr_nodes().edge_id(src_inode, sink_inode);
        REQUIRE(edge.is_valid());
        return vpr::rr_edge_metadata(device_ctx.rr_graph_builder,
                                     size_t(src_inode), size_t(sink_inode),
                                     device_ctx.rr_graph.edge_switch(edge),
                                     arch.strings.intern_string("fasm_features"));
    };

    { // Override the edge's delay: the metadata must follow the edge to its new switch
        t_vpr_setup vpr_setup;
        t_arch arch;
        t_options options;
        const char* argv[] = {
            "test_vpr",
            kArchFile,
            "wire.eblif",
            "--route_chan_width",
            "100",
            "--read_rr_graph",
            rr_graph_filename.c_str(),
            "--read_rr_edge_override",
            rr_edge_override_filename.c_str()};
        vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
        vpr_setup.RouterOpts.read_rr_edge_metadata = true;
        vpr_create_device(vpr_setup, arch);

        const DeviceContext& device_ctx = g_vpr_ctx.device();
        DeviceContext& mutable_device_ctx = g_vpr_ctx.mutable_device();
        const RRGraphView& rr_graph = device_ctx.rr_graph;

        // The override must have moved the edge to another switch
        const RREdgeId edge = rr_graph.rr_nodes().edge_id(src_inode, sink_inode);
        REQUIRE(edge.is_valid());
        REQUIRE(rr_graph.edge_switch(edge) != orig_switch_id);
        REQUIRE(rr_graph.rr_switch_inf((RRSwitchId)rr_graph.edge_switch(edge)).Tdel_max == kOverrideTdel);

        const t_metadata_value* value = find_edge_metadata(arch);
        REQUIRE(value != nullptr);
        CHECK_THAT(value->as_string().get(&arch.strings), Equals("test edge"));

        bool echo_enabled = getEchoEnabled() && isEchoFileEnabled(E_ECHO_RR_GRAPH_INDEXED_DATA);
        const char* echo_file_name = getEchoFileName(E_ECHO_RR_GRAPH_INDEXED_DATA);
        write_rr_graph(&mutable_device_ctx.rr_graph_builder,
                       &mutable_device_ctx.rr_graph,
                       device_ctx.physical_tile_types,
                       &mutable_device_ctx.rr_indexed_data,
                       mutable_device_ctx.rr_rc_data,
                       device_ctx.grid,
                       device_ctx.arch_switch_inf,
                       device_ctx.arch,
                       &mutable_device_ctx.chan_width,
                       overridden_rr_graph_filename.c_str(),
                       echo_enabled,
                       echo_file_name,
                       vpr_setup.RouterOpts.route_verbosity,
                       false,
                       vpr_setup.RouterOpts.device_model_warnings);
        vpr_free_all(arch, vpr_setup);
    }

    { // The written overridden RR graph must still carry the metadata
        t_vpr_setup vpr_setup;
        t_arch arch;
        t_options options;
        const char* argv[] = {
            "test_vpr",
            kArchFile,
            "wire.eblif",
            "--route_chan_width",
            "100",
            "--read_rr_graph",
            overridden_rr_graph_filename.c_str()};
        vpr_init(sizeof(argv) / sizeof(argv[0]), argv, &options, &vpr_setup, &arch);
        vpr_setup.RouterOpts.read_rr_edge_metadata = true;
        vpr_create_device(vpr_setup, arch);

        const t_metadata_value* value = find_edge_metadata(arch);
        REQUIRE(value != nullptr);
        CHECK_THAT(value->as_string().get(&arch.strings), Equals("test edge"));

        vpr_free_all(arch, vpr_setup);
    }
}

} // namespace

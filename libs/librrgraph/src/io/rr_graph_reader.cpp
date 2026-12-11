/* This function loads in a routing resource graph written in xml format
 * into vpr when the option --read_rr_graph <file name> is specified.
 * When it is not specified the build_rr_graph function is then called.
 * This is done using the libpugixml library. This is useful
 * when specific routing resources should remain constant or when
 * some information left out in the architecture can be specified
 * in the routing resource graph. The routing resource graph file is
 * contained in a <rr_graph> tag. Its subtags describe the rr graph's
 * various features such as nodes, edges, and segments. Information such
 * as blocks, grids, and segments are verified with the architecture
 * to ensure it matches. An error will through if any feature does not match.
 * Other elements such as edges, nodes, and switches
 * are overwritten by the rr graph file if one is specified. If an optional
 * identifier such as capacitance is not specified, it is set to 0 */

#include "rr_graph_reader.h"

#include "rr_graph_uxsdcxx_serializer.h"
#include "rr_graph_uxsdcxx.h"

#include <fstream>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "vtr_time.h"
#include "vpr_error.h"
#include "pugixml.hpp"
#include "pugixml_util.hpp"

#ifdef VTR_ENABLE_CAPNPROTO
#include <capnp/schema.h>
#include "rr_graph_uxsdcxx_capnp.h"
#include "mmap_file.h"
#endif

/**
 * @brief Parses a line from the RR edge delay override file.
 *
 * @details Expected formats:
 *          edge_id Tdel
 *          edge_id Tdel_min Tdel_max
 *          (source_node_id, sink_node_id) Tdel
 *          (source_node_id, sink_node_id) Tdel_min Tdel_max
 *
 *          With a single delay, it is used as both the min and max delay.
 *          The second delay is optional: if no number follows the first
 *          delay, the line has a single delay.
 *
 * @param line The line to parse.
 * @param rr_graph The RR graph for edge lookup using source-sink nodes.
 * @return A tuple containing the ID of the RR edge and its overridden Tdel_min and Tdel_max (intrinsic delays).
 */
static std::tuple<RREdgeId, float, float> process_rr_edge_override(const std::string& line,
                                                                   const RRGraphView& rr_graph);

/**
 * @brief Moves the metadata of edges whose switch was overridden to their new switch.
 *
 * @details Edge metadata (e.g. FASM features) is keyed by (source node, sink node, switch ID).
 *          When an override gives an edge a new switch, the metadata stays under the old key
 *          and lookups by the edge's current switch miss it. This function re-keys it.
 *          It is a fatal error if two edges with metadata between the same pair of nodes end up
 *          on the same switch, since their metadata would then be merged.
 *
 * @param filename The edge override file, used in error messages.
 * @param original_edge_switch The switch each overridden edge had before any override was applied.
 * @param rr_graph_builder Provides the edge metadata to re-key.
 * @param rr_graph Provides read only access to RR graph.
 */
static void remap_overridden_edge_metadata(std::string_view filename,
                                           const std::unordered_map<RREdgeId, RRSwitchId>& original_edge_switch,
                                           RRGraphBuilder& rr_graph_builder,
                                           const RRGraphView& rr_graph);

/************************ Subroutine definitions ****************************/
/* loads the given RR_graph file into the appropriate data structures
 * as specified by read_rr_graph_name. Set up correct routing data
 * structures as well*/

/**FIXME: To make rr_graph_reader independent of vpr_context, the below
 * parameters are a workaround to passing the data structures of DeviceContext. 
 * Needs a solution to reduce the number of parameters passed in.*/

void load_rr_file(RRGraphBuilder* rr_graph_builder,
                  RRGraphView* rr_graph,
                  const std::vector<t_physical_tile_type>& physical_tile_types,
                  const std::vector<t_segment_inf>& segment_inf,
                  vtr::vector<RRIndexedDataId, t_rr_indexed_data>* rr_indexed_data,
                  RRRCData& rr_rc_data,
                  const DeviceGrid& grid,
                  const std::vector<t_arch_switch_inf>& arch_switch_inf,
                  e_graph_type graph_type,
                  const t_arch* arch,
                  t_chan_width* chan_width,
                  e_base_cost_type base_cost_type,
                  const char* read_rr_graph_name,
                  std::string* loaded_rr_graph_filename,
                  bool read_edge_metadata,
                  bool do_check_rr_graph,
                  bool echo_enabled,
                  const char* echo_file_name,
                  int route_verbosity,
                  bool is_flat,
                  bool device_model_warnings) {
    vtr::ScopedStartFinishTimer timer("Loading routing resource graph");

    size_t num_segments = segment_inf.size();
    rr_graph_builder->reserve_segments(num_segments);
    for (size_t iseg = 0; iseg < num_segments; ++iseg) {
        rr_graph_builder->add_rr_segment(segment_inf[(iseg)]);
    }

    if (graph_type == e_graph_type::UNIDIR_TILEABLE) {
        rr_graph_builder->set_tileable(true);
    }

    // If Cap'n Proto is enabled, a unique ID is assigned to the schema used to serialize the RR graph.
    // This ID is used to verify that the schema used to serialize the RR graph matches the
    // schema being used to deserialize it.
    // If Cap'n Proto is not enabled, the schema ID is 0 and no schema ID check is performed.
    unsigned long schema_file_id = 0;
#ifdef VTR_ENABLE_CAPNPROTO
    ::capnp::Schema schema = ::capnp::Schema::from<ucap::RrGraph>();
    schema_file_id = schema.getProto().getScopeId();
    VTR_LOGV(route_verbosity > 1, "Schema file ID: 0x%016lx\n", schema_file_id);
#else
    // Suppress the warning about unused variable 'route_verbosity'
    (void)route_verbosity;
#endif

    RrGraphSerializer reader(
        graph_type,
        base_cost_type,
        do_check_rr_graph,
        read_rr_graph_name,
        loaded_rr_graph_filename,
        read_edge_metadata,
        echo_enabled,
        echo_file_name,
        chan_width,
        &rr_graph_builder->rr_nodes(),
        rr_graph_builder,
        rr_graph,
        &rr_graph_builder->rr_switch(),
        rr_indexed_data,
        rr_rc_data,
        arch_switch_inf,
        rr_graph->rr_segments(),
        physical_tile_types,
        grid,
        &rr_graph_builder->rr_node_metadata(),
        &rr_graph_builder->rr_edge_metadata(),
        &arch->strings,
        schema_file_id,
        is_flat,
        route_verbosity,
        device_model_warnings);

    if (vtr::check_file_name_extension(read_rr_graph_name, ".xml")) {
        try {
            std::ifstream file(read_rr_graph_name);
            void* context;
            uxsd::load_rr_graph_xml(reader, context, read_rr_graph_name, file);
        } catch (pugiutil::XmlError& e) {
            vpr_throw(VPR_ERROR_ROUTE, read_rr_graph_name, e.line(), "%s", e.what());
        }
#ifdef VTR_ENABLE_CAPNPROTO
    } else if (vtr::check_file_name_extension(read_rr_graph_name, ".bin")) {
        MmapFile f(read_rr_graph_name);
        void* context;
        uxsd::load_rr_graph_capnp(reader, f.getData(), context, read_rr_graph_name);
#endif
    } else {
        VTR_LOG_WARN(
            "RR graph file '%s' may be in incorrect format. "
            "Expecting .xml or .bin format\n",
            read_rr_graph_name);
    }
}

static std::tuple<RREdgeId, float, float> process_rr_edge_override(const std::string& line,
                                                                   const RRGraphView& rr_graph) {
    std::istringstream iss(line);
    char ch;
    RREdgeId edge_id;

    if (std::isdigit(line[0])) {
        // Line starts with an integer
        int first;
        iss >> first;
        edge_id = (RREdgeId)first;
    } else if (line[0] == '(') {
        // Line starts with (first, second)
        int first, second;
        iss >> ch >> first >> ch >> second >> ch;

        RRNodeId src_node_id = RRNodeId(first);
        RRNodeId sink_node_id = RRNodeId(second);

        edge_id = rr_graph.rr_nodes().edge_id(src_node_id, sink_node_id);

        VTR_LOGV_ERROR(!edge_id.is_valid(),
                       "Couldn't find an edge connecting node %d to node %d\n",
                       src_node_id,
                       sink_node_id);

    } else {
        VTR_LOG_ERROR("Invalid line format:  %s\n", line.c_str());
    }

    float overridden_Tdel;
    if (!(iss >> overridden_Tdel)) {
        VTR_LOG_ERROR("Couldn't parse the overridden delay in this line:  %s\n", line.c_str());
    }

    // An optional second delay gives separate min and max delays
    float overridden_Tdel_max;
    if (iss >> overridden_Tdel_max) {
        return {edge_id, overridden_Tdel, overridden_Tdel_max};
    }

    return {edge_id, overridden_Tdel, overridden_Tdel};
}

void load_rr_edge_delay_overrides(std::string_view filename,
                                  RRGraphBuilder& rr_graph_builder,
                                  const RRGraphView& rr_graph) {
    std::ifstream file(filename.data());
    VTR_LOGV_ERROR(!file, "Failed to open the RR edge override file: %s\n", filename.data());

    std::unordered_map<t_rr_switch_inf, RRSwitchId, t_rr_switch_inf::Hasher> unique_switch_info;
    for (const auto& [rr_sw_idx, sw] : rr_graph.rr_switch().pairs()) {
        unique_switch_info.insert({sw, rr_sw_idx});
    }

    // The switch of each overridden edge before its first override, used to re-key its metadata
    std::unordered_map<RREdgeId, RRSwitchId> original_edge_switch;

    std::string line;
    int line_num = 0;

    while (std::getline(file, line)) {
        line_num++;
        if (line[0] == '#') {
            continue; // Ignore lines starting with '#'
        }

        if (!line.empty()) {
            const auto [edge_id, overridden_Tdel_min, overridden_Tdel_max] = process_rr_edge_override(line, rr_graph);
            if (overridden_Tdel_min > overridden_Tdel_max) {
                vpr_throw(VPR_ERROR_ROUTE, filename.data(), line_num,
                          "Overridden Tdel_min (%g) should not be larger than Tdel_max (%g)\n",
                          overridden_Tdel_min, overridden_Tdel_max);
            }

            RRSwitchId curr_switch_id = (RRSwitchId)rr_graph.edge_switch(edge_id);
            t_rr_switch_inf switch_override_info = rr_graph.rr_switch_inf(curr_switch_id);

            // An edge may be overridden more than once: only its first switch is its original one
            original_edge_switch.try_emplace(edge_id, curr_switch_id);

            // A single delay replaces both the min and max delay of the switch
            switch_override_info.Tdel_min = overridden_Tdel_min;
            switch_override_info.Tdel_max = overridden_Tdel_max;

            RRSwitchId new_switch_id;
            auto it = unique_switch_info.find(switch_override_info);
            if (it == unique_switch_info.end()) {
                new_switch_id = rr_graph_builder.add_rr_switch(switch_override_info);
                unique_switch_info.insert({switch_override_info, new_switch_id});
            } else {
                new_switch_id = it->second;
            }
            rr_graph_builder.override_edge_switch(edge_id, new_switch_id);
        }
    }

    remap_overridden_edge_metadata(filename, original_edge_switch, rr_graph_builder, rr_graph);
}

static void remap_overridden_edge_metadata(std::string_view filename,
                                           const std::unordered_map<RREdgeId, RRSwitchId>& original_edge_switch,
                                           RRGraphBuilder& rr_graph_builder,
                                           const RRGraphView& rr_graph) {
    // (source node, sink node, switch) of an edge
    using t_edge_key = std::tuple<RRNodeId, RRNodeId, RRSwitchId>;
    // The same key in the form the edge metadata storage uses
    using t_metadata_key = std::tuple<int, int, short>;

    auto to_metadata_key = [](const t_edge_key& key) -> t_metadata_key {
        return {int(size_t(std::get<0>(key))), int(size_t(std::get<1>(key))), short(size_t(std::get<2>(key)))};
    };
    auto to_edge_key = [](const t_metadata_key& key) -> t_edge_key {
        return {RRNodeId(std::get<0>(key)), RRNodeId(std::get<1>(key)), RRSwitchId(std::get<2>(key))};
    };
    auto has_metadata = [&](const t_edge_key& key) -> bool {
        return rr_graph_builder.find_rr_edge_metadata(to_metadata_key(key)) != rr_graph_builder.end_rr_edge_metadata();
    };

    if (original_edge_switch.empty() || rr_graph_builder.rr_edge_metadata_size() == 0) {
        return;
    }

    // Old key -> new key, for edges with metadata whose switch changed
    std::map<t_edge_key, t_edge_key> key_map;
    for (const auto& [edge_id, orig_switch] : original_edge_switch) {
        const RRSwitchId new_switch = RRSwitchId(rr_graph.edge_switch(edge_id));
        if (new_switch == orig_switch) {
            continue;
        }

        const RRNodeId src_node = rr_graph.edge_src_node(edge_id);
        const RRNodeId sink_node = rr_graph.edge_sink_node(edge_id);
        const t_edge_key old_key = std::make_tuple(src_node, sink_node, orig_switch);
        if (!has_metadata(old_key)) {
            continue;
        }

        const t_edge_key new_key = std::make_tuple(src_node, sink_node, new_switch);
        const auto [it, inserted] = key_map.emplace(old_key, new_key);
        if (!inserted && it->second != new_key) {
            vpr_throw(VPR_ERROR_ROUTE, filename.data(), 0,
                      "Parallel edges from node %zu to node %zu with switch %zu were overridden to different switches (%zu and %zu); "
                      "their metadata can no longer be told apart\n",
                      size_t(src_node), size_t(sink_node), size_t(orig_switch), size_t(std::get<2>(it->second)), size_t(new_switch));
        }
    }

    // Two edges with metadata must not end up with the same key, or their metadata would be merged
    std::set<t_edge_key> new_keys;
    for (const auto& [old_key, new_key] : key_map) {
        const bool collides_with_remapped = !new_keys.insert(new_key).second;
        const bool collides_with_unmoved = key_map.count(new_key) == 0 && has_metadata(new_key);
        if (collides_with_remapped || collides_with_unmoved) {
            vpr_throw(VPR_ERROR_ROUTE, filename.data(), 0,
                      "After the delay overrides, more than one edge from node %zu to node %zu with metadata uses switch %zu; "
                      "their metadata can no longer be told apart\n",
                      size_t(std::get<0>(new_key)), size_t(std::get<1>(new_key)), size_t(std::get<2>(new_key)));
        }
    }

    rr_graph_builder.rr_edge_metadata().remap_keys([&](t_metadata_key key) -> t_metadata_key {
        auto it = key_map.find(to_edge_key(key));
        return it == key_map.end() ? key : to_metadata_key(it->second);
    });
}

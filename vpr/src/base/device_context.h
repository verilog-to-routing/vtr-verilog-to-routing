#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bus_mux_route_types.h"
#include "context.h"
#include "device_grid.h"
#include "physical_types.h"
#include "rr_graph_builder.h"
#include "rr_graph_cost.h"
#include "rr_graph_view.h"
#include "rr_rc_data.h"
#include "vib_inf.h"
#include "vpr_types.h"
#include "vtr_ndmatrix.h"
#include "vtr_vector.h"

class ClockConnection;
class ClockNetwork;

template<typename T>
struct ChannelMetric {
    T x;
    T y;
    T z;
};

/**
 * @brief State relating the device
 *
 * This should contain only data structures describing the targeted device.
 */
struct DeviceContext : public Context {
    ~DeviceContext(); // Out-of-line, since some members are owning pointers to forward declared types.

    /*********************************************************************
     * Physical FPGA architecture
     *********************************************************************/

    /**
     * @brief The device grid
     *
     * This represents the physical layout of the device.
     * To get the physical tile at each location (layer_num, x, y) the helper functions
     * in this data structure should be used.
     */
    DeviceGrid grid;

    /**
     * @brief The VIB device grid. For details about this layout
     * refer to https://doi.org/10.1109/ICFPT59805.2023.00014
     */
    VibDeviceGrid vib_grid;

    /*
     * Empty types
     */

    t_physical_tile_type_ptr EMPTY_PHYSICAL_TILE_TYPE;
    t_logical_block_type_ptr EMPTY_LOGICAL_BLOCK_TYPE;

    /*
     * block_types are blocks that can be moved by the placer
     * such as: I/Os, CLBs, memories, multipliers, etc
     * Different types of physical block are contained in type descriptors
     */

    std::vector<t_physical_tile_type> physical_tile_types;
    std::vector<t_logical_block_type> logical_block_types;

    /// Keep which layer in multi-die FPGA require inter-cluster programmable routing resources [0..number_of_layers-1]
    /// If a layer doesn't require inter-cluster programmable routing resources,
    /// RRGraph generation will ignore building SBs and CBs for that specific layer.
    std::vector<bool> inter_cluster_prog_routing_resources;

    /**
     * @brief Boolean that indicates whether the architecture implements an N:M
     *        physical tiles to logical blocks mapping
     */
    bool has_multiple_equivalent_tiles;

    /*******************************************************************
     * Routing related
     ********************************************************************/

    ///@brief chan_width is for x|y-directed channels; i.e. between rows
    t_chan_width chan_width;

    /**
     * @brief The channel width that was requested the last time the RR graph was (re)built.
     *
     * May be different than chan_width above since some architectures add to the requested
     * channel width (for example, dedicated clock networks).
     */
    t_chan_width requested_chan_width;

    /*
     * Structures to define the routing architecture of the FPGA.
     */

    vtr::vector<RRIndexedDataId, t_rr_indexed_data> rr_indexed_data; // [0 .. num_rr_indexed_data-1]

    ///@brief Fly-weighted Resistance/Capacitance data for RR Nodes
    RRRCData rr_rc_data;

    ///@brief Sets of non-configurably connected nodes
    std::vector<std::vector<RRNodeId>> rr_non_config_node_sets;

    ///@brief Reverse look-up from RR node to non-configurably connected node set (index into rr_non_config_node_sets)
    std::unordered_map<RRNodeId, int> rr_node_to_non_config_node_set;

    /// @brief Bus-based mux instances of the intra-cluster rr graph. Empty unless flat
    ///        routing is enabled and the architecture has <mux bus="true">.
    vtr::vector<BusMuxId, t_rr_bus_mux> rr_bus_muxes;

    ///@brief Look-up from the output bit of a bus-based mux to the mux and the edges driving the bit
    std::unordered_map<RRNodeId, t_rr_bus_mux_out_node> rr_bus_mux_out_nodes;

    /* A writeable view of routing resource graph to be the ONLY database
     * for routing resource graph builder functions.
     */
    RRGraphBuilder rr_graph_builder{};

    /* A read-only view of routing resource graph to be the ONLY database
     * for client functions: GUI, placer, router, timing analyzer etc.
     */
    RRGraphView rr_graph{rr_graph_builder.rr_nodes(),
                         rr_graph_builder.node_lookup(),
                         rr_graph_builder.rr_node_metadata(),
                         rr_graph_builder.rr_edge_metadata(),
                         rr_indexed_data,
                         rr_rc_data,
                         rr_graph_builder.rr_segments(),
                         rr_graph_builder.rr_switch()};

    ///@brief Track ids for each rr_node in the rr_graph. This is used by drawer for tileable routing resource graph
    std::map<RRNodeId, std::vector<size_t>> rr_node_track_ids;

    std::vector<t_arch_switch_inf> arch_switch_inf; // [0..(num_arch_switches-1)]

    std::map<int, t_arch_switch_inf> all_sw_inf;

    int delayless_switch_idx = UNDEFINED;

    /// Stores the number of wire segments in each routing channel segment at [layer][x][y]
    ChannelMetric<vtr::NdMatrix<int, 3>> rr_chan_segment_width;

    /**
     * @brief Available routing capacity crossing each horizontal interposer cut.
     *
     * Indexed as `[layer][cut_idx][x]`, where `cut_idx` refers to the entry in
     * `DeviceGrid::get_horizontal_interposer_cuts()[layer]`.
     * Values are accumulated from the capacities of `CHANY` rr_nodes which cross the cut.
     */
    vtr::NdMatrix<int, 3> horz_interposer_capacity_;

    /**
     * @brief Available routing capacity crossing each vertical interposer cut.
     *
     * Indexed as `[layer][cut_idx][y]`, where `cut_idx` refers to the entry in
     * `DeviceGrid::get_vertical_interposer_cuts()[layer]`.
     * Values are accumulated from the capacities of `CHANX` rr_nodes which cross the cut.
     */
    vtr::NdMatrix<int, 3> vert_interposer_capacity_;

    /**
     * @brief Min/max y coordinate of all routing wires that cross each horizontal interposer cut.
     *
     * Indexed as `[layer][cut_idx]`, where `cut_idx` refers to the entry in
     * `DeviceGrid::get_horizontal_interposer_cuts()[layer]`.
     * The pair stores `{min_y, max_y}` of all `CHANY` rr_nodes that cross the cut.
     * i.e. the smallest y of any rr_node that crosses a cut, and the largest y of
     * any rr node that crosses the cut. These values will normally come from different wires;
     * e.g. with length 10 interposer wires you'd expect to get min_y to be 9 below the cut
     * and max_y to be 9 above the cut.
     */
    vtr::NdMatrix<std::pair<int, int>, 2> horz_interposer_cut_bounds_;

    /**
     * @brief Min/max x coordinate of all routing wires that cross each vertical interposer cut.
     *
     * Indexed as `[layer][cut_idx]`, where `cut_idx` refers to the entry in
     * `DeviceGrid::get_vertical_interposer_cuts()[layer]`.
     * The pair stores `{min_x, max_x}` of all `CHANX` rr_nodes that cross the cut.
     * This is similar to horz_interposer_cut_bounds_, but for vertical interposer cuts and wires.
     */
    vtr::NdMatrix<std::pair<int, int>, 2> vert_interposer_cut_bounds_;

    /**
     * @brief Minimum length of all routing wires that cross each horizontal interposer cut.
     *
     * Indexed as `[layer][cut_idx]`, where `cut_idx` refers to the entry in
     * `DeviceGrid::get_horizontal_interposer_cuts()[layer]`.
     */
    vtr::NdMatrix<uint16_t, 2> horz_interposer_cut_min_seg_length;

    /**
     * @brief Minimum length of all routing wires that cross each vertical interposer cut.
     *
     * Indexed as `[layer][cut_idx]`, where `cut_idx` refers to the entry in
     * `DeviceGrid::get_vertical_interposer_cuts()[layer]`.
     * This is similar to horz_interposer_cut_min_seg_length, but for vertical interposer cuts and wires.
     */
    vtr::NdMatrix<uint16_t, 2> vert_interposer_cut_min_seg_length;

    /// Stores the maximum channel segment width in each horizontal/vertical channel
    ChannelMetric<std::vector<int>> rr_chan_width;

    bool rr_graph_is_flat = false;

    /// Whether each layer has 3D switchblocks i.e. a CHANX/CHANY wire that fans out to a CHANZ wire [0..number_of_layers-1]
    std::vector<bool> has_3d_switchblocks;

    /// @brief Version of the Generic Switch Block used to build the tileable RR graph.
    e_gsb_version gsb_version;

    // Clock Networks
    std::vector<std::unique_ptr<ClockNetwork>> clock_networks;
    std::vector<std::unique_ptr<ClockConnection>> clock_connections;

    /**
     * @brief switch_fanin_remap is only used for printing out switch fanin stats
     *        (the -switch_stats option)
     *
     * array index: [0..(num_arch_switches-1)];
     * map key: num of all possible fanin of that type of switch on chip
     * map value: remapped switch index (index in rr_switch_inf)
     */
    t_arch_switch_fanin switch_fanin_remap;

    /*******************************************************************
     * Architecture
     ********************************************************************/
    const t_arch* arch;

    /*******************************************************************
     * Clock Network
     ********************************************************************/
    std::shared_ptr<std::vector<t_clock_network>> clock_arch;

    /// @brief Name of rrgraph file read (if any).
    ///        Used to determine if the specified rr-graph file is already loaded,
    /// so we can avoid redundant reading of the rr-graph
    std::string loaded_rr_graph_filename;

    /// @brief Name of rrgraph edge override file read (if any).
    ///        Used to determine if the specified rr-graph edge override file is already loaded,
    ///        so we can avoid redundant reading of the rr-graph
    std::string loaded_rr_edge_override_filename;

    /*******************************************************************
     * Place Related
     *******************************************************************/
    enum e_pad_loc_type pad_loc_type;
};

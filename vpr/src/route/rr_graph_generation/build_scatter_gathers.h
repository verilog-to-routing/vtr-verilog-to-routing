#pragma once

#include "scatter_gather_types.h"
#include "rr_types.h"
#include "rr_graph_type.h"
#include "switchblock_scatter_gather_common_utils.h"

#include <vector>

// forward declaration
namespace vtr {
class RngContainer;
}

/// Identifies a specific channel location in the device grid.
struct t_chan_loc {
    t_physical_tile_loc location; ///< Physical grid location of the channel
    e_rr_type chan_type;          ///< Type of routing channel (e.g., CHANX, CHANY)
    e_side side;                  ///< Side of the reference switch block the channel lies on
};

/// Represents a candidate for scatter/gather connections: a wire, or for local patterns also a tile pin or a local mux.
struct t_sg_candidate {
    t_chan_loc chan_loc;                         ///< WIRE: Channel location (coordinates, type, side) where the wire lies.
    t_wire_switchpoint wire_switchpoint;         ///< WIRE: Wire index and its valid switchpoint
    e_sg_conn_kind kind = e_sg_conn_kind::WIRE;  ///< Kind of routing resource this candidate is.
    t_physical_tile_loc pin_loc{};               ///< PIN: A grid location of the tile where the pin is (the mux's own location if the pin is there).
    int pin = -1;                                ///< PIN: Physical pin index of the pin in its tile.
    int mux_ptc = -1;                            ///< SG: ptc (mux number) of a local mux at the same location.
    int switch_override_indx = DEFAULT_SWITCH;   ///< Switch of the edge to or from this candidate, or DEFAULT_SWITCH for the usual switch.
};

/// Represents a scatter/gather bottleneck connection between two locations.
/// This data structure is used in RR graph generation to model a node that is
/// driven by wires at a gather location and drives wires at a scatter location.
struct t_bottleneck_link {
    t_physical_tile_loc gather_loc;  ///< Source switchblock location.
    t_physical_tile_loc scatter_loc; ///< Destination switchblock location.
    int arch_wire_switch;            ///< The switch (mux) used to drive the bottleneck wire.
    int parallel_segment_index;
    float R_metal;
    float C_metal;
    e_rr_type chan_type;
    bool bidir;
    std::vector<t_sg_candidate> gather_fanin_connections;   ///< Wires driving the bottleneck link at  `gather_loc`
    std::vector<t_sg_candidate> scatter_fanout_connections; ///< Wires driven by the bottleneck link at `scatter_loc`
    int mux_ptc = -1;                                       ///< Local links only (chan_type == MUX): ptc (mux number) of the MUX node at `gather_loc`.
};

/**
 * @brief Builds scatter/gather bottleneck connections across the device grid.
 *
 * For each scatter/gather pattern, this routine finds candidate gather and scatter
 * wires, evaluates connection limits from user-specified formulas, and creates
 * bottleneck links between the corresponding locations. Both intra-die and inter-die
 * (3D) connections are handled.
 *
 * Local patterns (all link offsets zero) create local links (chan_type == MUX) instead:
 * each one becomes a mux node inside a tile, connected to wires, tile pins and other
 * local muxes at the same location. Local links are placed after all other non-3D links
 * in the returned vector, so the other links (and their RR nodes) do not change when
 * local patterns are added to an architecture.
 *
 * @param scatter_gather_patterns List of scatter/gather connection patterns.
 * @param inter_cluster_rr Flags indicating whether each layer has inter-cluster routing resources.
 * @param segment_inf_x, segment_inf_y, segment_inf_z Wire segment type information along each axis.
 * @param chan_details_x Channel details for horizontal routing channels.
 * @param chan_details_y Channel details for vertical routing channels.
 * @param nodes_per_chan Channel width data.
 * @param rng Random number generator used to shuffle wire candidates.
 * @param interdie_3d_links Output: matrix storing inter-die (3D) bottleneck links.
 * @param route_verbosity Controls verbosity of scatter-gather warnings.
 * If route_verbosity > 1, we warn when a sg instantiation does not have any fan-in
 * or fan-out candidates. Since this is expected on device edges, we don't warn
 * by default.
 * @return Vector of non-3d bottleneck links, with the local links last.
 */
std::vector<t_bottleneck_link> alloc_and_load_scatter_gather_connections(const std::vector<t_scatter_gather_pattern>& scatter_gather_patterns,
                                                                         const std::vector<bool>& inter_cluster_rr,
                                                                         const std::vector<t_segment_inf>& segment_inf_x,
                                                                         const std::vector<t_segment_inf>& segment_inf_y,
                                                                         const std::vector<t_segment_inf>& segment_inf_z,
                                                                         const t_chan_details& chan_details_x,
                                                                         const t_chan_details& chan_details_y,
                                                                         const t_chan_width& nodes_per_chan,
                                                                         vtr::RngContainer& rng,
                                                                         vtr::NdMatrix<std::vector<t_bottleneck_link>, 2>& interdie_3d_links,
                                                                         const int route_verbosity,
                                                                         bool device_model_warnings);

/**
 * @brief Converts interposer cut definitions into scatter–gather (SG) specifications.
 * @param interposer_inf  Interposer cut specifications for each layer.
 * @param sg_patterns     SG pattern list to update with derived SG specifications.
 */
void convert_interposer_cuts_to_sg_patterns(const std::vector<t_layer_def>& interposer_inf,
                                            std::vector<t_scatter_gather_pattern>& sg_patterns);

/**
 * @brief Computes the channel type, direction, and coordinate span between two locations
 *        on the same layer. Used by SG link construction routines to determine geometry.
 *
 * @param link The bottleneck link object containing the gather (source) and
 * scatter (destination) physical tile locations.
 * @param chan_type [out] Set to CHANX for horizontal links or CHANY for vertical links.
 * @param xlow, xhigh, ylow, yhigh [out] The physical coordinates of the wire that physically
 * represents this link on the FPGA grid.
 * @param direction [out] The signal flow direction (INC, DEC, or BIDIR).
 */
void compute_non_3d_sg_link_geometry(const t_bottleneck_link& link,
                                     e_rr_type& chan_type,
                                     int& xlow,
                                     int& xhigh,
                                     int& ylow,
                                     int& yhigh,
                                     Direction& direction);

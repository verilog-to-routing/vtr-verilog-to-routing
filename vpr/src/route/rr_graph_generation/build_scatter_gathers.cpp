
#include "build_scatter_gathers.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "globals.h"
#include "place_util.h"
#include "grid_util.h"
#include "rr_types.h"
#include "scatter_gather_types.h"
#include "switchblock_scatter_gather_common_utils.h"
#include "vtr_assert.h"
#include "vtr_expr_eval.h"
#include "vtr_random.h"
#include "vpr_error.h"

//
// Static Function Declarations
//

/**
 * @brief Finds the routing channels corresponding to a given scatter or gather pattern and location.
 *
 * @param pattern Scatter/gather (SG) pattern to be processed.
 * @param loc Physical switchblock location where the SG pattern is to be applied.
 * @param chan_details_x Channel details for horizontal routing channels.
 * @param chan_details_y Channel details for vertical routing channels.
 * @param correct_channels Output: list of valid channel locations and types.
 */
static void index_to_correct_sg_channels(const t_wireconn_inf& pattern,
                                         const t_physical_tile_loc& loc,
                                         const t_chan_details& chan_details_x,
                                         const t_chan_details& chan_details_y,
                                         std::vector<t_chan_loc>& correct_channels);

/**
 * @brief Collects candidate wires from given channels that match specified switchpoints.
 *
 * @param channels List of channel locations to search for candidates.
 * @param wire_switchpoints_vec Set of wire segments and valid switchpoints for matching.
 * @param chan_details_x Channel details for horizontal routing channels.
 * @param chan_details_y Channel details for vertical routing channels.
 * @param wire_type_sizes_x Stores the number of wires of each wire segment type and their starting index for horizontal routing channels.
 * @param wire_type_sizes_y Stores the number of wires of each wire segment type and their starting index for vertical routing channels.
 * @param is_dest True if searching for destination (scatter) wires, false for source (gather).
 * @param rng Random number generator used to shuffle wire candidates.
 * @param candidates Candidate wires that satisfy the switchpoint and direction constraints. To be populated by this function.
 */
static void find_candidate_wires(const std::vector<t_chan_loc>& channels,
                                 const std::vector<t_wire_switchpoints>& wire_switchpoints_vec,
                                 const t_chan_details& chan_details_x,
                                 const t_chan_details& chan_details_y,
                                 const t_wire_type_sizes& wire_type_sizes_x,
                                 const t_wire_type_sizes& wire_type_sizes_y,
                                 bool is_dest,
                                 vtr::RngContainer& rng,
                                 std::vector<t_sg_candidate>& candidates);

/**
 * @brief Identifies wire candidates for a scatter-gather (SG) connection and determines the bottleneck fan-in/fan-out.
 *
 * This functions performs three main steps:
 * 1. Channel Mapping: Translates the sides (TOP, BOTTOM, etc.) of the source and destination
 * switch blocks into physical routing channel locations (CHANX/CHANY + xyz coordinates).
 * 2. Wire Filtering: Searches the routing channels for wire segments that match the
 * required segment type (e.g., L4, L16) and switchpoints specified in the architecture file.
 * 3. Formula Evaluation: Applies the user-defined connectivity formulas (e.g., based on
 * channel width or literal numbers) to determine the fanin and fanout of each SG connection.
 *
 * @param gather_pattern Architectural definition for the source (gather) side of the link.
 * @param scatter_pattern Architectural definition for the destination (scatter) side of the link.
 * @param gather_loc Physical grid location (x, y, layer) of the source switch block.
 * @param scatter_loc Physical grid location (x, y, layer) of the destination switch block.
 * @param chan_details_x Details of wire segment types in horizontal channels.
 * @param chan_details_y Details of wire segment types in vertical channels.
 * @param wire_type_sizes_x Indexing information for wire types in CHANX.
 * @param wire_type_sizes_y Indexing information for wire types in CHANY.
 * @param formula_parser Parser used to evaluate the `num_conns` math expressions.
 * @param formula_data Context data (e.g. W) for the formula evaluation.
 * @param gather_channels [out] Populated with the physical channel locations used by the source.
 * @param scatter_channels [out] Populated with the physical channel locations used by the destination.
 * @param rng Random number generator used to shuffle candidates for uniform distribution.
 * @param gather_wire_candidates [out] The set of physical wire segments matching the gather pattern at the source.
 * @param scatter_wire_candidates [out] The set of physical wire segments matching the scatter pattern at the destination.
 * @param bottleneck_fanin [out] The fanin of each SG link capped by available candidates.
 * @param bottleneck_fanout [out] The fanout of each SG link capped by available candidates.
 */
static void collect_sg_wire_candidates(const t_wireconn_inf& gather_pattern,
                                       const t_wireconn_inf& scatter_pattern,
                                       const t_physical_tile_loc& gather_loc,
                                       const t_physical_tile_loc& scatter_loc,
                                       const t_chan_details& chan_details_x,
                                       const t_chan_details& chan_details_y,
                                       const t_wire_type_sizes& wire_type_sizes_x,
                                       const t_wire_type_sizes& wire_type_sizes_y,
                                       vtr::FormulaParser& formula_parser,
                                       vtr::t_formula_data& formula_data,
                                       std::vector<t_chan_loc>& gather_channels,
                                       std::vector<t_chan_loc>& scatter_channels,
                                       vtr::RngContainer& rng,
                                       std::vector<t_sg_candidate>& gather_wire_candidates,
                                       std::vector<t_sg_candidate>& scatter_wire_candidates,
                                       int& bottleneck_fanin,
                                       int& bottleneck_fanout);

/**
 * @brief Mirrors a scatter-gather (SG) pattern's switch block sides based on the link's displacement.
 *
 * This function is used primarily for bidirectional links to ensure that the "reverse" path
 * looks into the correct routing channels. It performs a spatial flip of the source sides:
 * - If the link moves vertically (y_offset != 0), TOP and BOTTOM sides are swapped.
 * - If the link moves horizontally (x_offset != 0), LEFT and RIGHT sides are swapped.
 * - For 3D links (z-offset), the relative planar sides (LEFT/RIGHT and BOTTOM/TOP) remain unchanged.
 *
 * @param sg_pattern The original pattern (gather or scatter) containing
 * the set of sides to be mirrored.
 * @param sg_link The link definition providing the displacement offsets (x, y, z)
 * used to determine the axis of mirroring.
 * @return t_wireconn_inf A copy of the input pattern with the `sides` set updated to
 * reflect the mirrored spatial orientation.
 */
static t_wireconn_inf mirror_sg_pattern(const t_wireconn_inf& sg_pattern, const t_sg_link& sg_link);

/// @brief Returns true if switchblock_locations at loc is a short SB type.
static bool is_short_switchblock_at_loc(const DeviceGrid& grid, const t_physical_tile_loc& loc);

/**
 * @brief Returns true if an <sg_location> of a local pattern creates local muxes at a grid location: the location
 *        matches the <sg_location>'s type and region, is covered by a tile of its tile type, and is at its
 *        width and height offsets from the tile root (when these are set).
 *
 * @param sg_location The <sg_location> of a local pattern.
 * @param grid The device grid.
 * @param inter_cluster_rr Flags indicating whether each layer has inter-cluster routing resources.
 * @param loc The grid location.
 */
static bool local_sg_location_matches(const t_sg_location& sg_location,
                                      const DeviceGrid& grid,
                                      const std::vector<bool>& inter_cluster_rr,
                                      const t_physical_tile_loc& loc);

/**
 * @brief Assigns the ptc (mux number) of the first local mux of every <sg_location> of every local pattern
 *        at one grid location.
 *
 * The local muxes at a location are numbered from 0, in the order pattern (file order), then <sg_location>
 * (file order), then instance. All instances of one pattern at a location therefore have consecutive ptcs.
 *
 * @param sg_patterns All scatter-gather patterns. Non-local patterns create no local muxes.
 * @param grid The device grid.
 * @param inter_cluster_rr Flags indicating whether each layer has inter-cluster routing resources.
 * @param loc The grid location.
 * @param formula_parser Parser used to evaluate the 'num' formula of each <sg_location>.
 * @param formula_data Variables of the formula (W = maximum channel width).
 * @param first_ptc Output: [pattern index][sg_location index] -> ptc of the first instance.
 * @param num_instances Output: [pattern index][sg_location index] -> number of instances (0 if none here).
 * @return Total number of local muxes at the location.
 */
static int assign_local_sg_ptcs(const std::vector<t_scatter_gather_pattern>& sg_patterns,
                                const DeviceGrid& grid,
                                const std::vector<bool>& inter_cluster_rr,
                                const t_physical_tile_loc& loc,
                                vtr::FormulaParser& formula_parser,
                                const vtr::t_formula_data& formula_data,
                                std::vector<std::vector<int>>& first_ptc,
                                std::vector<std::vector<int>>& num_instances);

/**
 * @brief Returns the seed of the random number generator used by one connection specification of one
 *        <sg_location> of a local pattern.
 *
 * The seed depends only on names and indices, not on the grid location, so tiles of the same type whose
 * candidate lists have the same size get the same random choices, as the same tile does in hardware. It is
 * computed with the FNV-1a hash so that it is the same on every platform and compiler.
 *
 * @param sg_pattern_name Name of the local pattern.
 * @param sg_location_index Index of the <sg_location> in the pattern.
 * @param is_gather True for a specification of the <gather> tag, false for one of the <scatter> tag.
 * @param sg_conn_index Index of the specification in its <gather> or <scatter> tag.
 * @param tile_type_name Name of the tile type of the <sg_location>.
 */
static int local_sg_rng_seed(std::string_view sg_pattern_name,
                             int sg_location_index,
                             bool is_gather,
                             int sg_conn_index,
                             std::string_view tile_type_name);

/**
 * @brief Returns the offsets from the tile root of a grid location where a pin of the tile is.
 *
 * A pin of a tile larger than 1x1 may be at several (width, height) offsets of the tile, and its RR node is only
 * registered at those offsets. t_physical_tile_type::pin_width_offset/pin_height_offset are averaged over these
 * offsets, so they can point to an offset where the pin is not.
 *
 * @param tile_type The tile type.
 * @param pin Physical pin index of the pin in the tile.
 * @param preferred_width_offset Width offset to return if the pin is there (the offset of the local mux).
 * @param preferred_height_offset Height offset to return if the pin is there (the offset of the local mux).
 * @return The preferred offsets if the pin is there, else the first offsets where the pin is, or std::nullopt
 *         if the pin is on no side of the tile.
 */
static std::optional<std::pair<int, int>> find_tile_pin_offsets(t_physical_tile_type_ptr tile_type,
                                                                int pin,
                                                                int preferred_width_offset,
                                                                int preferred_height_offset);

/**
 * @brief Collects the candidates of one connection specification of a local pattern at one grid location,
 *        in a random order drawn from rng.
 *
 * - WIRE: the wires that a <wireconn> of a non-local pattern would select at the switch block at loc.
 * - PIN: the pins of the specification's tile port, if loc is covered by a tile of that type.
 * - SG: all local muxes of the named pattern at loc.
 *
 * @param sg_conn The connection specification.
 * @param is_gather True for a specification of the <gather> tag, false for one of the <scatter> tag.
 * @param loc The grid location of the local muxes.
 * @param grid The device grid.
 * @param chan_details_x Channel details for horizontal routing channels.
 * @param chan_details_y Channel details for vertical routing channels.
 * @param wire_type_sizes_x Number of wires of each wire segment type and their starting index in CHANX.
 * @param wire_type_sizes_y Number of wires of each wire segment type and their starting index in CHANY.
 * @param sg_name_pattern_index Map from pattern name to pattern index.
 * @param first_ptc [pattern index][sg_location index] -> ptc of the first local mux at loc (see assign_local_sg_ptcs()).
 * @param num_instances [pattern index][sg_location index] -> number of local muxes at loc.
 * @param rng Random number generator of this specification (see local_sg_rng_seed()).
 * @param candidates Output: the candidates. Each has its switch_override_indx set from the specification.
 */
static void collect_local_sg_candidates(const t_sg_conn& sg_conn,
                                        bool is_gather,
                                        const t_physical_tile_loc& loc,
                                        const DeviceGrid& grid,
                                        const t_chan_details& chan_details_x,
                                        const t_chan_details& chan_details_y,
                                        const t_wire_type_sizes& wire_type_sizes_x,
                                        const t_wire_type_sizes& wire_type_sizes_y,
                                        const std::unordered_map<std::string_view, int>& sg_name_pattern_index,
                                        const std::vector<std::vector<int>>& first_ptc,
                                        const std::vector<std::vector<int>>& num_instances,
                                        vtr::RngContainer& rng,
                                        std::vector<t_sg_candidate>& candidates);

/**
 * @brief Returns the candidates of a local mux that gathers from other instances of its own pattern: all
 *        candidates except the mux itself, in cyclic order starting just after the mux. Taking the first k of
 *        them connects the mux to the k instances that follow it, so every instance feeds exactly k others.
 *
 * @param candidates The instances of the pattern at the location, in a random order.
 * @param own_ptc ptc of the mux that gathers.
 */
static std::vector<t_sg_candidate> local_sg_candidates_without_self(const std::vector<t_sg_candidate>& candidates,
                                                                    int own_ptc);

/**
 * @brief Appends to selected_candidates the candidates of one connection specification that one local mux
 *        instance connects to, according to the distribution of its <sg_location> (see e_sg_distribution).
 *
 * @param candidates All candidates of the specification at the location, in a random order.
 * @param num_conns Connections per instance. Capped to the number of candidates.
 * @param distribution How the instances share the candidates.
 * @param instance_index Index of the instance among those created by its <sg_location> at this location.
 * @param rng Random number generator of this specification. Only used by e_sg_distribution::SHUFFLE.
 * @param selected_candidates Output: the selected candidates are appended to it.
 */
static void select_local_sg_candidates(const std::vector<t_sg_candidate>& candidates,
                                       int num_conns,
                                       e_sg_distribution distribution,
                                       int instance_index,
                                       vtr::RngContainer& rng,
                                       std::vector<t_sg_candidate>& selected_candidates);

/**
 * @brief Connects the local muxes created by one <sg_location> at one location to the candidates of one
 *        connection specification, according to the <sg_location>'s distribution.
 *
 * The local muxes of a tile larger than 1x1 may be at several of its grid locations, which all have the same
 * pin candidates in the same order. The muxes are numbered across the tile (first_instance_index), so that
 * they share the candidates as if they were all at one location: 'rotate' continues with the next candidates,
 * and 'shuffle' continues the random draws.
 *
 * @param candidates All candidates of the specification at the location, in a random order.
 * @param num_conns Connections per local mux.
 * @param is_gather True for a specification of the <gather> tag (fan-in), false for one of the <scatter> tag (fan-out).
 * @param gathers_from_itself True if the specification is a <sgconn> naming the local muxes' own pattern.
 * @param distribution How the local muxes share the candidates.
 * @param first_instance_index Index in the tile of the first local mux at this location
 *        (see local_sg_location_rank_in_tile()). 0 for a 1x1 tile.
 * @param rng Random number generator of the specification.
 * @param links The local links of the local muxes, in instance order. Their connections are appended to.
 */
static void connect_local_sg_muxes(const std::vector<t_sg_candidate>& candidates,
                                   int num_conns,
                                   bool is_gather,
                                   bool gathers_from_itself,
                                   e_sg_distribution distribution,
                                   int first_instance_index,
                                   vtr::RngContainer& rng,
                                   std::span<t_bottleneck_link> links);

/**
 * @brief Returns the number of grid locations of the tile at loc that come before loc (row by row from the
 *        tile root) and where an <sg_location> of a local pattern also creates local muxes. 0 for a 1x1 tile.
 *
 * @param sg_location The <sg_location> of a local pattern. It must create local muxes at loc.
 * @param grid The device grid.
 * @param inter_cluster_rr Flags indicating whether each layer has inter-cluster routing resources.
 * @param loc The grid location.
 */
static int local_sg_location_rank_in_tile(const t_sg_location& sg_location,
                                          const DeviceGrid& grid,
                                          const std::vector<bool>& inter_cluster_rr,
                                          const t_physical_tile_loc& loc);

/**
 * @brief Creates the local links (chan_type == MUX) of all local patterns and appends them to bottleneck_links.
 *
 * Local patterns use their own random number generators (see local_sg_rng_seed()), so they do not change the
 * random choices made for other patterns or for switch blocks.
 *
 * @param sg_patterns All scatter-gather patterns. Non-local patterns are skipped.
 * @param inter_cluster_rr Flags indicating whether each layer has inter-cluster routing resources.
 * @param chan_details_x Channel details for horizontal routing channels.
 * @param chan_details_y Channel details for vertical routing channels.
 * @param wire_type_sizes_x Number of wires of each wire segment type and their starting index in CHANX.
 * @param wire_type_sizes_y Number of wires of each wire segment type and their starting index in CHANY.
 * @param nodes_per_chan Channel width data. The maximum channel width is the variable W of the formulas.
 * @param route_verbosity If > 1 (and device_model_warnings is set), warn about local muxes without fan-in or fan-out.
 * @param device_model_warnings Whether device model warnings are enabled.
 * @param bottleneck_links Output: the local links are appended to it.
 */
static void alloc_and_load_local_sg_links(const std::vector<t_scatter_gather_pattern>& sg_patterns,
                                          const std::vector<bool>& inter_cluster_rr,
                                          const t_chan_details& chan_details_x,
                                          const t_chan_details& chan_details_y,
                                          const t_wire_type_sizes& wire_type_sizes_x,
                                          const t_wire_type_sizes& wire_type_sizes_y,
                                          const t_chan_width& nodes_per_chan,
                                          int route_verbosity,
                                          bool device_model_warnings,
                                          std::vector<t_bottleneck_link>& bottleneck_links);

//                             //
// Static Function Definitions //
//                             //

static bool is_short_switchblock_at_loc(const DeviceGrid& grid, const t_physical_tile_loc& loc) {
    t_physical_tile_type_ptr blk_type = grid.get_physical_type(loc);
    int width_offset = grid.get_width_offset(loc);
    int height_offset = grid.get_height_offset(loc);
    e_sb_type sb_type = blk_type->switchblock_locations[width_offset][height_offset];
    return sb_type == e_sb_type::HORIZONTAL_SHORT
           || sb_type == e_sb_type::VERTICAL_SHORT
           || sb_type == e_sb_type::STRAIGHT_SHORT;
}

static t_wireconn_inf mirror_sg_pattern(const t_wireconn_inf& sg_pattern, const t_sg_link& sg_link) {
    t_wireconn_inf mirrored_pattern = sg_pattern;

    // Clear the sides to rebuild them mirrored
    mirrored_pattern.sides.clear();

    for (e_side side : sg_pattern.sides) {
        e_side new_side = side;

        // Mirror along the Y-axis (Vertical flip)
        if (sg_link.y_offset != 0) {
            if (side == e_side::TOP) {
                new_side = e_side::BOTTOM;
            } else if (side == e_side::BOTTOM) {
                new_side = e_side::TOP;
            }
        }
        // Mirror along the X-axis (Horizontal flip)
        else if (sg_link.x_offset != 0) {
            if (side == e_side::LEFT) {
                new_side = e_side::RIGHT;
            } else if (side == e_side::RIGHT) {
                new_side = e_side::LEFT;
            }
        }
        // z_offset != 0: do nothing (new_side remains side)

        mirrored_pattern.sides.insert(new_side);
    }

    return mirrored_pattern;
}

static void index_to_correct_sg_channels(const t_wireconn_inf& pattern,
                                         const t_physical_tile_loc& loc,
                                         const t_chan_details& chan_details_x,
                                         const t_chan_details& chan_details_y,
                                         std::vector<t_chan_loc>& correct_channels) {
    correct_channels.clear();

    for (e_side side : pattern.sides) {
        t_physical_tile_loc chan_loc;
        e_rr_type chan_type;

        index_into_correct_chan(loc, side, chan_details_x, chan_details_y, chan_loc, chan_type);

        if (!chan_coords_out_of_bounds(chan_loc, chan_type)) {
            correct_channels.push_back({chan_loc, chan_type, side});
        }
    }
}

static void find_candidate_wires(const std::vector<t_chan_loc>& channels,
                                 const std::vector<t_wire_switchpoints>& wire_switchpoints_vec,
                                 const t_chan_details& chan_details_x,
                                 const t_chan_details& chan_details_y,
                                 const t_wire_type_sizes& wire_type_sizes_x,
                                 const t_wire_type_sizes& wire_type_sizes_y,
                                 bool is_dest,
                                 vtr::RngContainer& rng,
                                 std::vector<t_sg_candidate>& candidates) {
    // `candidates` is passed by reference to avoid memory re-allocation
    // when this function is called many times. We clear the vector's content
    // that was written to it by the previous call.
    candidates.clear();

    for (const auto [chan_loc, chan_type, chan_side] : channels) {
        int seg_coord = (chan_type == e_rr_type::CHANY) ? chan_loc.y : chan_loc.x;

        const t_wire_type_sizes& wire_type_sizes = (chan_type == e_rr_type::CHANX) ? wire_type_sizes_x : wire_type_sizes_y;
        const t_chan_seg_details* chan_details = (chan_type == e_rr_type::CHANX) ? chan_details_x[chan_loc.x][chan_loc.y].data() : chan_details_y[chan_loc.x][chan_loc.y].data();

        for (const t_wire_switchpoints& wire_switchpoints : wire_switchpoints_vec) {
            std::string_view wire_type(wire_switchpoints.segment_name);

            if (wire_type_sizes.count(wire_type) == 0) {
                // wire_type_sizes may not contain wire_type if its seg freq is 0
                continue;
            }

            // Get the number of wires of given type
            int num_type_wires = wire_type_sizes.at(wire_type).num_wires;
            // Get the last wire belonging to this type
            int first_type_wire = wire_type_sizes.at(wire_type).start;
            int last_type_wire = first_type_wire + num_type_wires - 1;

            // Walk through each wire segment of specified type and check whether it matches one
            // of the specified switchpoints.
            // Note that we walk through the points in order, this ensures that returned switchpoints
            // match the order specified in the architecture, which we assume is a priority order specified
            // by the architect.
            for (int valid_switchpoint : wire_switchpoints.switchpoints) {
                for (int iwire = first_type_wire; iwire <= last_type_wire; iwire++) {
                    Direction seg_direction = chan_details[iwire].direction();

                    // unidirectional wires going in the decreasing direction can have an outgoing edge
                    // only from the top or right switch block sides, and an incoming edge only if they are
                    // at the left or bottom sides (analogous for wires going in INC direction) */
                    if (chan_side == TOP || chan_side == RIGHT) {
                        if (seg_direction == Direction::DEC && is_dest) {
                            continue;
                        }
                        if (seg_direction == Direction::INC && !is_dest) {
                            continue;
                        }
                    } else {
                        VTR_ASSERT(chan_side == LEFT || chan_side == BOTTOM);
                        if (seg_direction == Direction::DEC && !is_dest) {
                            continue;
                        }
                        if (seg_direction == Direction::INC && is_dest) {
                            continue;
                        }
                    }

                    int wire_switchpoint = get_switchpoint_of_wire(chan_type, chan_details[iwire], seg_coord, chan_side);

                    // Check if this wire belongs to one of the specified switchpoints; add it to our 'wires' vector if so
                    if (wire_switchpoint != valid_switchpoint) {
                        continue;
                    }

                    candidates.push_back({{chan_loc, chan_type, chan_side}, {iwire, wire_switchpoint}});
                }
            }
        }
    }

    // TODO: Whether we shuffle candidates or not should be determined by switch point order type.
    vtr::shuffle(candidates.begin(), candidates.end(), rng);
}

static void collect_sg_wire_candidates(const t_wireconn_inf& gather_pattern,
                                       const t_wireconn_inf& scatter_pattern,
                                       const t_physical_tile_loc& gather_loc,
                                       const t_physical_tile_loc& scatter_loc,
                                       const t_chan_details& chan_details_x,
                                       const t_chan_details& chan_details_y,
                                       const t_wire_type_sizes& wire_type_sizes_x,
                                       const t_wire_type_sizes& wire_type_sizes_y,
                                       vtr::FormulaParser& formula_parser,
                                       vtr::t_formula_data& formula_data,
                                       std::vector<t_chan_loc>& gather_channels,
                                       std::vector<t_chan_loc>& scatter_channels,
                                       vtr::RngContainer& rng,
                                       std::vector<t_sg_candidate>& gather_wire_candidates,
                                       std::vector<t_sg_candidate>& scatter_wire_candidates,
                                       int& bottleneck_fanin,
                                       int& bottleneck_fanout) {
    // Determine which routing channels are adjacent to the specified sides of the source and destination switch blocks
    index_to_correct_sg_channels(gather_pattern, gather_loc, chan_details_x, chan_details_y, gather_channels);
    index_to_correct_sg_channels(scatter_pattern, scatter_loc, chan_details_x, chan_details_y, scatter_channels);

    // If either side is missing valid channels (e.g., at the edge of the FPGA grid),
    // no connections can be formed. Early exit to avoid redundant candidate searches.
    if (gather_channels.empty() || scatter_channels.empty()) {
        bottleneck_fanin = 0;
        bottleneck_fanout = 0;
        gather_wire_candidates.clear();
        scatter_wire_candidates.clear();
        return;
    }

    // Filter all wires in the identified channels to find segments that match the given switchpoints
    find_candidate_wires(gather_channels, gather_pattern.from_switchpoint_set,
                         chan_details_x, chan_details_y,
                         wire_type_sizes_x, wire_type_sizes_y,
                         /*is_dest=*/false, rng, gather_wire_candidates);

    find_candidate_wires(scatter_channels, scatter_pattern.to_switchpoint_set,
                         chan_details_x, chan_details_y,
                         wire_type_sizes_x, wire_type_sizes_y,
                         /*is_dest=*/true, rng, scatter_wire_candidates);

    // Evaluate the fanin/fanout of each SG link
    // These formulas determine how many wires drive each SG link,
    // and how many wires are driven by each SG link.
    bottleneck_fanin = evaluate_num_conns_formula(formula_parser, formula_data, gather_pattern.num_conns_formula,
                                                  gather_wire_candidates.size(), scatter_wire_candidates.size());

    bottleneck_fanout = evaluate_num_conns_formula(formula_parser, formula_data, scatter_pattern.num_conns_formula,
                                                   gather_wire_candidates.size(), scatter_wire_candidates.size());

    // Ensure the requested connection count does not exceed the physical number
    // of available wires to prevent out-of-bounds indexing.
    bottleneck_fanin = std::min<int>(bottleneck_fanin, gather_wire_candidates.size());
    bottleneck_fanout = std::min<int>(bottleneck_fanout, scatter_wire_candidates.size());
}

static bool local_sg_location_matches(const t_sg_location& sg_location,
                                      const DeviceGrid& grid,
                                      const std::vector<bool>& inter_cluster_rr,
                                      const t_physical_tile_loc& loc) {
    if (sb_not_here(grid, inter_cluster_rr, loc, sg_location.type, sg_location.region)) {
        return false;
    }

    if (grid.get_physical_type(loc)->index != sg_location.tile_type_index) {
        return false;
    }

    if (sg_location.width_offset.has_value() && grid.get_width_offset(loc) != sg_location.width_offset.value()) {
        return false;
    }

    if (sg_location.height_offset.has_value() && grid.get_height_offset(loc) != sg_location.height_offset.value()) {
        return false;
    }

    return true;
}

static int assign_local_sg_ptcs(const std::vector<t_scatter_gather_pattern>& sg_patterns,
                                const DeviceGrid& grid,
                                const std::vector<bool>& inter_cluster_rr,
                                const t_physical_tile_loc& loc,
                                vtr::FormulaParser& formula_parser,
                                const vtr::t_formula_data& formula_data,
                                std::vector<std::vector<int>>& first_ptc,
                                std::vector<std::vector<int>>& num_instances) {
    int next_ptc = 0;

    for (size_t i_pattern = 0; i_pattern < sg_patterns.size(); i_pattern++) {
        const t_scatter_gather_pattern& sg_pattern = sg_patterns[i_pattern];
        first_ptc[i_pattern].assign(sg_pattern.sg_locations.size(), next_ptc);
        num_instances[i_pattern].assign(sg_pattern.sg_locations.size(), 0);

        if (!sg_pattern.is_local()) {
            continue;
        }

        for (size_t i_location = 0; i_location < sg_pattern.sg_locations.size(); i_location++) {
            const t_sg_location& sg_location = sg_pattern.sg_locations[i_location];
            first_ptc[i_pattern][i_location] = next_ptc;

            if (!local_sg_location_matches(sg_location, grid, inter_cluster_rr, loc)) {
                continue;
            }

            // The parser checks the syntax of num, but its value depends on the channel width, known only here
            const int num = formula_parser.parse_formula(sg_location.num, formula_data);
            if (num < 0) {
                VPR_FATAL_ERROR(VPR_ERROR_ARCH,
                                "The num '%s' of <sg_location> %zu of scatter-gather pattern '%s' is %d at channel width W=%d: "
                                "it must not be negative.\n",
                                sg_location.num.c_str(), i_location, sg_pattern.name.c_str(), num, formula_data.get_var_value("W"));
            }
            num_instances[i_pattern][i_location] = num;
            next_ptc += num;
        }
    }

    return next_ptc;
}

static int local_sg_rng_seed(std::string_view sg_pattern_name,
                             int sg_location_index,
                             bool is_gather,
                             int sg_conn_index,
                             std::string_view tile_type_name) {
    // 32-bit FNV-1a: a fixed, platform-independent hash (std::hash is implementation-defined)
    constexpr uint32_t FNV_OFFSET_BASIS = 2166136261u;
    constexpr uint32_t FNV_PRIME = 16777619u;

    uint32_t hash = FNV_OFFSET_BASIS;
    auto hash_byte = [&hash](uint8_t byte) noexcept {
        hash ^= byte;
        hash *= FNV_PRIME;
    };
    auto hash_string = [&hash_byte](std::string_view str) noexcept {
        for (char c : str) {
            hash_byte(static_cast<uint8_t>(c));
        }
        // Separator, so that e.g. ("ab", "c") and ("a", "bc") hash differently
        hash_byte(0);
    };
    auto hash_int = [&hash_byte](int value) noexcept {
        const uint32_t bits = static_cast<uint32_t>(value);
        for (int shift = 0; shift < 32; shift += 8) {
            hash_byte(static_cast<uint8_t>(bits >> shift));
        }
    };

    hash_string(sg_pattern_name);
    hash_int(sg_location_index);
    hash_int(is_gather ? 1 : 0);
    hash_int(sg_conn_index);
    hash_string(tile_type_name);

    // RngContainer takes a non-negative int seed
    return static_cast<int>(hash & 0x7fffffffu);
}

static std::optional<std::pair<int, int>> find_tile_pin_offsets(t_physical_tile_type_ptr tile_type,
                                                                int pin,
                                                                int preferred_width_offset,
                                                                int preferred_height_offset) {
    auto pin_is_at = [tile_type, pin](int width_offset, int height_offset) noexcept {
        return std::ranges::any_of(TOTAL_2D_SIDES, [&](e_side side) noexcept {
            return tile_type->pinloc[width_offset][height_offset][side][pin];
        });
    };

    if (pin_is_at(preferred_width_offset, preferred_height_offset)) {
        return std::make_pair(preferred_width_offset, preferred_height_offset);
    }

    for (int width_offset = 0; width_offset < tile_type->width; width_offset++) {
        for (int height_offset = 0; height_offset < tile_type->height; height_offset++) {
            if (pin_is_at(width_offset, height_offset)) {
                return std::make_pair(width_offset, height_offset);
            }
        }
    }

    return std::nullopt;
}

static void collect_local_sg_candidates(const t_sg_conn& sg_conn,
                                        bool is_gather,
                                        const t_physical_tile_loc& loc,
                                        const DeviceGrid& grid,
                                        const t_chan_details& chan_details_x,
                                        const t_chan_details& chan_details_y,
                                        const t_wire_type_sizes& wire_type_sizes_x,
                                        const t_wire_type_sizes& wire_type_sizes_y,
                                        const std::unordered_map<std::string_view, int>& sg_name_pattern_index,
                                        const std::vector<std::vector<int>>& first_ptc,
                                        const std::vector<std::vector<int>>& num_instances,
                                        vtr::RngContainer& rng,
                                        std::vector<t_sg_candidate>& candidates) {
    candidates.clear();

    switch (sg_conn.kind) {
        case e_sg_conn_kind::WIRE: {
            // Same wire selection as a <wireconn> of a non-local pattern, at the switch block at loc.
            // find_candidate_wires() shuffles the wires with rng.
            std::vector<t_chan_loc> channels;
            index_to_correct_sg_channels(sg_conn.wireconn, loc, chan_details_x, chan_details_y, channels);
            const std::vector<t_wire_switchpoints>& switchpoints = is_gather ? sg_conn.wireconn.from_switchpoint_set
                                                                             : sg_conn.wireconn.to_switchpoint_set;
            find_candidate_wires(channels, switchpoints, chan_details_x, chan_details_y,
                                 wire_type_sizes_x, wire_type_sizes_y,
                                 /*is_dest=*/!is_gather, rng, candidates);
            break;
        }
        case e_sg_conn_kind::PIN: {
            t_physical_tile_type_ptr tile_type = grid.get_physical_type(loc);
            if (tile_type->index != sg_conn.tile_type_index) {
                break;
            }

            const int width_offset = grid.get_width_offset(loc);
            const int height_offset = grid.get_height_offset(loc);
            const int root_x = loc.x - width_offset;
            const int root_y = loc.y - height_offset;
            for (int pin : sg_conn.tile_pins) {
                // A pin on no side of the tile has no RR node, so it cannot be connected
                std::optional<std::pair<int, int>> pin_offsets = find_tile_pin_offsets(tile_type, pin, width_offset, height_offset);
                if (!pin_offsets.has_value()) {
                    continue;
                }

                t_sg_candidate candidate;
                candidate.kind = e_sg_conn_kind::PIN;
                candidate.pin = pin;
                candidate.pin_loc = {root_x + pin_offsets->first,
                                     root_y + pin_offsets->second,
                                     loc.layer_num};
                candidates.push_back(candidate);
            }
            vtr::shuffle(candidates.begin(), candidates.end(), rng);
            break;
        }
        case e_sg_conn_kind::SG: {
            // Instances of one pattern at a location have consecutive ptcs (see assign_local_sg_ptcs())
            const int sg_pattern_index = sg_name_pattern_index.at(sg_conn.sg_name);
            const int pattern_first_ptc = first_ptc[sg_pattern_index].empty() ? 0 : first_ptc[sg_pattern_index].front();
            int pattern_num_instances = 0;
            for (int num : num_instances[sg_pattern_index]) {
                pattern_num_instances += num;
            }

            for (int ptc = pattern_first_ptc; ptc < pattern_first_ptc + pattern_num_instances; ptc++) {
                t_sg_candidate candidate;
                candidate.kind = e_sg_conn_kind::SG;
                candidate.mux_ptc = ptc;
                candidates.push_back(candidate);
            }
            vtr::shuffle(candidates.begin(), candidates.end(), rng);
            break;
        }
        default:
            VTR_ASSERT_MSG(false, "Unknown scatter-gather connection kind");
    }

    for (t_sg_candidate& candidate : candidates) {
        candidate.switch_override_indx = sg_conn.wireconn.switch_override_indx;
    }
}

static std::vector<t_sg_candidate> local_sg_candidates_without_self(const std::vector<t_sg_candidate>& candidates,
                                                                    int own_ptc) {
    auto own_it = std::ranges::find_if(candidates, [own_ptc](const t_sg_candidate& candidate) noexcept {
        return candidate.mux_ptc == own_ptc;
    });
    VTR_ASSERT(own_it != candidates.end());

    const size_t num_candidates = candidates.size();
    const size_t own_position = std::distance(candidates.begin(), own_it);

    std::vector<t_sg_candidate> others;
    others.reserve(num_candidates - 1);
    for (size_t i = 1; i < num_candidates; i++) {
        others.push_back(candidates[(own_position + i) % num_candidates]);
    }

    return others;
}

static void select_local_sg_candidates(const std::vector<t_sg_candidate>& candidates,
                                       int num_conns,
                                       e_sg_distribution distribution,
                                       int instance_index,
                                       vtr::RngContainer& rng,
                                       std::vector<t_sg_candidate>& selected_candidates) {
    const int num_candidates = candidates.size();
    const int num_selected = std::min(num_conns, num_candidates);
    if (num_selected <= 0) {
        return;
    }

    switch (distribution) {
        case e_sg_distribution::REPLICATE:
            selected_candidates.insert(selected_candidates.end(), candidates.begin(), candidates.begin() + num_selected);
            break;
        case e_sg_distribution::ROTATE:
            // Consecutive instances take consecutive windows of the candidates, wrapping around at the end
            for (int i = 0; i < num_selected; i++) {
                selected_candidates.push_back(candidates[(instance_index * num_selected + i) % num_candidates]);
            }
            break;
        case e_sg_distribution::SHUFFLE: {
            std::vector<t_sg_candidate> shuffled_candidates = candidates;
            vtr::shuffle(shuffled_candidates.begin(), shuffled_candidates.end(), rng);
            selected_candidates.insert(selected_candidates.end(), shuffled_candidates.begin(), shuffled_candidates.begin() + num_selected);
            break;
        }
        default:
            VTR_ASSERT_MSG(false, "Unknown scatter-gather distribution");
    }
}

static void connect_local_sg_muxes(const std::vector<t_sg_candidate>& candidates,
                                   int num_conns,
                                   bool is_gather,
                                   bool gathers_from_itself,
                                   e_sg_distribution distribution,
                                   int first_instance_index,
                                   vtr::RngContainer& rng,
                                   std::span<t_bottleneck_link> links) {
    // Advance rng past the draws of the local muxes at earlier locations of the tile. rng is seeded the same way
    // at every location (see local_sg_rng_seed()), so without this the muxes at every location of a tile would make
    // the same 'shuffle' choices. Each earlier mux shuffled the candidates once (see select_local_sg_candidates()),
    // so the same shuffles are repeated on a copy that is thrown away, leaving rng where those muxes left it.
    if (distribution == e_sg_distribution::SHUFFLE && !gathers_from_itself && num_conns > 0) {
        std::vector<t_sg_candidate> discarded_candidates = candidates;
        for (int i_instance = 0; i_instance < first_instance_index; i_instance++) {
            vtr::shuffle(discarded_candidates.begin(), discarded_candidates.end(), rng);
        }
    }

    for (size_t i_instance = 0; i_instance < links.size(); i_instance++) {
        t_bottleneck_link& link = links[i_instance];
        std::vector<t_sg_candidate>& connections = is_gather ? link.gather_fanin_connections : link.scatter_fanout_connections;

        if (gathers_from_itself) {
            // A mux never feeds itself: select from the other instances, starting just after this one
            std::vector<t_sg_candidate> other_candidates = local_sg_candidates_without_self(candidates, link.mux_ptc);
            select_local_sg_candidates(other_candidates, num_conns, distribution, /*instance_index=*/0, rng, connections);
        } else {
            select_local_sg_candidates(candidates, num_conns, distribution, first_instance_index + (int)i_instance, rng, connections);
        }
    }
}

static int local_sg_location_rank_in_tile(const t_sg_location& sg_location,
                                          const DeviceGrid& grid,
                                          const std::vector<bool>& inter_cluster_rr,
                                          const t_physical_tile_loc& loc) {
    const int width_offset = grid.get_width_offset(loc);
    const int height_offset = grid.get_height_offset(loc);
    const int tile_width = grid.get_physical_type(loc)->width;

    int rank = 0;
    for (int dy = 0; dy <= height_offset; dy++) {
        for (int dx = 0; dx < tile_width; dx++) {
            if (dy == height_offset && dx == width_offset) {
                return rank;
            }
            const t_physical_tile_loc tile_loc(loc.x - width_offset + dx, loc.y - height_offset + dy, loc.layer_num);
            if (local_sg_location_matches(sg_location, grid, inter_cluster_rr, tile_loc)) {
                rank++;
            }
        }
    }

    VTR_ASSERT_MSG(false, "loc is a location of its own tile");
    return rank;
}

static void alloc_and_load_local_sg_links(const std::vector<t_scatter_gather_pattern>& sg_patterns,
                                          const std::vector<bool>& inter_cluster_rr,
                                          const t_chan_details& chan_details_x,
                                          const t_chan_details& chan_details_y,
                                          const t_wire_type_sizes& wire_type_sizes_x,
                                          const t_wire_type_sizes& wire_type_sizes_y,
                                          const t_chan_width& nodes_per_chan,
                                          int route_verbosity,
                                          bool device_model_warnings,
                                          std::vector<t_bottleneck_link>& bottleneck_links) {
    if (std::ranges::none_of(sg_patterns, [](const t_scatter_gather_pattern& sg_pattern) noexcept { return sg_pattern.is_local(); })) {
        return;
    }

    const DeviceGrid& grid = g_vpr_ctx.device().grid;

    std::unordered_map<std::string_view, int> sg_name_pattern_index;
    for (size_t i_pattern = 0; i_pattern < sg_patterns.size(); i_pattern++) {
        sg_name_pattern_index[sg_patterns[i_pattern].name] = i_pattern;
    }

    vtr::FormulaParser formula_parser;
    vtr::t_formula_data formula_data;
    formula_data.set_var_value("W", nodes_per_chan.max);

    std::vector<std::vector<int>> first_ptc(sg_patterns.size());
    std::vector<std::vector<int>> num_instances(sg_patterns.size());
    std::vector<t_sg_candidate> candidates;

    for (const t_physical_tile_loc loc : grid.all_locations()) {
        if (assign_local_sg_ptcs(sg_patterns, grid, inter_cluster_rr, loc, formula_parser, formula_data, first_ptc, num_instances) == 0) {
            continue;
        }

        const std::string& tile_type_name = grid.get_physical_type(loc)->name;

        for (size_t i_pattern = 0; i_pattern < sg_patterns.size(); i_pattern++) {
            const t_scatter_gather_pattern& sg_pattern = sg_patterns[i_pattern];

            for (size_t i_location = 0; i_location < sg_pattern.sg_locations.size(); i_location++) {
                const int num_location_instances = num_instances[i_pattern][i_location];
                if (num_location_instances == 0) {
                    continue;
                }

                const t_sg_location& sg_location = sg_pattern.sg_locations[i_location];
                auto sg_link_it = std::ranges::find_if(sg_pattern.sg_links, [&sg_location](const t_sg_link& link) noexcept {
                    return link.name == sg_location.sg_link_name;
                });
                VTR_ASSERT(sg_link_it != sg_pattern.sg_links.end());
                VTR_ASSERT(sg_link_it->mux_index.has_value());

                // Create the local muxes of this <sg_location> at loc. Their connections are added below.
                const size_t first_link_index = bottleneck_links.size();
                for (int i_instance = 0; i_instance < num_location_instances; i_instance++) {
                    bottleneck_links.push_back(t_bottleneck_link{.gather_loc = loc,
                                                                 .scatter_loc = loc,
                                                                 .arch_wire_switch = sg_link_it->mux_index.value(),
                                                                 .parallel_segment_index = ARCH_FPGA_UNDEFINED_VAL,
                                                                 .R_metal = 0.,
                                                                 .C_metal = 0.,
                                                                 .chan_type = e_rr_type::MUX,
                                                                 .bidir = false,
                                                                 .gather_fanin_connections = {},
                                                                 .scatter_fanout_connections = {},
                                                                 .mux_ptc = first_ptc[i_pattern][i_location] + i_instance});
                }

                // Every connection specification has its own candidates and random number generator. The
                // candidates are the same for all instances; the distribution decides which ones each instance gets.
                // The instances are numbered across the tile, so that the locations of a tile larger than 1x1 share
                // its pins instead of all selecting the same ones.
                const int first_instance_index = local_sg_location_rank_in_tile(sg_location, grid, inter_cluster_rr, loc)
                                                 * num_location_instances;
                for (bool is_gather : {true, false}) {
                    const std::vector<t_sg_conn>& sg_conns = is_gather ? sg_pattern.gather_conns : sg_pattern.scatter_conns;

                    for (size_t i_conn = 0; i_conn < sg_conns.size(); i_conn++) {
                        const t_sg_conn& sg_conn = sg_conns[i_conn];
                        vtr::RngContainer rng(local_sg_rng_seed(sg_pattern.name, i_location, is_gather, i_conn, tile_type_name));

                        collect_local_sg_candidates(sg_conn, is_gather, loc, grid,
                                                    chan_details_x, chan_details_y, wire_type_sizes_x, wire_type_sizes_y,
                                                    sg_name_pattern_index, first_ptc, num_instances, rng, candidates);

                        const int num_conns = formula_parser.parse_formula(sg_conn.wireconn.num_conns_formula, formula_data);
                        const bool gathers_from_itself = (sg_conn.kind == e_sg_conn_kind::SG && sg_conn.sg_name == sg_pattern.name);
                        connect_local_sg_muxes(candidates, num_conns, is_gather, gathers_from_itself, sg_location.distribution,
                                               first_instance_index, rng,
                                               std::span<t_bottleneck_link>(bottleneck_links).subspan(first_link_index));
                    }
                }

                for (size_t i_link = first_link_index; i_link < bottleneck_links.size(); i_link++) {
                    const t_bottleneck_link& link = bottleneck_links[i_link];
                    VTR_LOGV_WARN(device_model_warnings && route_verbosity > 1
                                      && (link.gather_fanin_connections.empty() || link.scatter_fanout_connections.empty()),
                                  "Local mux %d of scatter-gather pattern '%s' at location (layer=%i, x=%i, y=%i) "
                                  "has %zu fan-in and %zu fan-out connections\n",
                                  link.mux_ptc, sg_pattern.name.c_str(), loc.layer_num, loc.x, loc.y,
                                  link.gather_fanin_connections.size(), link.scatter_fanout_connections.size());
                }
            }
        }
    }
}

//
// Non-static Function Definitions
//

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
                                                                         bool device_model_warnings) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;

    // Storage for identifying source/destination channels of an SG link.
    // These vectors are reused for SG links at all locations to avoid memory re-allocation.
    std::vector<t_chan_loc> gather_channels, scatter_channels;

    // Persistent storage for source (gather) and destination (scatter) wire candidates.
    // Reused across iterations to minimize memory re-allocations.
    // In a "Forward" connection, signal flows from the gather location to the scatter location.
    // For bidirectional (BIDIR) SG links, signal can also flow in the reverse direction:
    // being driven by wires at the scatter location to drive wires at the gather location.
    // These vectors store the physical wire segments identified for each endpoint and direction.
    std::vector<t_sg_candidate> fwd_gather_wire_candidates, fwd_scatter_wire_candidates;
    std::vector<t_sg_candidate> rev_gather_wire_candidates, rev_scatter_wire_candidates;

    vtr::FormulaParser formula_parser;
    vtr::t_formula_data formula_data;

    std::vector<t_bottleneck_link> bottleneck_links;

    // Handle 3D storage: if we have a multi-layer device, we organize inter-layer links
    // spatially (by X,Y) for easier lookup during RR graph construction.
    interdie_3d_links.clear();
    if (grid.get_num_layers() > 1) {
        interdie_3d_links = vtr::NdMatrix<std::vector<t_bottleneck_link>, 2>({grid.width(), grid.height()});
    }

    // Pre-calculate the mapping of wire type names to their indices in the channel
    // to avoid re-scanning the entire channel width.
    const auto [wire_type_sizes_x, wire_type_sizes_y] = count_wire_type_sizes(chan_details_x, chan_details_y, nodes_per_chan);

    for (const t_scatter_gather_pattern& sg_pattern : scatter_gather_patterns) {
        // Local patterns create mux nodes inside tiles; they are handled by alloc_and_load_local_sg_links() below
        if (sg_pattern.is_local()) {
            continue;
        }

        // Non-local patterns always have exactly one wire specification in each of <gather> and <scatter>
        VTR_ASSERT(sg_pattern.gather_conns.size() == 1 && sg_pattern.gather_conns[0].kind == e_sg_conn_kind::WIRE);
        VTR_ASSERT(sg_pattern.scatter_conns.size() == 1 && sg_pattern.scatter_conns[0].kind == e_sg_conn_kind::WIRE);
        const t_wireconn_inf& gather_wireconn = sg_pattern.gather_conns[0].wireconn;
        const t_wireconn_inf& scatter_wireconn = sg_pattern.scatter_conns[0].wireconn;

        for (const t_sg_location& sg_loc_info : sg_pattern.sg_locations) {

            // Sweep every location in the grid to find valid gather (source) points.
            for (const t_physical_tile_loc gather_loc : grid.all_locations()) {
                // Skip locations that don't match the pattern's region.
                if (sb_not_here(grid, inter_cluster_rr, gather_loc, sg_loc_info.type, sg_loc_info.region)) {
                    continue;
                }

                // Find the specific SG link definition to get X/Y/Z offsets and wire segment type.
                auto sg_link_it = std::ranges::find_if(sg_pattern.sg_links,
                                                       [&](const t_sg_link& link) noexcept {
                                                           return link.name == sg_loc_info.sg_link_name;
                                                       });

                VTR_ASSERT(sg_link_it != sg_pattern.sg_links.end());
                const t_sg_link& sg_link = *sg_link_it;

                VTR_ASSERT(vtr::exactly_k_conditions(1, sg_link.x_offset != 0, sg_link.y_offset != 0, sg_link.z_offset != 0));
                // Calculate where the scatter (destination) switch block is physically located.
                t_physical_tile_loc scatter_loc;
                scatter_loc.x = gather_loc.x + sg_link.x_offset;
                scatter_loc.y = gather_loc.y + sg_link.y_offset;
                scatter_loc.layer_num = gather_loc.layer_num + sg_link.z_offset;

                if (!is_loc_on_chip(scatter_loc)) {
                    continue;
                }

                // No CHANZ connection at switch blocks with short SB types (e.g. TSV holes).
                if (sg_link.z_offset != 0
                    && (is_short_switchblock_at_loc(grid, gather_loc) || is_short_switchblock_at_loc(grid, scatter_loc))) {
                    VTR_LOGV_WARN(device_model_warnings && route_verbosity > 1,
                                  "Deliberately skipped inter-layer SG connections for pattern '%s' with SG link '%s' "
                                  "at gather (%i, %i, %i) and scatter (%i, %i, %i) "
                                  "due to short switchblock locations\n",
                                  sg_pattern.name.c_str(), sg_link.name.c_str(),
                                  gather_loc.layer_num, gather_loc.x, gather_loc.y,
                                  scatter_loc.layer_num, scatter_loc.x, scatter_loc.y);
                    continue;
                }

                // Determine the routing resources (CHANX/CHANY/CHANZ) involved based on the offset axis.
                const std::vector<t_segment_inf>& segment_inf = (sg_link.x_offset != 0) ? segment_inf_x : (sg_link.y_offset != 0) ? segment_inf_y
                                                                                                                                  : segment_inf_z;

                const e_rr_type chan_type = (sg_link.x_offset != 0) ? e_rr_type::CHANX : (sg_link.y_offset != 0) ? e_rr_type::CHANY
                                                                                                                 : e_rr_type::CHANZ;

                auto seg_it = std::ranges::find_if(segment_inf,
                                                   [&](const t_segment_inf& seg) noexcept {
                                                       return seg.name == sg_link.seg_type;
                                                   });

                VTR_ASSERT(seg_it != segment_inf.end());
                const t_segment_inf& wire_segment = *seg_it;

                // Collect wires for the forward path (gather -> scatter).
                int fwd_bottleneck_fanin = 0;
                int fwd_bottleneck_fanout = 0;
                collect_sg_wire_candidates(gather_wireconn, scatter_wireconn,
                                           gather_loc, scatter_loc, chan_details_x, chan_details_y,
                                           wire_type_sizes_x, wire_type_sizes_y, formula_parser, formula_data,
                                           gather_channels, scatter_channels, rng,
                                           fwd_gather_wire_candidates, fwd_scatter_wire_candidates,
                                           fwd_bottleneck_fanin, fwd_bottleneck_fanout);

                // Collect wires for the reverse path if the link is bidirectional.
                int rev_bottleneck_fanin = 0;
                int rev_bottleneck_fanout = 0;
                if (sg_pattern.type == e_scatter_gather_type::BIDIR) {
                    t_wireconn_inf rev_gather_pattern = mirror_sg_pattern(gather_wireconn, sg_link);
                    t_wireconn_inf rev_scatter_pattern = mirror_sg_pattern(scatter_wireconn, sg_link);

                    collect_sg_wire_candidates(rev_gather_pattern, rev_scatter_pattern,
                                               scatter_loc, gather_loc, chan_details_x, chan_details_y,
                                               wire_type_sizes_x, wire_type_sizes_y, formula_parser, formula_data,
                                               gather_channels, scatter_channels, rng,
                                               rev_gather_wire_candidates, rev_scatter_wire_candidates,
                                               rev_bottleneck_fanin, rev_bottleneck_fanout);
                }

                if (fwd_bottleneck_fanin == 0 || fwd_bottleneck_fanout == 0) {

                    VTR_LOGV_WARN(device_model_warnings && route_verbosity > 1 && fwd_bottleneck_fanin == 0,
                                  "Scatter-gather pattern '%s' with SG link '%s' at location (layer=%i, x=%i, y=%i) "
                                  "has zero gather fanin connections (candidates=%zu)\n",
                                  sg_pattern.name.c_str(), sg_link.name.c_str(),
                                  gather_loc.layer_num, gather_loc.x, gather_loc.y,
                                  fwd_gather_wire_candidates.size());

                    VTR_LOGV_WARN(device_model_warnings && route_verbosity > 1 && fwd_bottleneck_fanout == 0,
                                  "Scatter-gather pattern '%s' with SG link '%s' at location (layer=%i, x=%i, y=%i) "
                                  "has zero scatter fanout connections (candidates=%zu)\n",
                                  sg_pattern.name.c_str(), sg_link.name.c_str(),
                                  scatter_loc.layer_num, scatter_loc.x, scatter_loc.y,
                                  fwd_scatter_wire_candidates.size());
                    // Although the link doesn't seem to have any fan-in or fan-out connections,
                    // we still create the link. It may connect to IPIN/OPIN nodes.
                    // continue;
                }

                formula_data.clear();
                formula_data.set_var_value("W", nodes_per_chan.max);
                const int num_instances = formula_parser.parse_formula(sg_loc_info.num, formula_data);
                VTR_ASSERT(num_instances > 0);

                const bool is_3d_link = (sg_link.z_offset != 0);
                if (is_3d_link) {
                    interdie_3d_links[gather_loc.x][gather_loc.y].reserve(interdie_3d_links[gather_loc.x][gather_loc.y].size() + num_instances);
                } else {
                    bottleneck_links.reserve(bottleneck_links.size() + num_instances);
                }

                // Populate the actual bottleneck links.
                for (int i_bottleneck = 0; i_bottleneck < num_instances; i_bottleneck++) {
                    t_bottleneck_link bottleneck_link;
                    bottleneck_link.gather_loc = gather_loc;
                    bottleneck_link.scatter_loc = scatter_loc;
                    bottleneck_link.gather_fanin_connections.reserve(fwd_bottleneck_fanin);
                    bottleneck_link.scatter_fanout_connections.reserve(fwd_bottleneck_fanout);
                    bottleneck_link.bidir = (sg_pattern.type == e_scatter_gather_type::BIDIR);

                    // Combine forward and reverse candidates into the final link object.
                    // This allows the RR builder to know which physical wires can drive this link.
                    for (int i = 0; i < fwd_bottleneck_fanin; i++) {
                        int i_g = i % fwd_bottleneck_fanin;
                        bottleneck_link.gather_fanin_connections.push_back(fwd_gather_wire_candidates[i_g]);
                    }

                    for (int i = 0; i < rev_bottleneck_fanin; i++) {
                        int i_g = i % rev_bottleneck_fanin;
                        bottleneck_link.gather_fanin_connections.push_back(rev_gather_wire_candidates[i_g]);
                    }

                    for (int i = 0; i < fwd_bottleneck_fanout; i++) {
                        int i_s = i % fwd_bottleneck_fanout;
                        bottleneck_link.scatter_fanout_connections.push_back(fwd_scatter_wire_candidates[i_s]);
                    }

                    for (int i = 0; i < rev_bottleneck_fanout; i++) {
                        int i_s = i % rev_bottleneck_fanout;
                        bottleneck_link.scatter_fanout_connections.push_back(rev_scatter_wire_candidates[i_s]);
                    }

                    // Assign electrical and architectural properties from the segment information.
                    bottleneck_link.chan_type = chan_type;
                    bottleneck_link.parallel_segment_index = std::distance(segment_inf.begin(), seg_it);
                    bottleneck_link.R_metal = seg_it->Rmetal;
                    bottleneck_link.C_metal = seg_it->Cmetal;

                    // Choose the correct switch (INC vs DEC) based on the link's physical direction.
                    if (sg_link.mux_index.has_value()) {
                        bottleneck_link.arch_wire_switch = sg_link.mux_index.value();
                    } else {
                        const bool has_negative_offset = is_3d_link
                                                             ? (sg_link.z_offset < 0)
                                                             : (sg_link.x_offset < 0 || sg_link.y_offset < 0);

                        if (has_negative_offset
                            && wire_segment.arch_wire_switch_dec != ARCH_FPGA_UNDEFINED_VAL
                            && sg_pattern.type != e_scatter_gather_type::BIDIR) {
                            bottleneck_link.arch_wire_switch = wire_segment.arch_wire_switch_dec;
                        } else {
                            bottleneck_link.arch_wire_switch = wire_segment.arch_wire_switch;
                        }
                    }

                    if (is_3d_link) {
                        interdie_3d_links[gather_loc.x][gather_loc.y].push_back(std::move(bottleneck_link));
                    } else {
                        bottleneck_links.push_back(std::move(bottleneck_link));
                    }
                }
            }
        }
    }

    // Local links go last, so that the links above (and their RR nodes) are the same with or without local patterns
    alloc_and_load_local_sg_links(scatter_gather_patterns, inter_cluster_rr,
                                  chan_details_x, chan_details_y, wire_type_sizes_x, wire_type_sizes_y,
                                  nodes_per_chan, route_verbosity, device_model_warnings, bottleneck_links);

    return bottleneck_links;
}

void convert_interposer_cuts_to_sg_patterns(const std::vector<t_layer_def>& interposer_inf,
                                            std::vector<t_scatter_gather_pattern>& sg_patterns) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const DeviceGrid& grid = device_ctx.grid;

    const size_t num_layers = grid.get_num_layers();
    const size_t grid_width = grid.width();
    const size_t grid_height = grid.height();

    VTR_ASSERT(interposer_inf.size() == num_layers);

    vtr::FormulaParser formula_parser;
    vtr::t_formula_data formula_data;

    // Step 1: Iterate over all layers in the device grid
    for (size_t layer = 0; layer < num_layers; layer++) {

        // Step 2: Process each interposer cut (vertical or horizontal) on this layer
        for (const t_interposer_cut_inf& cut_inf : interposer_inf[layer].interposer_cuts) {

            const int cut_loc = adjust_interposer_cut_location(grid, layer, cut_inf.dim, cut_inf.loc,
                                                               formula_parser, formula_data, /*print_warning=*/false);
            e_interposer_cut_type cut_type = cut_inf.dim;

            // Step 3: For each inter-die wire defined at this cut, compute its SG region
            for (const t_interdie_wire_inf& wire_inf : cut_inf.interdie_wires) {

                // Parse offset expressions and compute absolute start/end positions of the region
                const int start = wire_inf.offset.start + cut_loc;
                const int end = wire_inf.offset.end + cut_loc;
                const int incr = wire_inf.offset.increment;

                VTR_ASSERT_SAFE(incr >= 0);
                VTR_ASSERT_SAFE(start <= end);

                // Step 4: Find the corresponding SG pattern by name
                auto sg_it = std::ranges::find_if(sg_patterns, [&wire_inf](const t_scatter_gather_pattern& sg) noexcept {
                    return wire_inf.sg_name == sg.name;
                });
                // Must exist; SG pattern names must match between interposer XML and SG patterns
                VTR_ASSERT(sg_it != sg_patterns.end());
                if (sg_it->is_local()) {
                    VPR_FATAL_ERROR(VPR_ERROR_ARCH,
                                    "Interdie wire uses scatter-gather pattern '%s', whose <sg_link> offsets are all zero. "
                                    "Interdie wires need a pattern whose links cross the cut.\n",
                                    sg_it->name.c_str());
                }

                // Step 5: Evaluate the location specification parallel to the cut
                const t_grid_loc_spec& parallel_loc = wire_inf.parallel_to_cut_loc;
                formula_data.clear();
                formula_data.set_var_value("W", grid_width);
                formula_data.set_var_value("H", grid_height);

                t_sb_loc_spec parallel_spec;
                parallel_spec.start = formula_parser.parse_formula(parallel_loc.start_expr, formula_data);
                parallel_spec.end = formula_parser.parse_formula(parallel_loc.end_expr, formula_data);
                parallel_spec.incr = formula_parser.parse_formula(parallel_loc.incr_expr, formula_data);
                parallel_spec.repeat = formula_parser.parse_formula(parallel_loc.repeat_expr, formula_data);

                // Step 6: Define the spatial region (X/Y span) for this SG link.
                // The offset defines the span perpendicular to the cut; parallel_spec defines the span along the cut.
                t_sb_loc_spec perpendicular_spec;
                perpendicular_spec.start = start;
                perpendicular_spec.end = end;
                perpendicular_spec.incr = incr;
                perpendicular_spec.repeat = std::numeric_limits<int>::max();

                t_specified_loc region;
                if (cut_type == e_interposer_cut_type::VERT) {
                    // Vertical cut: X crosses the cut, Y runs along it
                    region.reg_x = perpendicular_spec;
                    region.reg_y = parallel_spec;
                } else {
                    VTR_ASSERT(cut_type == e_interposer_cut_type::HORZ);
                    // Horizontal cut: Y crosses the cut, X runs along it
                    region.reg_x = parallel_spec;
                    region.reg_y = perpendicular_spec;
                }

                // Step 7: Build an SG location entry describing where to instantiate links
                t_sg_location sg_location{.type = e_sb_location::E_XY_SPECIFIED,
                                          .region = region,
                                          .num = wire_inf.num,
                                          .sg_link_name = wire_inf.sg_link};

                // Step 8: Append this region definition to the matched SG pattern
                sg_it->sg_locations.push_back(std::move(sg_location));
            }
        }
    }
}

void compute_non_3d_sg_link_geometry(const t_bottleneck_link& link,
                                     e_rr_type& chan_type,
                                     int& xlow,
                                     int& xhigh,
                                     int& ylow,
                                     int& yhigh,
                                     Direction& direction) {
    const t_physical_tile_loc& src_loc = link.gather_loc;
    const t_physical_tile_loc& dst_loc = link.scatter_loc;
    VTR_ASSERT_SAFE(src_loc.layer_num == dst_loc.layer_num);

    if (dst_loc.x > src_loc.x) {
        chan_type = e_rr_type::CHANX;
        ylow = yhigh = dst_loc.y;
        xlow = src_loc.x + 1;
        xhigh = dst_loc.x;
        direction = Direction::INC;
    } else if (dst_loc.x < src_loc.x) {
        chan_type = e_rr_type::CHANX;
        ylow = yhigh = dst_loc.y;
        xlow = dst_loc.x + 1;
        xhigh = src_loc.x;
        direction = Direction::DEC;
    } else if (dst_loc.y > src_loc.y) {
        chan_type = e_rr_type::CHANY;
        xlow = xhigh = dst_loc.x;
        ylow = src_loc.y + 1;
        yhigh = dst_loc.y;
        direction = Direction::INC;
    } else if (dst_loc.y < src_loc.y) {
        chan_type = e_rr_type::CHANY;
        xlow = xhigh = dst_loc.x;
        ylow = dst_loc.y + 1;
        yhigh = src_loc.y;
        direction = Direction::DEC;
    } else {
        VTR_ASSERT_MSG(false, "Source and destination locations cannot be identical.");
    }

    if (link.bidir) {
        direction = Direction::BIDIR;
    }
}

#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <vector>
#include "switchblock_types.h"
#include "arch_types.h"

/**
 * @brief Enumeration for the type field of an <sg_pattern> tag. With UNIDIR the gather pattern makes a mux which is connected by a node
 * to the scatter pattern of edges. With BIDIR, the structure is made symmetric with a gather mux and a scatter edge pattern on each end
 * of the node linking them.
 */
enum class e_scatter_gather_type {
    UNIDIR, ///< Unidirectional connection
    BIDIR   ///< Bidirectional connection
};

/**
 * @brief Kind of routing resources that one connection specification of a <gather> or <scatter> tag selects.
 */
enum class e_sg_conn_kind {
    WIRE, ///< Routing wires, from a <wireconn> tag. This is the only kind allowed in non-local patterns.
    PIN,  ///< Pins of a tile port, from a <pinconn> tag. Only allowed in local patterns.
    SG    ///< Local muxes of a local pattern at the same location, from a <sgconn> tag. Only allowed in the <gather> of local patterns.
};

/**
 * @brief How the instances of a pattern at one location share the candidates of each connection specification.
 *
 * With N candidates, k connections per instance and instances numbered i = 0, 1, ...:
 * - REPLICATE: every instance gets the first k candidates. This is the behaviour of non-local patterns.
 * - ROTATE: instance i gets candidates (i*k + j) mod N for j = 0..k-1, so all candidates are used once
 *   there are enough instances. This is the default for local patterns.
 * - SHUFFLE: every instance gets the first k candidates of its own random permutation.
 */
enum class e_sg_distribution {
    REPLICATE,
    ROTATE,
    SHUFFLE
};

/**
 * @brief Struct containing information of an <sg_location> tag.
 * An <sg_location> tag instantiates the scatter-gather pattern in some switchblock locations within the device.
 * `region` is only valid if type == e_sb_location::E_XY_SPECIFIED.
 * The members after `sg_link_name` are only used by local patterns (see t_scatter_gather_pattern::is_local()).
 */
struct t_sg_location {
    e_sb_location type;       ///< Type of locations that the pattern is instantiated at.
    t_specified_loc region;   ///< Specification of the region where gather is applied
    std::string num;          ///< Formula (variable W = channel width) for number of scatter-gather pattern instantiations per location.
    std::string sg_link_name; ///< Name of scatter-gather link to be used.

    /// Index (t_physical_tile_type::index) of the tile type whose grid locations get local muxes.
    int tile_type_index = ARCH_FPGA_UNDEFINED_VAL;
    /// How the instances created at one location share the candidates of each connection specification.
    e_sg_distribution distribution = e_sg_distribution::REPLICATE;
    /// If set, only the grid locations at this x offset from the tile root get local muxes.
    std::optional<int> width_offset = std::nullopt;
    /// If set, only the grid locations at this y offset from the tile root get local muxes.
    std::optional<int> height_offset = std::nullopt;
};

/**
 * @brief Struct containing information of a <sg_link> tag.
 * This tag describes how and where the scatter (fanout) happens relative to the gather (fanin).
 */
struct t_sg_link {
    /// Name of the sg_link.
    std::string name;
    /// If set, index into the architecture switch list (`t_arch_switch_inf`) for the
    /// gather mux (resolved from the `mux` attribute on `<sg_link>`). Unset when `mux` is empty.
    std::optional<int> mux_index;
    /// Segment/wire used to move through the device to the scatter location.
    std::string seg_type;
    /// X offset of where the scatter happens relative to the gather. If set, the Y and Z offsets must be zero.
    int x_offset;
    /// Y offset of where the scatter happens relative to the gather. If set, the X and Z offsets must be zero.
    int y_offset;
    /// Z offset of where the scatter happens relative to the gather. If set, the X and Y offsets must be zero.
    int z_offset;

    /// @brief Returns true if all offsets are zero, i.e. the link creates a local mux instead of a wire.
    bool is_local() const {
        return x_offset == 0 && y_offset == 0 && z_offset == 0;
    }
};

/**
 * @brief Struct containing information of one <wireconn>, <pinconn> or <sgconn> tag inside a <gather> or <scatter> tag.
 */
struct t_sg_conn {
    /// Kind of routing resources this specification selects.
    e_sg_conn_kind kind = e_sg_conn_kind::WIRE;
    /// Every kind uses `num_conns_formula` (connections per instance) and `switch_override_indx` (switch of
    /// the edges this specification creates). Only WIRE uses the switchpoint sets and `sides`.
    t_wireconn_inf wireconn;
    /// PIN only: index (t_physical_tile_type::index) of the tile type whose pins are selected.
    int tile_type_index = ARCH_FPGA_UNDEFINED_VAL;
    /// PIN only: physical pin indices of the selected pins in the tile, in increasing pin order of the port.
    std::vector<int> tile_pins;
    /// SG only: name of the local pattern whose instances are selected.
    std::string sg_name;
};

/**
 * @brief Struct containing information of a <sg_pattern> tag. When instantiated in the device using sg_locations,
 * a scatter-gather pattern defined by this struct gathers connections according to gather_conns, moves through
 * the device using one of the sg_links and fans out or scatters the connections according to scatter_conns.
 *
 * A pattern whose links all have zero offsets is a local pattern: each instance is a mux node (e_rr_type::MUX)
 * inside a tile instead of a wire. Non-local patterns have exactly one WIRE specification in gather_conns and
 * one in scatter_conns.
 */
struct t_scatter_gather_pattern {
    std::string name;
    e_scatter_gather_type type;
    std::vector<t_sg_conn> gather_conns;  ///< Connection specifications of the <gather> tag.
    std::vector<t_sg_conn> scatter_conns; ///< Connection specifications of the <scatter> tag.
    std::vector<t_sg_link> sg_links;
    std::vector<t_sg_location> sg_locations;

    /// @brief Returns true if this is a local pattern, i.e. all of its links have zero offsets.
    bool is_local() const {
        return !sg_links.empty() && std::ranges::all_of(sg_links, [](const t_sg_link& link) noexcept { return link.is_local(); });
    }
};

/// Defines how OPINs connect to CHANZ wires via switch blocks.
enum class e_3d_opin_connectivity_type {
    /// Default for 2D devices or 3D architectures without this type of connection.
    UNDEFINED,

    /**
     * @brief Each side's OPINs connect to the two Switch Blocks at the corners of that side.
     * * @code
     *   (SB) Top-Left  <--- (Top OPINs)    ---> (SB) Top-Right
     *         ^                                       ^
     *         |                                       |
     *   (Left OPINs)         [ CLB ]            (Right OPINs)
     *         |                                       |
     *         v                                       v
     *   (SB) Bot-Left  <--- (Bottom OPINs) ---> (SB) Bot-Right
     * @endcode
     */
    PER_SIDE,

    /**
     * @brief All OPINs from all four sides connect exclusively to the Top-Right Switch Block.
     * This creates a high-congestion "exit point" for all signals in the tile.
     * @code
     *                                    (SB) Top-Right
     *                                          ^
     *                                          |
     *  [ CLB ] <----- (All OPINs route here) --/
     * @endcode
     */
    PER_BLOCK
};

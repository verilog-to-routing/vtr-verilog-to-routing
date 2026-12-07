#pragma once
/****************************************************************************************
 * Y.G.THIEN
 * 29 AUG 2012
 *
 * This file contains functions related to placement macros. The term "placement macros"
 * refers to a structure that contains information on blocks that need special treatment
 * during placement and possibly routing.
 *
 * An example of placement macros is a carry chain. Blocks in a carry chain have to be
 * placed in a specific orientation or relative placement so that the carry_in's and the
 * carry_out's are properly aligned. With that, the carry chains would be able to use the
 * direct connections specified in the arch file. Direct connections with the pin's
 * fc_value 0 would be treated specially in routing where the whole carry chain would be
 * treated as a unit and regular routing would not be used to connect the carry_in's and
 * carry_out's. Floorplanning constraints may also be an example of placement macros.
 *
 * The only placement macros derived from the architecture are the carry chains, with limited
 * functionality. A user can also define placement macros through the relative placement
 * constraints.
 *
 * Current support for placement macros are:
 * (1) The arch parser for direct connections is working. The specifications of the direct
 * connections are specified in sample_adder_arch.xml and also in the
 * VPR_User_Manual.doc
 * (2) The placement macros allocator and loader is working.
 * (3) The initial placement of placement macros that respects the restrictions of the
 * placement macros is working.
 * (4) The post-placement legality check for placement macros is working.
 *
 * Current limitations on placement macros are:
 * (1) One block could only be a part of a carry chain. In the future, if a block is part
 * of multiple placement macros, we should load 1 huge placement macro instead of
 * multiple placement macros that contain the same block.
 * (2) Bus direct connections (direct connections with multiple bits) are supported.
 * However, a 2-bit carry chain when loaded would become 2 1-bit carry chains.
 * And because of (1), only 1 1-bit carry chain would be loaded. In the future,
 * placement macros with multiple-bit connections or multiple 1-bit connections
 * should be allowed.
 * (3) Placement macros that span longer or wider than the chip would cause an error.
 * In the future, we *might* expand the size of the chip to accommodate such
 * placement macros that are crucial.
 *
 * In order for the carry chain support to work, two changes are required in the
 * arch file.
 * (1) For carry chain support, added in a new child in <layout> called <directlist>.
 * <directlist> specifies a list of available direct connections on the FPGA chip
 * that are necessary for direct carry chain connections. These direct connections
 * would be treated specially in routing if the fc_value for the pins is specified
 * as 0. Note that only direct connections that has fc_value 0 could be used as a
 * carry chain.
 *
 * A <directlist> may have 0 or more children called <direct>. For each <direct>,
 * there are the following fields:
 * 1) name:  This specifies the name given to this particular direct connection.
 * 2) from_pin:  This specifies the SOURCEs for this direct connection. The format
 * could be as following:
 * a) type_name.port_name, for all the pins in this port.
 * b) type_name.port_name [end_pin_index:start_pin_index], for a
 * single pin, the end_pin_index and start_pin_index could be
 * the same.
 * 3) to_pin:  This specifies the SINKs for this direct connection. The format is
 * the same as from_pin.
 * Note that the width of the from_pin and to_pin has to match.
 * 4) x_offset: This specifies the x direction that this connection is going from
 * SOURCEs to SINKs.
 * 5) y_offset: This specifies the y direction that this connection is going from
 * SOURCEs to SINKs.
 * Note that the x_offset and y_offset could not both be 0.
 * 6) z_offset: This specifies the z sublocations that all the blocks in this
 * direct connection to be at.
 *
 * The example of a direct connection specification below shows a possible carry chain
 * connection going north on the FPGA chip:
 * _______________________________________________________________________________
 * | <directlist>                                                                  |
 * |   <direct name="adder_carry" from_pin="adder.cout" to_pin="adder.cin"         |
 * |           x_offset="0" y_offset="1" z_offset="0"/>                            |
 * | </directlist>                                                                 |
 * |_______________________________________________________________________________|
 * A corresponding arch file that has this direct connection is sample_adder_arch.xml
 * A corresponding blif file that uses this direct connection is adder.blif
 *
 * (2) As mentioned in (1), carry chain connections using the directs would only be
 * recognized if the pin's fc_value is 0. In order to achieve this, pin-based fc_value
 * is required. Hence, the new <fc> tag replaces both <fc_in> and <fc_out> tags.
 *
 * A <fc> tag may have 0 or more children called <pin>. For each <fc>, there are the
 * following fields:
 * 1) in_type: This specifies the default fc_type for input pins. They could
 * be "frac", "abs" or "full".
 * 2) in_val: This specifies the default fc_value for input pins.
 * 3) out_type: This specifies the default fc_type for output pins. They could
 * be "frac", "abs" or "full".
 * 4) out_val: This specifies the default fc_value for output pins.
 *
 * As for the <pin> children, there are the following fields:
 * 1) name: This specifies the name of the port/pin that the fc_type and fc_value
 * apply to. The name have to be in the format "port_name" or
 * "port_name [end_pin_index:start_pin_index]" where port_name is the name
 * of the port it apply to while end_pin_index and start_pin_index could
 * be specified to apply the fc_type and fc_value that follows to part of
 * a bus (multi-pin) port.
 * 2) fc_type: This specifies the fc_type that would be applied to the specified pins.
 * 3) fc_val: This specifies the fc_value that would be applied to the specified pins.
 *
 * The example of a pin-based fc_value specification below shows that the fc_values for
 * the cout and the cin ports are 0:
 * _______________________________________________________________________________
 * | <fc in_type="frac" in_val="0.15" out_type="frac"      |
 * |     out_val="0.15">                                                   |
 * |    <pin name="cin" fc_type="frac" fc_val="0"/>                                |
 * |    <pin name="cout" fc_type="frac" fc_val="0"/>                               |
 * | </fc>                                                                         |
 * |_______________________________________________________________________________|
 * A corresponding arch file that has this direct connection is sample_adder_arch.xml
 * A corresponding blif file that uses this direct connection is adder.blif
 *
 ****************************************************************************************/

#include <vector>

#include "clustered_netlist_fwd.h"
#include "physical_types.h"
#include "user_relative_macros.h"
#include "vpr_types.h"

class AtomLookup;
class AtomNetlist;
class DeviceGrid;

/**
 * @struct t_pl_macro_member
 * @brief The placement macro structure.
 */
struct t_pl_macro_member {
    ///@brief The cluster_ctx.blocks index of this block.
    ClusterBlockId blk_index;
    ///@brief The location offset from the first macro member to this member
    t_pl_offset offset;
};

/**
 * @struct t_pl_macro_direct_link
 * @brief A dedicated <direct> link between two members of a placement macro.
 *
 * The link only exists where no <direct_cut> of the direct separates the two members,
 * so every position where a macro may be placed must keep all its links uncut.
 */
struct t_pl_macro_direct_link {
    ///@brief Offset, from the macro head, of the member that drives the link.
    t_pl_offset from_offset;
    ///@brief Offset, from the macro head, of the member that receives the link.
    t_pl_offset to_offset;
    ///@brief Index of the <direct> (in t_arch::directs) that implements the link.
    int direct_idx = UNDEFINED;
};

struct t_pl_macro {
    ///@brief A vector of blocks in this macro [0:num_macro-1].
    std::vector<t_pl_macro_member> members;

    ///@brief The <direct> (index in t_arch::directs) the macro was built from; UNDEFINED
    ///       for relative placement macros.
    int direct_idx = UNDEFINED;

    ///@brief The direct links between members that must not be split by a <direct_cut>.
    ///       For a macro built from a direct, these link each member to the next one. A
    ///       relative placement macro holds the links of the chains it absorbed.
    std::vector<t_pl_macro_direct_link> direct_links;

    ///@brief The relative placement macro this macro was built from; invalid
    ///       if the macro was derived from the architecture's direct connections.
    UserRelativeMacroId relative_placement_macro_id;

    ///@brief Whether the macro was built from a relative placement macro.
    bool is_relative_placement_macro() const { return relative_placement_macro_id.is_valid(); }
};

class PlaceMacros {
  public:
    /**
     * @brief Allocates and loads the placement macros.
     * @details The following steps are taken in this methodL
     * (1) First, go through all the block types and mark down the pins that could possibly
     * be part of a placement macros.
     * (2) Then, go through the netlist of all the pins marked in (1) to find out all the
     * heads of the placement macros using criteria depending on the type of placement
     * macros. For carry chains, the heads of the placement macros are blocks with
     * carry_in's not connected to any nets (OPEN) while the carry_out's connected to the
     * netlist with only 1 SINK.
     * (3) Traverse from the heads to the tails of the placement macros and load the
     * information in the t_pl_macro data structure. Similar to (2), tails are identified
     * with criteria depending on the type of placement macros. For carry chains, the
     * tails are blocks with carry_out's not connected to any nets (OPEN) while the
     * carry_in's is connected to the netlist which has only 1 SINK.
     * (4) Append the macros defined by the relative placement constraints,
     * merging each with any architecture-derived macro it shares a cluster with.
     * @param directs
     * @param relative_macros The relative placement macros; may be empty.
     */
    PlaceMacros(const std::vector<t_direct_inf>& directs,
                const std::vector<t_physical_tile_type>& physical_tile_types,
                const ClusteredNetlist& clb_nlist,
                const AtomNetlist& atom_nlist,
                const AtomLookup& atom_lookup,
                const UserRelativeMacros& relative_macros);

    /**
     * @brief Returns the placement macro index to which the given block belongs.
     * @param iblk The unique ID of a clustered block whose placement macro is of interest.
     * @return The placement macro index that the given block is part of. A negative integer
     * in returned if the block is not part of a macro.
     */
    int get_imacro_from_iblk(ClusterBlockId iblk) const;

    /**
     * @brief Finds the head block of the macro that contains a given clustered block
     * @details Placement macro head is the base of the macro, where the locations of the other macro members can be
     * calculated using base.loc + member.offset.
     *
     * @return The Id of a clustered block that is the head of a macro that the given clustered block is part of.
     */
    ClusterBlockId macro_head(ClusterBlockId blk) const;

    /// @brief Returns a constant reference to all placement macros.
    const std::vector<t_pl_macro>& macros() const;

    /**
     * @brief Returns the placement macro associated with a macro index.
     * @param idx An index specifying a macro. get_imacro_from_iblk() can
     * be called to find out a the macro index of the placement macro a
     * clustered block is part of.
     * @return A placement macro associated with the given index.
     */
    const t_pl_macro& operator[](int idx) const;

  private:
    /**
     * @brief This array allow us to quickly find pins that could be in a direct connection.
     * @details Values stored is the index of the possible direct connection as specified in the arch file,
     * UNDEFINED (-1) is stored for pins that could not be part of a direct chain connection.
     * [0...device_ctx.num_block_types-1][0...num_pins-1]
     */
    std::vector<std::vector<int>> idirect_from_blk_pin_;

    /**
     * @brief This array stores the value DRIVER if the pin is the from_pin,
     * RECEIVER if the pin is the to_pin in the direct connection as specified in the arch file,
     * UNDEFINED (-1) is stored for pins that could not be part of a direct chain connection.
     * [0...device_ctx.num_block_types-1][0...num_pins-1]
     */
    std::vector<std::vector<e_pin_type>> direct_type_from_blk_pin_;

    /**
     * @brief Maps a blk_num to the corresponding macro index.
     * @details If the block is not part of a macro, the value UNDEFINED (-1) is stored.
     * [0...cluster_ctx.clb_nlist.blocks().size()-1]
     */
    vtr::vector_map<ClusterBlockId, int> imacro_from_iblk_;

    ///@brief Stores all the placement macros (usually carry chains).
    std::vector<t_pl_macro> pl_macros_;

  private:
    int find_all_the_macro_(const ClusteredNetlist& clb_nlist,
                            const AtomNetlist& atom_nlist,
                            const AtomLookup& atom_lookup,
                            std::vector<int>& pl_macro_idirect,
                            std::vector<int>& pl_macro_num_members,
                            std::vector<std::vector<ClusterBlockId>>& pl_macro_member_blk_num);

    /**
     * @brief Adds the relative placement macros to pl_macros_.
     *
     * Each relative placement macro contains the clusters of its groups, positioned
     * relative to the reference group's cluster (the macro head).
     *
     * If a relative placement macro overlaps an architecture-derived macro (e.g.,
     * a carry chain), the two are merged into the relative placement macro.
     *
     * An error is reported if an architecture-derived macro overlaps multiple
     * relative placement macros or if their placement offsets conflict.
     *
     * Assumes pl_macros_ initially contains only architecture-derived macros.
     */
    void append_relative_placement_macros_(const UserRelativeMacros& relative_macros,
                                           const ClusteredNetlist& clb_nlist,
                                           const AtomLookup& atom_lookup);

    void alloc_and_load_imacro_from_iblk_(const std::vector<t_pl_macro>& macros,
                                          const ClusteredNetlist& clb_nlist);

    void write_place_macros_(std::string filename,
                             const std::vector<t_pl_macro>& macros,
                             const std::vector<t_physical_tile_type>& physical_tile_types,
                             const ClusteredNetlist& clb_nlist) const;

    /** 
     * @brief Checks if a net is a direct connection, both driver and receiver should match the direclist specified in the architecture file
     * 
     *  @param clb_net The clustered net to check if it is a direct connection.
     *  @param idirect The index of the direct connection to match with the driver and receiver of the net.
     *  @param clb_nlist The clustered netlist.
     * 
     * 
     * @return True if the net is a direct connection, false otherwise.
     */
    bool is_net_direct_connection(ClusterNetId clb_net, int idirect, const ClusteredNetlist& clb_nlist);

    /**
     * @brief Allocates and loads idirect_from_blk_pin and direct_type_from_blk_pin arrays.
     *
     * @details For a bus (multiple bits) direct connection, all the pins in the bus are marked.
     * idirect_from_blk_pin vector allow us to quickly find pins that could be in a
     * direct connection. Values stored is the index of the possible direct connection
     * as specified in the arch file, OPEN (-1) is stored for pins that could not be
     * part of a direct chain connection.
     *
     * direct_type_from_blk_pin vector stores the value SOURCE if the pin is the
     * from_pin, SINK if the pin is the to_pin in the direct connection as specified in
     * the arch file, OPEN (-1) is stored for pins that could not be part of a direct
     * chain connection.
     * @param directs Contains information about all direct connections in the architecture.
     * @param physical_tile_types A list of the physical tile types on the device.
     */
    void alloc_and_load_idirect_from_blk_pin_(const std::vector<t_direct_inf>& directs,
                                              const std::vector<t_physical_tile_type>& physical_tile_types);
};

/**
 * @brief Returns true if placing the macro with its head at head_pos would split one of
 *        its direct links with a <direct_cut>.
 *
 * Every direct link of the macro (t_pl_macro::direct_links) is checked between the two
 * member locations head_pos + offset. Returns false quickly if the device has no direct cuts.
 * Member locations need not be on the grid: only their coordinates are compared to the cut lines.
 */
bool macro_spans_direct_cut(const t_pl_macro& pl_macro, const t_pl_loc& head_pos, const DeviceGrid& grid);

/**
 * @brief Returns the largest k such that the first k members of a macro can be placed together
 *        somewhere on the device, ignoring occupancy and floorplanning.
 *
 * A head position places the first k members if each of them is on the grid, at the root of a
 * tile with a sub-tile compatible with its block type, on the same die as the head (interposer
 * cuts), and if no <direct_cut> splits a direct link between two of them. Links are assumed to
 * be between consecutive members, as in macros built from a <direct>.
 *
 * @param pl_macro The macro; only its member offsets and direct links are used.
 * @param member_types The logical block type of each member, in member order.
 * @param grid The device grid.
 * @return pl_macro.members.size() if the whole macro fits somewhere, otherwise the longest
 *         placeable prefix (in members).
 */
size_t max_placeable_macro_members(const t_pl_macro& pl_macro,
                                   const std::vector<t_logical_block_type_ptr>& member_types,
                                   const DeviceGrid& grid);

/**
 * @brief Stops VPR with an error if a macro built from a <direct> cannot be placed anywhere
 *        because <direct_cut>s or interposer cuts leave no long enough span.
 *
 * Runs only on devices with direct cuts or interposer cuts, so that other devices behave as
 * before. Occupancy is not considered. Results are memoized by (direct, number of members,
 * member block types), since long designs have many identical chains.
 * The error names the macro head block, its length, the direct and the longest span available.
 */
void check_place_macros_fit_device(const PlaceMacros& place_macros,
                                   const ClusteredNetlist& clb_nlist,
                                   const DeviceGrid& grid,
                                   const std::vector<t_direct_inf>& directs);

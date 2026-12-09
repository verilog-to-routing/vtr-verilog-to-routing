#pragma once

#include <memory>
#include <string>
#include <vector>

#include "blk_loc_registry.h"
#include "compressed_grid.h"
#include "context.h"
#include "physical_types.h"
#include "vpr_types.h"
#include "vtr_assert.h"
#include "vtr_vector_map.h"

class PlaceMacros;

/**
 * @brief State relating to placement
 *
 * This should contain only data structures that describe the current placement,
 * or related placer algorithm state.
 */
struct PlacementContext : public Context {
  private:
    /**
     * Determines if blk_loc_registry_ can be accessed by calling getter methods.
     * This flag should be set to false at the beginning of the placement stage,
     * and set to true at the end of placement. This ensures that variables that
     * are subject to change during placement are kept local to the placement stage.
     */
    bool loc_vars_are_accessible_ = true;

    /**
     * @brief Stores block location information, which is subject to change during the
     * placement stage.
     */
    BlkLocRegistry blk_loc_registry_;

  public:
    ~PlacementContext(); // Out-of-line, since some members are owning pointers to forward declared types.

    /**
     * @brief Initialize the variables stored within the placement context. This
     *        must be called before performing placement, but must be called
     *        after the clusters are loaded.
     *
     *  @param directs
     *      A list of the direct connections in the architecture.
     */
    void init_placement_context(const std::vector<t_direct_inf>& directs);

    /**
     * @brief Clean variables from the placement context which are not used
     *        outside of placement.
     *
     * There are some variables that are stored in the placement context and are
     * only used in placement; while there are some that are used outside of
     * placement. This method frees up the memory of the variables used only
     * within placement.
     */
    void clean_placement_context_post_place();

    const vtr::vector_map<ClusterBlockId, t_block_loc>& block_locs() const {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_.block_locs();
    }
    vtr::vector_map<ClusterBlockId, t_block_loc>& mutable_block_locs() {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_.mutable_block_locs();
    }
    const GridBlock& grid_blocks() const {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_.grid_blocks();
    }
    GridBlock& mutable_grid_blocks() {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_.mutable_grid_blocks();
    }
    vtr::vector_map<ClusterPinId, int>& mutable_physical_pins() {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_.mutable_physical_pins();
    }
    const vtr::vector_map<ClusterPinId, int>& physical_pins() const {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_.physical_pins();
    }
    BlkLocRegistry& mutable_blk_loc_registry() {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_;
    }
    const BlkLocRegistry& blk_loc_registry() const {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        return blk_loc_registry_;
    }

    /**
     * @brief Makes blk_loc_registry_ inaccessible through the getter methods.
     *
     * This method should be called at the beginning of the placement stage to
     * guarantee that the placement stage code does not access block location variables
     * stored in the global state.
     */
    void lock_loc_vars() {
        VTR_ASSERT_SAFE(loc_vars_are_accessible_);
        loc_vars_are_accessible_ = false;
    }

    /**
     * @brief Makes blk_loc_registry_ accessible through the getter methods.
     *
     * This method should be called at the end of the placement stage to
     * make the block location information accessible for subsequent stages.
     */
    void unlock_loc_vars() {
        VTR_ASSERT_SAFE(!loc_vars_are_accessible_);
        loc_vars_are_accessible_ = true;
    }

    /**
     * @brief Collection of all the placement macros in the netlist. A placement
     *        macro is a set of clustered blocks that must be placed in a way
     *        that is compliant with relative locations specified by the macro.
     *        Macros are used during placement and are not modified after they
     *        are created.
     * This is created at the start of placement.
     */
    std::unique_ptr<PlaceMacros> place_macros;

    /**
     * @brief Compressed grid space for each block type
     *
     * Used to efficiently find logically 'adjacent' blocks of the same
     * block type even though the may be physically far apart
     * Indexed with logical block type index: [0...num_logical_block_types-1] -> logical block compressed grid
     */
    t_compressed_block_grids compressed_block_grids;

    /**
     * @brief SHA256 digest of the .place file
     *
     * Used for unique identification and consistency checking
     */
    std::string placement_id;

    /**
     * Use during placement to print extra debug information. It is set to true based on the number assigned to
     * placer_debug_net or placer_debug_block parameters in the command line.
     */
    bool f_placer_debug = false;
};

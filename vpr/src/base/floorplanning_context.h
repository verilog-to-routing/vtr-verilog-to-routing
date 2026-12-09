#pragma once

#include <vector>

#include "clustered_netlist_fwd.h"
#include "context.h"
#include "partition_region.h"
#include "user_place_constraints.h"
#include "user_relative_macros.h"
#include "vtr_vector.h"

class PlaceMacros;

/**
 * @brief State relating to VPR's floorplanning constraints
 *
 * This should contain only data structures related to constraining blocks
 * to certain regions on the chip.
 */
struct FloorplanningContext : public Context {
    /**
     * @brief Update the floorplanning constraints after a clustering has been
     *        created.
     *
     * After clustering, the constraints of contained atoms are used to compute
     * the constraints of clusters.
     *
     * This must be called before using the cluster_constraints.
     */
    void update_floorplanning_context_post_pack();

    /**
     * @brief Update the floorplanning constraints before placement.
     *
     * Placement groups clusters together into macros which must be placed
     * together. This imposes more constraints onto the clusters which needs to
     * be updated.
     *
     * This must be called before placement, but after the placement context is
     * initialized.
     *
     *  @param place_macros
     *      Macros of clusters which must be placed together. Initialized in the
     *      placement context.
     */
    void update_floorplanning_context_pre_place(const PlaceMacros& place_macros);

    /**
     * @brief Clean the floorplanning constraints after placement.
     *
     * After placement, many of the variables in this class will no longer be
     * used (since the placement is no longer changing, the constraints are no
     * longer needed). This method will free up the memory used by this class.
     */
    void clean_floorplanning_context_post_place();

    /**
     * @brief Stores groups of constrained atoms, areas where the atoms are constrained to
     *
     * Provides all information needed about floorplanning constraints, including
     * which atoms are constrained and the regions they are constrained to.
     *
     * The constraints are input into vpr and do not change.
     */
    UserPlaceConstraints constraints;

    /**
     * @brief Stores user-defined relative placement macros.
     *
     * The relative macros are input into vpr and do not change.
     */
    UserRelativeMacros relative_macros;

    /**
     * @brief Constraints for each cluster
     *
     * Each cluster will have a PartitionRegion specifying its regions constraints
     * according to the constrained atoms packed into it. This structure allows the floorplanning
     * constraints for a given cluster to be found easily given its ClusterBlockId.
     *
     * The constraints on each cluster are computed during the clustering process and can change.
     */
    vtr::vector<ClusterBlockId, PartitionRegion> cluster_constraints;

    /**
     * @brief Floorplanning constraints in the compressed grid coordinate system.
     *
     * Indexing -->  [0..grid.num_layers-1][0..numClusters-1]
     *
     * Each clustered block has a logical type with a corresponding compressed grid.
     * Compressed floorplanning constraints are calculated by translating the grid locations
     * of floorplanning regions to compressed grid locations. To ensure regions do not enlarge:
     * - The bottom left corner is rounded up to the nearest compressed location.
     * - The top right corner is rounded down to the nearest compressed location.
     *
     * When the floorplanning constraint spans across multiple layers, a compressed
     * constraints is created for each a layer that the original constraint includes.
     * This is because blocks of the same type might have different (x, y) locations
     * in different layers, and as result, their compressed locations in each layer
     * may correspond to a different physical (x, y) location.
     *
     */
    std::vector<vtr::vector<ClusterBlockId, PartitionRegion>> compressed_cluster_constraints;
};

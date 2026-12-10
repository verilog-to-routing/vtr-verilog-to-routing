#pragma once
/**
 * @file
 * @author  Athavan Balakumar
 * @date    May 2026
 * @brief   Defines a windowed bipartite matching based detailed placer approach
 */

#include "detailed_placer.h"
#include "net_cost_handler.h"
#include "placer_state.h"
#include "vtr_random.h"

/**
 * @brief Detailed placer that optimizes legalized placements using local bipartite matching.
 *
 * This placer aims to partition the placement into local windows, then use bipartite
 * matching in each window to improve placement quality (Currently under development).
 */

class WindowedBiMatchingDetailedPlacer : public DetailedPlacer {
  public:
    WindowedBiMatchingDetailedPlacer(const BlkLocRegistry& curr_clustered_placement,
                                     const t_placer_opts& placer_opts);

    void optimize_placement() final;

  private:
    PlacerState placer_state_;
    NetCostHandler net_cost_handler_;
    /// @brief Side length of window size that is swept across compressed grid
    static constexpr int window_size_ = 2;
    /// @brief Maximum number of permutations that are explored per window
    static constexpr size_t max_perms_ = 524288;
    /// @brief RNG used to shuffle window starting permutation, seed is an argument
    vtr::RngContainer rng_;
    /// @brief Device layer processed by placer, forced to 0 temporarily
    int placement_layer_ = 0;

    /**
     * @brief Permutes within a window up to the max_perms, keeps perm with lowest cost
     */
    bool exhaustive_window(BlkLocRegistry& blk_loc_registry,
                           const std::vector<ClusterBlockId>& blocks,
                           const std::vector<t_pl_loc>& locs);
};

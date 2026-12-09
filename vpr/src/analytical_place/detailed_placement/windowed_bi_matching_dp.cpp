/**
 * @file
 * @author  Athavan Balakumar
 * @date    May 2026
 * @brief   Implementation of the Windowed Bipartite Matching Detailed Placer.
 *
 * Current limitations:
 * - only 1x1 tiles are supported
 * - IO blocks not optimized
 * - blocks in placement macros skipped
 * - empty sub-tiles not utilized
 * - only layer 0 processed
 * - only bounding-box cost considered, no timing
 */

#include "windowed_bi_matching_dp.h"
#include "blk_loc_registry.h"
#include "clustered_netlist.h"
#include "device_grid.h"
#include "globals.h"
#include "move_transactions.h"
#include "place_and_route.h"
#include "physical_types_util.h"
#include "vtr_assert.h"
#include "vtr_log.h"
#include "vtr_time.h"
#include "verify_placement.h"
#include "place_constraints.h"
#include "compressed_grid.h"
#include "place_macro.h"
#include <algorithm>
#include <unordered_set>

/**
 * @brief Square window in compressed grid
 */
struct WindowShape {
    int start_cx;
    int start_cy;
    int size;
    int layer_num;
};

/**
 * @brief Movable blocks in a window, with locs[i] being the current location of blocks[i]
 */
struct WindowBlocks {
    std::vector<ClusterBlockId> blocks;
    std::vector<t_pl_loc> locs;
};

/**
 * @brief Creates a placement location from grid coordinates.
 */
static t_pl_loc make_pl_loc(int x, int y, int sub_tile, int layer);

/**
 * @brief Returns true if target placement location can legally hold the block.
 */
static bool location_can_hold_block(t_pl_loc loc,
                                    ClusterBlockId block_id,
                                    const DeviceGrid& grid,
                                    const ClusteredNetlist& clb_nlist) {

    t_physical_tile_loc physical_loc{loc.x, loc.y, loc.layer};
    VTR_ASSERT_SAFE_MSG(grid.is_valid_tile_loc(physical_loc), "Cannot check location of a tile off the grid");

    t_physical_tile_type_ptr physical_type = grid.get_physical_type(physical_loc);

    VTR_ASSERT_MSG(physical_type != nullptr, "No physical tile type at location");
    VTR_ASSERT_MSG(!physical_type->is_empty(), "Location is an empty tile");
    VTR_ASSERT_MSG(grid.is_root_location(physical_loc), "Location is not the root of its tile");

    // TODO: Relax temporary 1x1 restriction after adding support for
    // multi-tile physical types

    VTR_ASSERT_MSG(physical_type->width == 1 && physical_type->height == 1,
                   "Only 1x1 tiles currently supported");
    VTR_ASSERT_MSG(loc.sub_tile >= 0 && loc.sub_tile < physical_type->capacity,
                   "Subtile index out of range");

    t_logical_block_type_ptr logical_type = clb_nlist.block_type(block_id);

    return is_sub_tile_compatible(physical_type, logical_type, loc.sub_tile);
}

/**
 * @brief Returns true if block belongs to a placement macro.
 */
static bool block_is_in_placement_macro(ClusterBlockId block_id) {
    const std::unique_ptr<PlaceMacros>& place_macros_ptr = g_vpr_ctx.placement().place_macros;
    VTR_ASSERT_MSG(place_macros_ptr != nullptr, "Placement macros are not built");

    return place_macros_ptr->get_imacro_from_iblk(block_id) != UNDEFINED;
}

/**
 * @brief Collects the moveable blocks of one logical type inside a window
 */
static WindowBlocks collect_window_blocks_of_type(const WindowShape& window,
                                                  t_logical_block_type_ptr logical_type,
                                                  const t_compressed_block_grid& compressed_grid,
                                                  const DeviceGrid& grid,
                                                  const GridBlock& grid_blocks,
                                                  const ClusteredNetlist& clb_nlist) {
    WindowBlocks window_blocks;

    // each of the compressed grid columns
    for (int cx = window.start_cx; cx < window.start_cx + window.size; cx++) {
        const auto& column_block_map =
            compressed_grid.get_column_block_map(cx, window.layer_num);

        // jumping right to the rows inside the window
        auto row_begin = column_block_map.lower_bound(window.start_cy);
        auto row_end = column_block_map.upper_bound(window.start_cy + window.size - 1);

        for (auto row_iter = row_begin; row_iter != row_end; row_iter++) {
            const t_physical_tile_loc& physical_loc = row_iter->second;
            t_physical_tile_type_ptr physical_type = grid.get_physical_type(physical_loc);
            // Compressed grid should only have real, non-empty tiles
            VTR_ASSERT_MSG(physical_type != nullptr && !physical_type->is_empty(),
                           "Compressed grid location is not a real tile");

            // Collect blocks in each sub-tile that can hold the logical type
            for (int sub_tile = 0; sub_tile < physical_type->capacity; sub_tile++) {
                if (!is_sub_tile_compatible(physical_type, logical_type, sub_tile)) {
                    continue;
                }

                t_pl_loc loc = make_pl_loc(physical_loc.x, physical_loc.y, sub_tile, physical_loc.layer_num);
                ClusterBlockId block_id = grid_blocks.block_at_location(loc);
                // TODO: empty sub-tiles are not considered yet
                if (block_id == ClusterBlockId::INVALID()) {
                    continue;
                }
                // subtile holds different block type
                if (clb_nlist.block_type(block_id) != logical_type) {
                    continue;
                }
                // TODO: macros not supported yet
                if (block_is_in_placement_macro(block_id)) {
                    continue;
                }

                // Only fails if the tile breaks an assumption this placer relies on (e.g. not 1x1).
                VTR_ASSERT_MSG(location_can_hold_block(loc, block_id, grid, clb_nlist),
                               "Block's current location cannot hold it");

                window_blocks.blocks.push_back(block_id);
                window_blocks.locs.push_back(loc);
            }
        }
    }
    return window_blocks;
}

WindowedBiMatchingDetailedPlacer::WindowedBiMatchingDetailedPlacer(
    const BlkLocRegistry& curr_clustered_placement,
    const t_placer_opts& placer_opts)
    : placer_state_(/*placement_is_timing_driven=*/false, /*placement_uses_setup_slacks=*/false)
    , net_cost_handler_(placer_state_,
                        e_place_algorithm::BOUNDING_BOX_PLACE,
                        placer_opts.congestion_chan_util_threshold)
    , rng_(placer_opts.seed) {
    BlkLocRegistry& blk_loc_registry = placer_state_.mutable_blk_loc_registry();
    blk_loc_registry = curr_clustered_placement;

    const ClusteredNetlist& clb_nlist = g_vpr_ctx.clustering().clb_nlist;
    for (ClusterBlockId block_id : clb_nlist.blocks()) {
        blk_loc_registry.place_sync_external_block_connections(block_id);
    }
    // PlacerState is not timing driven for now because timing cost updates are not needed
    (void)net_cost_handler_.comp_bb_cong_cost(e_cost_methods::NORMAL);
}

static t_pl_loc make_pl_loc(int x, int y, int sub_tile, int layer) {
    t_pl_loc loc;
    loc.x = x;
    loc.y = y;
    loc.sub_tile = sub_tile;
    loc.layer = layer;
    return loc;
}

/**
 * @brief Returns min(max_perms, num_blocks!)
 *
 * Factorial built one factor at a time until it reaches max_perms
 */
static size_t num_perms_to_explore(size_t num_blocks, size_t max_perms) {
    size_t num_perms = 1;
    for (size_t i = 2; i <= num_blocks; i++) {
        num_perms *= i;
        if (num_perms >= max_perms) {
            return max_perms;
        }
    }
    return num_perms;
}

bool WindowedBiMatchingDetailedPlacer::exhaustive_window(
    BlkLocRegistry& blk_loc_registry,
    const std::vector<ClusterBlockId>& blocks,
    const std::vector<t_pl_loc>& locs) {

    //TODO: once empty locations are considered, windows with just 1 block could still be improved
    VTR_ASSERT_MSG(blocks.size() > 1, "exhaustive window needs more than 1 blocks");

    VTR_ASSERT_MSG(blocks.size() == locs.size(), "each block in window needs exactly 1 location");

    // permutation vector to ID blocks. starting off with {0, 1, 2, ..., N-1}
    std::vector<size_t> perm(blocks.size());
    for (size_t i = 0; i < perm.size(); i++) {
        perm[i] = i;
    }

    // starting off with current placement as baseline to beat
    std::vector<size_t> best_perm = perm;
    // 0 = keep current placement
    double best_cost_change = 0.0;

    // making initial permutation a random one
    vtr::shuffle(perm.begin(), perm.end(), rng_);

    const size_t num_perms = num_perms_to_explore(blocks.size(), max_perms_);

    t_pl_blocks_to_be_moved blocks_affected(blocks.size());

    // For up to num_perms iterations, each iteration is temporarily applied and
    // its cost is evaluated against the original placement.
    // Only the best candidate is committed (after the loop) to avoid the expense of committing
    for (size_t i = 0; i < num_perms; i++) {
        // Propose moving blocks[j] to locs[perm[j]]
        bool valid_perm = true;
        for (size_t j = 0; j < blocks.size(); j++) {
            e_block_move_result result =
                blocks_affected.record_block_move(blocks[j],
                                                  locs[perm[j]],
                                                  blk_loc_registry);
            if (result != e_block_move_result::VALID) {
                valid_perm = false;
                break;
            }
        }

        if (valid_perm) {
            // TODO: support floorplan constraints
            VTR_ASSERT_MSG(floorplan_legal(blocks_affected),
                           "Windowed BiMatching DP does not support floorplan constraints");
            // Temporarily apply move, evaluate change
            blk_loc_registry.apply_move_blocks(blocks_affected);

            t_net_cost_terms cost_terms_delta;
            double timing_delta_cost = 0.;
            net_cost_handler_.find_affected_nets_and_update_costs(nullptr,
                                                                  nullptr,
                                                                  blocks_affected,
                                                                  cost_terms_delta,
                                                                  timing_delta_cost);

            // keep track of best permutation
            if (cost_terms_delta.bb_cost < best_cost_change) {
                best_cost_change = cost_terms_delta.bb_cost;
                best_perm = perm;
            }

            // Undo temporary move
            net_cost_handler_.reset_move_nets();
            blk_loc_registry.revert_move_blocks(blocks_affected);
        }

        blocks_affected.clear_move_blocks();

        // find next permutation (on ID vector). std::next_permutation will wrap around after reaching last permutation
        std::next_permutation(perm.begin(), perm.end());
    }

    // Returning if no permutation beat initial placement
    if (best_cost_change >= 0.0) {
        return false;
    }
    // Applying best permutation otherwise
    for (size_t i = 0; i < blocks.size(); i++) {
        e_block_move_result result = blocks_affected.record_block_move(blocks[i],
                                                                       locs[best_perm[i]],
                                                                       blk_loc_registry);
        VTR_ASSERT_MSG(result == e_block_move_result::VALID,
                       "Best permutation no longer valid when reapplied");
    }
    blk_loc_registry.apply_move_blocks(blocks_affected);

    // Recomputing net costs and updating net_cost_handler_
    t_net_cost_terms cost_terms_delta;
    double timing_delta_cost = 0.;
    net_cost_handler_.find_affected_nets_and_update_costs(nullptr,
                                                          nullptr,
                                                          blocks_affected,
                                                          cost_terms_delta,
                                                          timing_delta_cost);

    net_cost_handler_.update_move_nets();
    blk_loc_registry.commit_move_blocks(blocks_affected);
    blocks_affected.clear_move_blocks();

    // Return true if a better placement than the initial is found
    return true;
}

void WindowedBiMatchingDetailedPlacer::optimize_placement() {
    vtr::ScopedStartFinishTimer timer("Windowed Bipartite Matching Detailed Placer");
    VTR_LOG("Running Windowed Bipartite Matching detailed placer.\n");

    g_vpr_ctx.mutable_placement().lock_loc_vars();

    BlkLocRegistry& blk_loc_registry =
        placer_state_.mutable_blk_loc_registry();

    const DeviceGrid& grid = g_vpr_ctx.device().grid;
    const double initial_vpr_bb_cost =
        net_cost_handler_.comp_bb_cong_cost(e_cost_methods::NORMAL).first.bb_cost;
    const double initial_bb_wirelength_estimate =
        net_cost_handler_.get_total_wirelength_estimate();

    int num_improved_windows = 0;

    const ClusteredNetlist& clb_nlist = g_vpr_ctx.clustering().clb_nlist;
    const auto& compressed_block_grids = g_vpr_ctx.placement().compressed_block_grids;

    const GridBlock& grid_blocks = blk_loc_registry.grid_blocks();

    // Indices of logical block types present in netlist
    std::unordered_set<int> seen_logical_type_indices;

    for (ClusterBlockId block_id : clb_nlist.blocks()) {
        seen_logical_type_indices.insert(clb_nlist.block_type(block_id)->index);
    }
    const std::vector<t_logical_block_type>& logical_block_types = g_vpr_ctx.device().logical_block_types;

    int num_windows_seen = 0;
    int num_windows_with_blocks = 0;

    // doing the actual window sweep
    for (const t_logical_block_type& logical_block_type : logical_block_types) {

        if (seen_logical_type_indices.count(logical_block_type.index) == 0) {
            continue;
        }
        t_logical_block_type_ptr logical_type = &logical_block_type;

        // TODO: do not optimize for IO yet
        if (logical_type->is_io()) {
            continue;
        }
        const t_compressed_block_grid& compressed_grid =
            compressed_block_grids[logical_type->index];

        const int layer_num = placement_layer_;

        const int num_columns =
            static_cast<int>(compressed_grid.get_num_columns(layer_num));
        const int num_rows =
            static_cast<int>(compressed_grid.get_num_rows(layer_num));

        // TODO: Currently skipping types whose compressed grid is smaller than the window
        if (num_columns < window_size_ || num_rows < window_size_) {
            continue;
        }

        // sliding window
        for (int start_cx = 0; start_cx + window_size_ <= num_columns; start_cx++) {
            for (int start_cy = 0; start_cy + window_size_ <= num_rows; start_cy++) {
                num_windows_seen++;

                WindowShape window{start_cx, start_cy, window_size_, layer_num};
                WindowBlocks window_blocks = collect_window_blocks_of_type(window,
                                                                           logical_type,
                                                                           compressed_grid,
                                                                           grid,
                                                                           grid_blocks,
                                                                           clb_nlist);

                //TODO: once empty locations are considered, windows with just 1 block could still be improved
                if (window_blocks.blocks.size() <= 1) {
                    continue;
                }

                num_windows_with_blocks++;

                if (exhaustive_window(blk_loc_registry, window_blocks.blocks, window_blocks.locs)) {
                    num_improved_windows++;
                }
            }
        }
    }

    const double final_vpr_bb_cost =
        net_cost_handler_.comp_bb_cong_cost(e_cost_methods::NORMAL).first.bb_cost;
    const double final_bb_wirelength_estimate =
        net_cost_handler_.get_total_wirelength_estimate();

    auto& placement_ctx = g_vpr_ctx.mutable_placement();
    placement_ctx.unlock_loc_vars();
    placement_ctx.mutable_blk_loc_registry() = placer_state_.blk_loc_registry();
    if (num_improved_windows > 0) {
        post_place_sync();
    }
    // Verify that the placement remains valid after the detailed-placement swaps.
    unsigned num_placement_errors = verify_placement(g_vpr_ctx);
    if (num_placement_errors == 0) {
        VTR_LOG("Completed placement consistency check successfully.\n");
    } else {
        VPR_ERROR(VPR_ERROR_PLACE,
                  "Completed placement consistency check, %u errors found.\n"
                  "Aborting program.\n",
                  num_placement_errors);
    }
    VTR_LOG("Windowed BiMatching DP stats\n");

    VTR_LOG("--Windows seen: %d\n", num_windows_seen);
    VTR_LOG("--Windows with 2 or more blocks: %d\n", num_windows_with_blocks);
    VTR_LOG("--Windows improved: %d\n", num_improved_windows);

    VTR_LOG("--Initial VPR BB cost: %g\n",
            initial_vpr_bb_cost);
    VTR_LOG("--Final VPR BB cost: %g\n",
            final_vpr_bb_cost);
    VTR_LOG("--VPR BB cost delta: %g\n",
            final_vpr_bb_cost - initial_vpr_bb_cost);

    VTR_LOG("--Initial wirelength estimate: %g\n",
            initial_bb_wirelength_estimate);
    VTR_LOG("--Final wirelength estimate: %g\n",
            final_bb_wirelength_estimate);
    VTR_LOG("--Wirelength estimate delta: %g\n",
            final_bb_wirelength_estimate - initial_bb_wirelength_estimate);
}

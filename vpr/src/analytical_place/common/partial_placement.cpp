/**
 * @file
 * @author  Alex Singer
 * @date    September 2024
 * @brief   The definitions of the PartialPlacement methods
 */

#include "partial_placement.h"
#include <cmath>
#include <cstddef>
#include <limits>
#include "ap_netlist.h"
#include "atom_netlist.h"
#include "flat_placement_types.h"
#include "globals.h"
#include "atom_context.h"
#include "prepack.h"

double PartialPlacement::get_hpwl(const APNetlist& netlist) const {
    double hpwl = 0.0;
    for (APNetId net_id : netlist.nets()) {
        if (netlist.net_is_ignored(net_id))
            continue;
        double min_x = std::numeric_limits<double>::max();
        double max_x = std::numeric_limits<double>::lowest();
        double min_y = std::numeric_limits<double>::max();
        double max_y = std::numeric_limits<double>::lowest();
        double min_z = std::numeric_limits<double>::max();
        double max_z = std::numeric_limits<double>::lowest();
        for (APPinId pin_id : netlist.net_pins(net_id)) {
            APBlockId blk_id = netlist.pin_block(pin_id);
            min_x = std::min(min_x, block_x_locs[blk_id]);
            max_x = std::max(max_x, block_x_locs[blk_id]);
            min_y = std::min(min_y, block_y_locs[blk_id]);
            max_y = std::max(max_y, block_y_locs[blk_id]);
            min_z = std::min(min_z, block_layer_nums[blk_id]);
            max_z = std::max(max_z, block_layer_nums[blk_id]);
        }
        // TODO: In the placer, the x and y dimensions are multiplied by cost
        //       factors based on the channel width. Should somehow bring these
        //       in here.
        //       Vaughn thinks these may make sense in the objective HPWL, but
        //       not the in the estimated post-placement wirelength.
        VTR_ASSERT_SAFE(max_x >= min_x && max_y >= min_y && max_z >= min_z);
        // TODO: Should dz be added here? Or should we add a penalty?
        hpwl += max_x - min_x + max_y - min_y + max_z - min_z;
    }
    return hpwl;
}

bool PartialPlacement::verify_locs(const APNetlist& netlist,
                                   size_t grid_width,
                                   size_t grid_height) const {
    // Make sure all of the loc values are there.
    if (block_x_locs.size() != netlist.blocks().size())
        return false;
    if (block_y_locs.size() != netlist.blocks().size())
        return false;
    // Make sure all locs are on the device and fixed locs are correct
    for (APBlockId blk_id : netlist.blocks()) {
        double x_pos = block_x_locs[blk_id];
        double y_pos = block_y_locs[blk_id];
        if (std::isnan(x_pos) || x_pos < 0.0 || x_pos >= grid_width)
            return false;
        if (std::isnan(y_pos) || y_pos < 0.0 || y_pos >= grid_height)
            return false;
        if (netlist.block_mobility(blk_id) == APBlockMobility::FIXED) {
            const APFixedBlockLoc& fixed_loc = netlist.block_loc(blk_id);
            if (g_vpr_ctx.atom().flat_placement_info().valid) {
                // Flat placement files use the anchor positions of blocks, so to match the
                // internal global placer of VTR we add 0.5 here to move the flat placement
                // locations to the center of (at least 1x1) tiles.
                // TODO: This should be handled more explicitly.
                x_pos += 0.5f;
                y_pos += 0.5f;
            }
            if (fixed_loc.x != -1 && x_pos != fixed_loc.x)
                return false;
            if (fixed_loc.y != -1 && y_pos != fixed_loc.y)
                return false;
        }
    }
    // If all previous checks passed, return true
    return true;
}

bool PartialPlacement::verify_layer_nums(const APNetlist& netlist,
                                         size_t grid_num_layers) const {
    // Make sure all of the layer nums are there
    if (block_layer_nums.size() != netlist.blocks().size())
        return false;
    // Make sure all layer_nums are on the device and fixed locs are correct.
    for (APBlockId blk_id : netlist.blocks()) {
        double layer_num = block_layer_nums[blk_id];
        if (std::isnan(layer_num) || layer_num < 0.0 || layer_num >= static_cast<double>(grid_num_layers))
            return false;
        if (netlist.block_mobility(blk_id) == APBlockMobility::FIXED) {
            const APFixedBlockLoc& fixed_loc = netlist.block_loc(blk_id);
            if (fixed_loc.layer_num != -1 && layer_num != fixed_loc.layer_num)
                return false;
        }
    }
    // If all previous checks passed, return true
    return true;
}

bool PartialPlacement::verify_sub_tiles(const APNetlist& netlist) const {
    // Make sure all of the sub tiles are there
    if (block_sub_tiles.size() != netlist.blocks().size())
        return false;
    // For now, we do not really do much with the sub_tile information. Ideally
    // we should check that all blocks have a sub_tile that actually exists
    // (a tile actually has a sub_tile of that idx); however, this may be
    // challenging to enforce. For now, just ensure that the number is
    // non-negative (implying a choice was made).
    for (APBlockId blk_id : netlist.blocks()) {
        int sub_tile = block_sub_tiles[blk_id];
        if (sub_tile < 0)
            return false;
        if (netlist.block_mobility(blk_id) == APBlockMobility::FIXED) {
            const APFixedBlockLoc& fixed_loc = netlist.block_loc(blk_id);
            if (fixed_loc.sub_tile != -1 && sub_tile != fixed_loc.sub_tile)
                return false;
        }
    }
    // If all previous checks passed, return true
    return true;
}

bool PartialPlacement::verify(const APNetlist& netlist,
                              size_t grid_width,
                              size_t grid_height,
                              size_t grid_num_layers) const {
    // Check that all the other verify methods passed.
    if (!verify_locs(netlist, grid_width, grid_height))
        return false;
    if (!verify_layer_nums(netlist, grid_num_layers))
        return false;
    if (!verify_sub_tiles(netlist))
        return false;
    // If all other verify methods passed, then the placement is valid.
    return true;
}

FlatPlacementInfo convert_partial_to_flat_placement(const PartialPlacement& p_placement,
                                                    const APNetlist& ap_netlist,
                                                    const Prepacker& prepacker,
                                                    const AtomNetlist& atom_netlist) {
    FlatPlacementInfo flat_placement_info(atom_netlist);
    for (APBlockId ap_blk_id : ap_netlist.blocks()) {
        for (PackMoleculeId mol_id : ap_netlist.block_molecules(ap_blk_id)) {
            const t_pack_molecule& mol = prepacker.get_molecule(mol_id);
            for (AtomBlockId atom_blk_id : mol.atom_block_ids) {
                if (!atom_blk_id.is_valid())
                    continue;
                flat_placement_info.blk_x_pos[atom_blk_id] = p_placement.block_x_locs[ap_blk_id];
                flat_placement_info.blk_y_pos[atom_blk_id] = p_placement.block_y_locs[ap_blk_id];
                flat_placement_info.blk_layer[atom_blk_id] = p_placement.block_layer_nums[ap_blk_id];
                flat_placement_info.blk_sub_tile[atom_blk_id] = p_placement.block_sub_tiles[ap_blk_id];
            }
        }
    }
    return flat_placement_info;
}

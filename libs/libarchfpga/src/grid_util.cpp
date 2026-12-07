#include "grid_util.h"

#include <algorithm>

#include "device_grid.h"
#include "physical_types.h"
#include "vtr_expr_eval.h"
#include "arch_error.h"
#include "arch_util.h"

int adjust_interposer_cut_location(const DeviceGrid& grid,
                                   int layer,
                                   e_interposer_cut_type dim,
                                   const std::string& formula_str,
                                   vtr::FormulaParser& p,
                                   vtr::t_formula_data& formula_data,
                                   bool print_warning) {
    // Cuts must not go through tiles. If formula position doesn't satisfy this, try base +/-1, +/-2, ...

    const size_t grid_width = grid.width();
    const size_t grid_height = grid.height();
    formula_data.clear();
    formula_data.set_var_value("W", grid_width);
    formula_data.set_var_value("H", grid_height);
    const int base_cut_loc = p.parse_formula(formula_str, formula_data);

    const int grid_w = grid.width();
    const int grid_h = grid.height();

    auto cut_has_no_blocks = [&grid, layer, grid_w, grid_h](e_interposer_cut_type d, int loc) {
        if (d == e_interposer_cut_type::VERT) {
            const int right_col = loc + 1;
            if (right_col < 0 || right_col >= grid_w) return false;
            for (int y = 0; y < grid_h; y++) {
                if (grid.get_width_offset({right_col, y, layer}) != 0)
                    return false;
            }
            return true;
        } else {
            VTR_ASSERT(d == e_interposer_cut_type::HORZ);
            const int row_above = loc + 1;
            if (row_above < 0 || row_above >= grid_h) return false;
            for (int x = 0; x < grid_w; x++) {
                if (grid.get_height_offset({x, row_above, layer}) != 0)
                    return false;
            }
            return true;
        }
    };

    int cut_loc = base_cut_loc;
    if (!cut_has_no_blocks(dim, base_cut_loc)) {
        for (int offset = 1;; offset++) {
            int try_pos_plus = base_cut_loc + offset;
            int try_pos_minus = base_cut_loc - offset;

            bool plus_ok = cut_has_no_blocks(dim, try_pos_plus);
            if (plus_ok) {
                cut_loc = try_pos_plus;
                break;
            }

            bool minus_ok = cut_has_no_blocks(dim, try_pos_minus);
            if (minus_ok) {
                cut_loc = try_pos_minus;
                break;
            }
            int max_offset = (dim == e_interposer_cut_type::VERT) ? grid_w : grid_h;
            VTR_ASSERT(offset <= max_offset);
        }
    }

    if (print_warning && cut_loc != base_cut_loc) {
        VTR_LOG_WARN(
            "Interposer cut moved to avoid cutting through block: W=%zu H=%zu formula='%s' evaluated to %d, resolved to %d (%s)\n",
            grid_width, grid_height, formula_str.c_str(), base_cut_loc, cut_loc,
            dim == e_interposer_cut_type::VERT ? "VERT" : "HORZ");
    }

    return cut_loc;
}

std::pair<std::vector<std::vector<int>>, std::vector<std::vector<int>>>
resolve_interposer_cut_locations(const DeviceGrid& grid,
                                 const t_grid_def& grid_def,
                                 vtr::FormulaParser& p) {
    const size_t num_layers = grid_def.layers.size();
    vtr::t_formula_data formula_data;

    std::vector<std::vector<int>> horizontal(num_layers);
    std::vector<std::vector<int>> vertical(num_layers);

    for (size_t layer = 0; layer < num_layers; layer++) {
        const t_layer_def& layer_def = grid_def.layers[layer];

        for (const t_interposer_cut_inf& cut_inf : layer_def.interposer_cuts) {
            const bool print_warning = grid_def.grid_type != e_grid_def_type::AUTO;
            const int cut_loc = adjust_interposer_cut_location(
                grid, layer, cut_inf.dim, cut_inf.loc, p, formula_data, print_warning);

            if (cut_inf.dim == e_interposer_cut_type::VERT) {
                vertical[layer].push_back(cut_loc);
            } else {
                VTR_ASSERT(cut_inf.dim == e_interposer_cut_type::HORZ);
                horizontal[layer].push_back(cut_loc);
            }
        }

        std::ranges::sort(horizontal[layer]);
        std::ranges::sort(vertical[layer]);
    }
    return {std::move(horizontal), std::move(vertical)};
}

std::vector<DirectCutLines> resolve_direct_cut_locations(const DeviceGrid& grid,
                                                         const t_grid_def& grid_def,
                                                         vtr::FormulaParser& p) {
    const size_t num_layers = grid_def.layers.size();
    const int grid_w = grid.width();
    const int grid_h = grid.height();

    vtr::t_formula_data formula_data;
    formula_data.set_var_value("W", grid_w);
    formula_data.set_var_value("H", grid_h);

    std::vector<DirectCutLines> direct_cuts;

    for (size_t layer = 0; layer < num_layers; layer++) {
        for (const t_direct_cut_inf& cut_inf : grid_def.layers[layer].direct_cuts) {
            VTR_ASSERT_MSG(cut_inf.direct_indices.size() == cut_inf.direct_names.size(),
                           "Direct cut names must be resolved to direct indices before the grid is built");

            const bool is_vert = (cut_inf.dim == e_interposer_cut_type::VERT);
            // Size of the device across the cut line (where the line is) and along it
            const int perpendicular_size = is_vert ? grid_w : grid_h;
            const int along_size = is_vert ? grid_h : grid_w;
            const char* axis = is_vert ? "x" : "y";

            // A cut at c lies between rows/columns c and c + 1. A negative position is always an
            // error. A position past the far edge (c > W-2 or H-2) gives no line: an auto-sized
            // device may simply be smaller than the cut period. Fixed layouts are bounds-checked
            // when the architecture is read.
            const int first_loc = p.parse_formula(cut_inf.loc, formula_data);
            if (first_loc < 0) {
                archfpga_throw(get_arch_file_name(), cut_inf.line,
                               "<direct_cut> %s='%s' evaluates to %d on device '%s' (%dx%d); it must not be negative.",
                               axis, cut_inf.loc.c_str(), first_loc, grid.name().c_str(), grid_w, grid_h);
            }

            int repeat = 0;
            if (!cut_inf.repeat.empty()) {
                repeat = p.parse_formula(cut_inf.repeat, formula_data);
                if (repeat <= 0) {
                    archfpga_throw(get_arch_file_name(), cut_inf.line,
                                   "The `repeat` attribute of a <direct_cut> must be positive (got %d).", repeat);
                }
            }

            t_direct_cut_along_range along;
            along.start = p.parse_formula(cut_inf.along_start, formula_data);
            along.end = p.parse_formula(cut_inf.along_end, formula_data);
            if (!cut_inf.along_repeat.empty()) {
                along.repeat = p.parse_formula(cut_inf.along_repeat, formula_data);
                if (along.repeat <= 0) {
                    archfpga_throw(get_arch_file_name(), cut_inf.line,
                                   "The `along_repeat` attribute of a <direct_cut> must be positive (got %d).", along.repeat);
                }
            }

            for (int loc = first_loc; loc <= perpendicular_size - 2; loc += repeat) {
                // The line must not pass through a tile larger than 1x1 where it applies. Unlike
                // interposer cuts, direct cuts are not moved: the architecture places them exactly.
                for (int along_pos = 0; along_pos < along_size; along_pos++) {
                    if (!along.contains(along_pos)) {
                        continue;
                    }
                    // The row above (column right of) the line must start a new tile
                    t_physical_tile_loc beyond_loc = is_vert ? t_physical_tile_loc(loc + 1, along_pos, layer)
                                                             : t_physical_tile_loc(along_pos, loc + 1, layer);
                    const int offset = is_vert ? grid.get_width_offset(beyond_loc) : grid.get_height_offset(beyond_loc);
                    if (offset != 0) {
                        archfpga_throw(get_arch_file_name(), cut_inf.line,
                                       "<direct_cut> line at %s=%d on device '%s' passes through tile '%s' at (x=%d, y=%d, layer=%zu). "
                                       "Direct cuts must lie on tile boundaries; they are not moved automatically.",
                                       axis, loc, grid.name().c_str(), grid.get_physical_type(beyond_loc)->name.c_str(),
                                       beyond_loc.x - grid.get_width_offset(beyond_loc),
                                       beyond_loc.y - grid.get_height_offset(beyond_loc), layer);
                    }
                }

                for (int direct_idx : cut_inf.direct_indices) {
                    VTR_ASSERT(direct_idx >= 0);
                    if (direct_idx >= static_cast<int>(direct_cuts.size())) {
                        direct_cuts.resize(direct_idx + 1, DirectCutLines(num_layers));
                    }
                    direct_cuts[direct_idx].add_line(layer, cut_inf.dim, t_direct_cut_line{loc, along});
                }

                // Without repeat, the cut is a single line
                if (repeat == 0) {
                    break;
                }
            }
        }
    }

    for (DirectCutLines& lines : direct_cuts) {
        lines.sort_lines();
    }
    return direct_cuts;
}

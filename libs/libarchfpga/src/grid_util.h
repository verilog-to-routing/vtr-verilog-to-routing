#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "vtr_assert.h"
#include "vtr_ndmatrix.h"
#include "interposer_types.h"

class DeviceGrid;
class DirectCutLines;
struct t_grid_def;

namespace vtr {
class FormulaParser;
class t_formula_data;
} // namespace vtr

/**
 * @brief Constructs a device_width*device_heigth sized matrix from a reduced m*n matrix, 'm' vertical lines and 'n' horizontal lines.
 * For example, imagine we have a 5*5 device. We have two vertical lines at x = 1 and x = 3, and a horizontal line at y = 3.
 * If the reduced matrix looks like this:
 *
 * 1, 2, 3
 * 4, 5, 6
 *
 * The output device-sized matrix would look like this:
 *
 *  1, 1 | 2, 2 | 3
 * ------------------
 *  4, 4 | 5, 5 | 5
 *  4, 4 | 5, 5 | 5
 *  4, 4 | 5, 5 | 5
 *  4, 4 | 5, 5 | 5
 * 
 * @param device_width Width of the device
 * @param device_height Height of the device
 * @param horizontal_lines Sorted list of horizontal lines defining blocks in the device
 * @param vertical_lines Sorted list of vertical lines defining blocks in the device
 * @param reduced_matrix Reduced matrix with values for each block
 */
template<typename T>
vtr::NdMatrix<T, 2> get_device_sized_matrix_from_reduced(size_t device_width,
                                                         size_t device_height,
                                                         const std::vector<int>& horizontal_lines,
                                                         const std::vector<int>& vertical_lines,
                                                         const vtr::NdMatrix<T, 2>& reduced_matrix) {
    vtr::NdMatrix<T, 2> device_matrix({device_width, device_height}, T());

    // Reduced matrix size and the lines defining blocks in the device should match
    VTR_ASSERT(horizontal_lines.size() == reduced_matrix.dim_size(1) - 1);
    VTR_ASSERT(vertical_lines.size() == reduced_matrix.dim_size(0) - 1);

    // Horizontal and vertical lines should be sorted
    VTR_ASSERT(std::ranges::is_sorted(horizontal_lines));
    VTR_ASSERT(std::ranges::is_sorted(vertical_lines));

    for (size_t i = 0; i < vertical_lines.size() + 1; i++) {
        for (size_t j = 0; j < horizontal_lines.size() + 1; j++) {
            // Calculate bounds for the given die region
            // Because of VPR's coordinate system, bounds are (exclusive, inclusive] except the dice
            // on the bottom and left edges of the device which do include 0, their starting point.
            // We set x_start and y_start to -1 to handle this.

            int x_start = -1;
            if (i != 0) {
                x_start = vertical_lines[i - 1];
            }

            int x_end = device_width - 1;
            if (i != vertical_lines.size()) {
                x_end = vertical_lines[i];
            }

            int y_start = -1;
            if (j != 0) {
                y_start = horizontal_lines[j - 1];
            }

            int y_end = device_height - 1;
            if (j != horizontal_lines.size()) {
                y_end = horizontal_lines[j];
            }

            for (int x = x_start + 1; x <= x_end; x++) {
                for (int y = y_start + 1; y <= y_end; y++) {
                    device_matrix[x][y] = reduced_matrix[i][j];
                }
            }
        }
    }
    return device_matrix;
}

/// @brief Adjust a single interposer cut location so it does not cut through blocks.
/// If the formula-derived position would cut through a block, try moving by +1,-1, +2,-2, ... until valid.
/// @return the resolved cut location (possibly moved from the formula result).
int adjust_interposer_cut_location(const DeviceGrid& grid,
                                   int layer,
                                   e_interposer_cut_type dim,
                                   const std::string& formula_str,
                                   vtr::FormulaParser& p,
                                   vtr::t_formula_data& formula_data,
                                   bool print_warning);

/// @brief Resolve interposer cut locations so no cut goes through blocks.
/// @return (horizontal_cuts_per_layer, vertical_cuts_per_layer), each layer's cuts sorted in ascending order.
std::pair<std::vector<std::vector<int>>, std::vector<std::vector<int>>>
resolve_interposer_cut_locations(const DeviceGrid& grid,
                                 const t_grid_def& grid_def,
                                 vtr::FormulaParser& p);

/**
 * @brief Evaluates the formulas of every <direct_cut> of grid_def into concrete cut lines.
 *
 * A cut at p with repeat r gives lines at p, p + r, p + 2r, ... while they are inside the
 * device (p + k*r <= W-2 or H-2). Reports an architecture error if the first line is outside
 * the device, if a repeat period is not positive, or if a line passes through a tile larger
 * than 1x1 at a position where the cut applies (direct cuts are never moved automatically).
 *
 * The direct names of every cut must already be resolved to direct indices
 * (t_direct_cut_inf::direct_indices).
 *
 * @return The cut lines of each direct, indexed by direct index. The vector only extends to
 *         the largest direct index that is cut; directs past its end are never cut.
 */
std::vector<DirectCutLines> resolve_direct_cut_locations(const DeviceGrid& grid,
                                                         const t_grid_def& grid_def,
                                                         vtr::FormulaParser& p);

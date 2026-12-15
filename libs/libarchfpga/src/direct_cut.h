#pragma once
/**
 * @file
 * @brief Resolved <direct_cut> lines and the query that decides whether a direct link crosses them.
 *
 * A <direct_cut> removes the links of the listed <direct> connections that cross a horizontal or
 * vertical grid line. The cut positions in the architecture file are formulas of W and H, so they
 * are only resolved into concrete lines (DirectCutLines) when the DeviceGrid is built.
 */

#include <cstddef>
#include <vector>

#include "interposer_types.h"
#include "physical_types.h"

class DeviceGrid;
struct t_grid_def;

namespace vtr {
class FormulaParser;
} // namespace vtr

/**
 * @brief Positions along a direct cut line where the cut applies.
 *
 * A position p is in the range if start <= p <= end, or, when the range repeats,
 * if p >= start and (p - start) mod repeat <= end - start.
 */
struct t_direct_cut_along_range {
    int start = 0;  ///< First position (inclusive) of the range
    int end = 0;    ///< Last position (inclusive) of the (first instance of the) range
    int repeat = 0; ///< Period of the range along the line; 0 if the range is not repeated

    /// @brief Returns true if the cut applies at position pos along the line.
    bool contains(int pos) const;
};

/**
 * @brief One resolved line of a <direct_cut>.
 *
 * The line lies between rows (for a horizontal cut) or columns (for a vertical cut)
 * loc and loc + 1, and removes direct links only where the crossing point is in `along`.
 */
struct t_direct_cut_line {
    int loc = 0;                    ///< The cut lies between rows/columns loc and loc + 1
    t_direct_cut_along_range along; ///< Positions along the line (x for a horizontal cut, y for a vertical one) where the cut applies
};

/**
 * @brief The resolved cut lines of one <direct>, on every layer of the device.
 *
 * A link of the direct from a driving tile rooted at `from` to the receiving tile rooted
 * at `to` is cut if a horizontal line at c has min(from.y, to.y) <= c < max(from.y, to.y)
 * and applies at column from.x, or a vertical line at c has min(from.x, to.x) <= c < max(from.x, to.x)
 * and applies at row from.y. This also covers offsets larger than one and diagonal directs.
 */
class DirectCutLines {
  public:
    DirectCutLines() = default;

    /// @brief Creates an empty set of cut lines for a device with num_layers layers.
    explicit DirectCutLines(size_t num_layers);

    /// @brief Adds a cut line on the given layer. Call sort_lines() once all lines are added.
    void add_line(int layer, e_interposer_cut_type dim, const t_direct_cut_line& line);

    /// @brief Sorts the lines of each layer by position, as is_link_cut() requires.
    void sort_lines();

    /// @brief Returns true if there is no cut line on any layer.
    bool empty() const;

    /// @brief Returns true if a cut line separates the root locations from and to (see the class comment).
    bool is_link_cut(t_physical_tile_loc from, t_physical_tile_loc to) const;

    /// @brief Returns the horizontal cut lines of the given layer, sorted by position.
    const std::vector<t_direct_cut_line>& horizontal_cutlines(int layer) const { return horizontal_cutlines_[layer]; }

    /// @brief Returns the vertical cut lines of the given layer, sorted by position.
    const std::vector<t_direct_cut_line>& vertical_cutlines(int layer) const { return vertical_cutlines_[layer]; }

  private:
    /**
     * @brief Returns true if one of the given cut lines lies between two tile positions and
     *        applies where a link between them crosses it.
     *
     * All lines must be of one orientation. For horizontal lines, the positions are rows and
     * pos_along is a column; for vertical lines, the positions are columns and pos_along is a row.
     *
     * @param lines     The cut lines of one orientation on one layer, sorted by loc.
     * @param pos_a     Row (column) of one end of the link. The link direction does not matter.
     * @param pos_b     Row (column) of the other end of the link.
     * @param pos_along Column (row) at which the link crosses the lines, i.e. that of the driving tile.
     * @return True if a line at loc with min(pos_a, pos_b) <= loc < max(pos_a, pos_b) applies at pos_along.
     */
    static bool lines_separate(const std::vector<t_direct_cut_line>& lines, int pos_a, int pos_b, int pos_along);

    std::vector<std::vector<t_direct_cut_line>> horizontal_cutlines_; ///< Horizontal cut lines [layer][i], sorted by loc
    std::vector<std::vector<t_direct_cut_line>> vertical_cutlines_;   ///< Vertical cut lines [layer][i], sorted by loc
};

/**
 * @brief Evaluates the formulas of every <direct_cut> of grid_def into concrete cut lines.
 *
 * A cut at p with repeat r gives lines at p, p + r, p + 2r, ... while they are inside the
 * device (p + k*r <= W-2 or H-2). Reports an architecture error if the first line is at a
 * negative position, if a repeat period is not positive, or if a line passes through a tile
 * larger than 1x1 at a position where the cut applies (direct cuts are never moved automatically).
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

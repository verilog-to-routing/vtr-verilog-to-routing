#include "direct_cut.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "arch_error.h"
#include "arch_util.h"
#include "device_grid.h"
#include "vtr_assert.h"
#include "vtr_expr_eval.h"

/**
 * @brief Evaluates the formula of an optional period attribute (`repeat` or `along_repeat`)
 *        of a <direct_cut>.
 *
 * @param formula      The formula; empty if the attribute was not given.
 * @param attr_name    Name of the attribute, for the error message.
 * @param cut_inf      The <direct_cut> the attribute belongs to, for the error message.
 * @param formula_data Values of W and H.
 * @param p            The formula parser.
 * @return 0 if the attribute was not given, otherwise the (positive) period. Reports an
 *         architecture error if the period is not positive.
 */
static int evaluate_direct_cut_period(const std::string& formula,
                                      const std::string& attr_name,
                                      const t_direct_cut_inf& cut_inf,
                                      const vtr::t_formula_data& formula_data,
                                      vtr::FormulaParser& p);

/**
 * @brief Evaluates the [along_start, along_end] range (and its period) of a <direct_cut>.
 */
static t_direct_cut_along_range resolve_direct_cut_along_range(const t_direct_cut_inf& cut_inf,
                                                               const vtr::t_formula_data& formula_data,
                                                               vtr::FormulaParser& p);

/**
 * @brief Returns the positions of the lines of a <direct_cut>: first_loc, first_loc + repeat, ...
 *        up to max_loc, or just first_loc (if it is at most max_loc) when repeat is 0.
 */
static std::vector<int> direct_cut_line_locs(int first_loc, int repeat, int max_loc);

/**
 * @brief Reports an architecture error if the cut line at loc passes through a tile larger
 *        than 1x1 at any position along the line where the cut applies.
 *
 * Unlike interposer cuts, direct cuts are not moved: the architecture places them exactly.
 *
 * @param grid    The device grid.
 * @param cut_inf The <direct_cut> the line belongs to, for its orientation and the error message.
 * @param layer   The layer of the line.
 * @param loc     The line lies between rows/columns loc and loc + 1.
 * @param along   The positions along the line where the cut applies.
 */
static void check_direct_cut_line_on_tile_boundary(const DeviceGrid& grid,
                                                   const t_direct_cut_inf& cut_inf,
                                                   size_t layer,
                                                   int loc,
                                                   const t_direct_cut_along_range& along);

/**
 * @brief Resolves one <direct_cut> on one layer and adds its lines to the cut lines of each
 *        direct it lists, growing direct_cuts as needed.
 */
static void resolve_direct_cut(const DeviceGrid& grid,
                               const t_direct_cut_inf& cut_inf,
                               size_t layer,
                               size_t num_layers,
                               const vtr::t_formula_data& formula_data,
                               vtr::FormulaParser& p,
                               std::vector<DirectCutLines>& direct_cuts);

/*
 * Returns true if position pos along a cut line (a column for a horizontal line, a row for
 * a vertical one) is where the cut applies. This lets one line cut only some columns
 * (or rows), e.g. a single adder column per clock sector.
 */
bool t_direct_cut_along_range::contains(int pos) const {
    if (pos < start) {
        return false;
    }
    if (repeat <= 0) {
        return pos <= end;
    }
    // Repeated range: [start, end], [start + repeat, end + repeat], ...
    // pos is in a copy if its offset into the current period falls within [0, end - start]
    return (pos - start) % repeat <= end - start;
}

// Starts with no lines on each of the device's layers
DirectCutLines::DirectCutLines(size_t num_layers)
    : horizontal_cutlines_(num_layers)
    , vertical_cutlines_(num_layers) {}

/*
 * Adds one resolved line to a layer: HORZ lines lie between two rows, VERT lines between
 * two columns. sort_lines() must be called after the last line is added. e_interposer_cut_type is used here just to
 * determine the orientation of the cut line without defining a new enum type.
 * TODO: consider renaming the enum to e_cut_type to be used for both interposer and direct cuts.
 */
void DirectCutLines::add_line(int layer, e_interposer_cut_type dim, const t_direct_cut_line& line) {
    VTR_ASSERT(layer >= 0 && layer < static_cast<int>(horizontal_cutlines_.size()));
    if (dim == e_interposer_cut_type::HORZ) {
        horizontal_cutlines_[layer].push_back(line);
    } else {
        VTR_ASSERT(dim == e_interposer_cut_type::VERT);
        vertical_cutlines_[layer].push_back(line);
    }
}

/*
 * Sorts each layer's lines by position, so lines_separate() can binary-search for the first
 * line a link might cross instead of scanning every line on every query.
 */
void DirectCutLines::sort_lines() {
    auto by_loc = [](const t_direct_cut_line& a, const t_direct_cut_line& b) noexcept { return a.loc < b.loc; };
    for (std::vector<t_direct_cut_line>& layer_lines : horizontal_cutlines_) {
        std::ranges::stable_sort(layer_lines, by_loc);
    }
    for (std::vector<t_direct_cut_line>& layer_lines : vertical_cutlines_) {
        std::ranges::stable_sort(layer_lines, by_loc);
    }
}

/*
 * Returns true if no layer has a line. A cut position beyond an auto-sized device yields
 * no line, so a direct listed by a <direct_cut> can still have none.
 */
bool DirectCutLines::empty() const {
    auto layer_is_empty = [](const std::vector<t_direct_cut_line>& layer_lines) noexcept { return layer_lines.empty(); };
    return std::ranges::all_of(horizontal_cutlines_, layer_is_empty) && std::ranges::all_of(vertical_cutlines_, layer_is_empty);
}

bool DirectCutLines::lines_separate(const std::vector<t_direct_cut_line>& lines, int pos_a, int pos_b, int pos_along) {
    // The link's direction does not matter: a cut removes the link either way
    const int low = std::min(pos_a, pos_b);
    const int high = std::max(pos_a, pos_b);

    // A line at loc lies between rows (columns) loc and loc + 1, so the lines between low and
    // high are those with low <= loc < high. This also handles offsets larger than one, where
    // a link jumps over several rows (e.g. DSP cascades between tall tiles).
    // Since the lines are sorted by loc, start at the first line with loc >= low and stop at
    // the first line with loc >= high. The link is cut if any line in between applies at pos_along.
    auto it = std::ranges::lower_bound(lines, low, std::less<>{}, &t_direct_cut_line::loc);
    while (it != lines.end() && it->loc < high) {
        if (it->along.contains(pos_along)) {
            return true;
        }
        ++it;
    }
    return false;
}

/*
 * Returns true if a link between the `from` and `to` tiles crosses a defined cut line.
 */
bool DirectCutLines::is_link_cut(t_physical_tile_loc from, t_physical_tile_loc to) const {
    // Directs connect tiles on the same layer
    VTR_ASSERT_SAFE(from.layer_num == to.layer_num);
    // Cuts should be on a layer that exists in the device grid
    const int layer = from.layer_num;
    const int num_layers = static_cast<int>(horizontal_cutlines_.size());
    VTR_ASSERT_SAFE(layer >= 0 && layer < num_layers);
    // A horizontal line is crossed at the column of the driving tile, a vertical line at its
    // row. A diagonal link is cut if it crosses either kind of line.
    return lines_separate(horizontal_cutlines_[layer], from.y, to.y, from.x)
           || lines_separate(vertical_cutlines_[layer], from.x, to.x, from.y);
}

std::vector<DirectCutLines> resolve_direct_cut_locations(const DeviceGrid& grid,
                                                         const t_grid_def& grid_def,
                                                         vtr::FormulaParser& p) {
    const size_t num_layers = grid_def.layers.size();

    vtr::t_formula_data formula_data;
    formula_data.set_var_value("W", static_cast<int>(grid.width()));
    formula_data.set_var_value("H", static_cast<int>(grid.height()));

    std::vector<DirectCutLines> direct_cuts;
    for (size_t layer = 0; layer < num_layers; layer++) {
        for (const t_direct_cut_inf& cut_inf : grid_def.layers[layer].direct_cuts) {
            resolve_direct_cut(grid, cut_inf, layer, num_layers, formula_data, p, direct_cuts);
        }
    }

    for (DirectCutLines& lines : direct_cuts) {
        lines.sort_lines();
    }
    return direct_cuts;
}

/*
 * Turns one <direct_cut> tag of one layer into concrete cut lines:
 *   1. Evaluates the position formula of the first line (`x` or `y`) and rejects a negative result.
 *   2. Evaluates the optional `repeat` period and the [along_start, along_end] range (with its
 *      optional `along_repeat` period) where the cut applies along each line.
 *   3. Lists the line positions first_loc, first_loc + repeat, ... that are inside the device
 *      (at most W-2 for an `x` cut, H-2 for a `y` cut). Positions past the far edge are dropped
 *      silently, since an auto-sized device may be smaller than the cut period.
 *   4. Checks that each line lies on tile boundaries wherever it applies.
 *   5. Adds each line to the DirectCutLines of every direct the tag lists. direct_cuts is
 *      indexed by direct index, and is grown (with empty DirectCutLines for num_layers layers)
 *      when a listed direct index is past its end.
 * The lines are not sorted here; resolve_direct_cut_locations() sorts them once all tags are added.
 */
static void resolve_direct_cut(const DeviceGrid& grid,
                               const t_direct_cut_inf& cut_inf,
                               size_t layer,
                               size_t num_layers,
                               const vtr::t_formula_data& formula_data,
                               vtr::FormulaParser& p,
                               std::vector<DirectCutLines>& direct_cuts) {
    VTR_ASSERT_MSG(cut_inf.direct_indices.size() == cut_inf.direct_names.size(),
                   "Direct cut names must be resolved to direct indices before the grid is built");

    const bool is_vert = (cut_inf.dim == e_interposer_cut_type::VERT);
    // Size of the device across the cut line (where the line is)
    const int perpendicular_size = static_cast<int>(is_vert ? grid.width() : grid.height());
    const std::string axis = is_vert ? "x" : "y";

    // A cut at c lies between rows/columns c and c + 1. A negative position is always an
    // error. A position past the far edge (c > W-2 or H-2) gives no line: an auto-sized
    // device may simply be smaller than the cut period. Fixed layouts are bounds-checked
    // when the architecture is read.
    const int first_loc = p.parse_formula(cut_inf.loc, formula_data);
    if (first_loc < 0) {
        archfpga_throw(get_arch_file_name(), cut_inf.line,
                       "<direct_cut> %s='%s' evaluates to %d on device '%s' (%zux%zu); it must not be negative.",
                       axis.c_str(), cut_inf.loc.c_str(), first_loc, grid.name().c_str(), grid.width(), grid.height());
    }

    const int repeat = evaluate_direct_cut_period(cut_inf.repeat, "repeat", cut_inf, formula_data, p);
    const t_direct_cut_along_range along = resolve_direct_cut_along_range(cut_inf, formula_data, p);

    for (int loc : direct_cut_line_locs(first_loc, repeat, perpendicular_size - 2)) {
        check_direct_cut_line_on_tile_boundary(grid, cut_inf, layer, loc, along);

        for (int direct_idx : cut_inf.direct_indices) {
            VTR_ASSERT(direct_idx >= 0);
            if (direct_idx >= static_cast<int>(direct_cuts.size())) {
                direct_cuts.resize(direct_idx + 1, DirectCutLines(num_layers));
            }
            direct_cuts[direct_idx].add_line(layer, cut_inf.dim, t_direct_cut_line{.loc = loc, .along = along});
        }
    }
}

/*
 * Evaluates the formula of an optional period attribute of a <direct_cut>: `repeat` (the
 * distance between consecutive cut lines) or `along_repeat` (the period of the range where
 * the cut applies along each line). An empty formula means the attribute was not given, and
 * 0 is returned to mean "not repeated". Otherwise the formula is evaluated with the device's
 * W and H, and an architecture error naming attr_name and the tag's line is thrown if the
 * result is zero or negative, since such a period would never advance.
 */
static int evaluate_direct_cut_period(const std::string& formula,
                                      const std::string& attr_name,
                                      const t_direct_cut_inf& cut_inf,
                                      const vtr::t_formula_data& formula_data,
                                      vtr::FormulaParser& p) {
    if (formula.empty()) {
        return 0;
    }

    const int period = p.parse_formula(formula, formula_data);
    if (period <= 0) {
        archfpga_throw(get_arch_file_name(), cut_inf.line,
                       "The `%s` attribute of a <direct_cut> must be positive (got %d).", attr_name.c_str(), period);
    }
    return period;
}

/*
 * Builds the range of positions along each line of a <direct_cut> where the cut applies:
 * columns for a `y` (horizontal) cut, rows for an `x` (vertical) cut. along_start and
 * along_end are evaluated with the device's W and H as the inclusive bounds of the first
 * instance of the range, and along_repeat (if given) as its period, through
 * evaluate_direct_cut_period(). The bounds themselves are not checked against the device:
 * positions of the range outside the device are simply never queried.
 */
static t_direct_cut_along_range resolve_direct_cut_along_range(const t_direct_cut_inf& cut_inf,
                                                               const vtr::t_formula_data& formula_data,
                                                               vtr::FormulaParser& p) {
    return t_direct_cut_along_range{
        .start = p.parse_formula(cut_inf.along_start, formula_data),
        .end = p.parse_formula(cut_inf.along_end, formula_data),
        .repeat = evaluate_direct_cut_period(cut_inf.along_repeat, "along_repeat", cut_inf, formula_data, p)};
}

/*
 * Returns the positions of the cut lines of a <direct_cut>, in increasing order. A line at
 * loc lies between rows/columns loc and loc + 1. With repeat == 0 (no `repeat` attribute)
 * there is a single line at first_loc. With repeat > 0 the lines are at first_loc,
 * first_loc + repeat, first_loc + 2 * repeat, ... In both cases, only positions up to
 * max_loc (the last position inside the device, W-2 or H-2) are returned, so the result
 * may be empty if first_loc is already past the device.
 */
static std::vector<int> direct_cut_line_locs(int first_loc, int repeat, int max_loc) {
    std::vector<int> locs;
    if (repeat == 0) {
        // Without repeat, the cut is a single line
        if (first_loc <= max_loc) {
            locs.push_back(first_loc);
        }
        return locs;
    }

    VTR_ASSERT(repeat > 0);
    for (int loc = first_loc; loc <= max_loc; loc += repeat) {
        locs.push_back(loc);
    }
    return locs;
}

/*
 * Checks that the cut line at loc does not split a tile larger than 1x1, at every position
 * along the line where the cut applies (positions outside `along` are not checked, so a
 * partial cut may cross large tiles elsewhere). A tile is split if the tile just beyond the
 * line (the row loc + 1 for a horizontal cut, the column loc + 1 for a vertical one) is not
 * the first row/column of its tile, i.e. its height/width offset is non-zero. Throws an
 * architecture error naming the tile type and its root location in that case. Unlike
 * interposer cuts, direct cuts are never moved to the nearest tile boundary.
 */
static void check_direct_cut_line_on_tile_boundary(const DeviceGrid& grid,
                                                   const t_direct_cut_inf& cut_inf,
                                                   size_t layer,
                                                   int loc,
                                                   const t_direct_cut_along_range& along) {
    const bool is_vert = (cut_inf.dim == e_interposer_cut_type::VERT);
    // Size of the device along the cut line
    const int along_size = static_cast<int>(is_vert ? grid.height() : grid.width());
    const std::string axis = is_vert ? "x" : "y";

    for (int along_pos = 0; along_pos < along_size; along_pos++) {
        if (!along.contains(along_pos)) {
            continue;
        }

        // The row above (column right of) the line must start a new tile
        const t_physical_tile_loc beyond_loc = is_vert ? t_physical_tile_loc(loc + 1, along_pos, layer)
                                                       : t_physical_tile_loc(along_pos, loc + 1, layer);
        const int offset = is_vert ? grid.get_width_offset(beyond_loc) : grid.get_height_offset(beyond_loc);
        if (offset != 0) {
            archfpga_throw(get_arch_file_name(), cut_inf.line,
                           "<direct_cut> line at %s=%d on device '%s' passes through tile '%s' at (x=%d, y=%d, layer=%zu). "
                           "Direct cuts must lie on tile boundaries; they are not moved automatically.",
                           axis.c_str(), loc, grid.name().c_str(), grid.get_physical_type(beyond_loc)->name.c_str(),
                           beyond_loc.x - grid.get_width_offset(beyond_loc),
                           beyond_loc.y - grid.get_height_offset(beyond_loc), layer);
        }
    }
}

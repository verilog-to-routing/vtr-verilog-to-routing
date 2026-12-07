#include "device_grid.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "physical_types.h"
#include "vtr_assert.h"
#include "vtr_expr_eval.h"
#include "vtr_ndmatrix.h"
#include "grid_util.h"

/**
 * @brief checks the horizontal_interposer_cuts_ and vertical_interposer_cuts_ fields of the DeviceGrid object
 * to see if it has any interposer cuts. This function is used in the constructor of the DeviceGrid to cache the result.
 */
static bool check_if_grid_has_interposer_cuts(const DeviceGrid& grid);

/**
 * @brief Checks the resolved <direct_cut> lines (one DirectCutLines per direct index) to see if any
 * direct has a cut line on this device. This function is used in the constructor of the DeviceGrid
 * to cache the result, so that RR graph and placement code can skip every direct cut check if no direct cuts exist.
 */
static bool check_if_grid_has_direct_cuts(const std::vector<DirectCutLines>& direct_cuts);

/**
 * @brief Maps the name of each direct listed by a <direct_cut> to its direct index, for the
 * name-based DeviceGrid::is_direct_link_cut() query. The indices are resolved against the
 * <directlist> when the architecture is read.
 */
static std::unordered_map<std::string, int> build_direct_cut_idx_by_name(const t_grid_def& grid_def);

DeviceGrid::DeviceGrid(const t_grid_def& grid_def,
                       vtr::NdMatrix<t_grid_tile, 3> grid)
    : name_(grid_def.name)
    , grid_(std::move(grid)) {
    vtr::FormulaParser p;
    std::tie(horizontal_interposer_cuts_, vertical_interposer_cuts_) = resolve_interposer_cut_locations(*this, grid_def, p);
    for (size_t layer = 0; layer < horizontal_interposer_cuts_.size(); layer++) {
        VTR_ASSERT_SAFE(std::ranges::is_sorted(horizontal_interposer_cuts_[layer]));
        VTR_ASSERT_SAFE(std::ranges::is_sorted(vertical_interposer_cuts_[layer]));
    }
    has_interposer_cuts_ = check_if_grid_has_interposer_cuts(*this);

    // Evaluate the <direct_cut> formulas now that W and H are known. This gives one set of
    // cut lines per direct index, and also rejects cuts through tiles larger than 1x1.
    direct_cuts_ = resolve_direct_cut_locations(*this, grid_def, p);
    for (const DirectCutLines& lines : direct_cuts_) {
        for (size_t layer = 0; layer < grid_def.layers.size(); layer++) {
            VTR_ASSERT_SAFE(std::ranges::is_sorted(lines.horizontal_cutlines(layer), std::less<>{}, &t_direct_cut_line::loc));
            VTR_ASSERT_SAFE(std::ranges::is_sorted(lines.vertical_cutlines(layer), std::less<>{}, &t_direct_cut_line::loc));
        }
    }
    has_direct_cuts_ = check_if_grid_has_direct_cuts(direct_cuts_);
    direct_cut_idx_by_name_ = build_direct_cut_idx_by_name(grid_def);

    count_instances();

    initialize_multi_die_data_structures();
}

DeviceGrid::DeviceGrid(const t_grid_def& grid_def,
                       vtr::NdMatrix<t_grid_tile, 3> grid,
                       std::vector<t_logical_block_type_ptr> limiting_res)
    : DeviceGrid(grid_def, std::move(grid)) {
    limiting_resources_ = std::move(limiting_res);
}

size_t DeviceGrid::num_instances(t_physical_tile_type_ptr type, int layer_num) const {
    size_t count = 0;
    //instance_counts_ is not initialized
    if (instance_counts_.empty()) {
        return 0;
    }

    int num_layers = (int)grid_.dim_size(0);

    if (layer_num == -1) {
        //Count all layers
        for (int curr_layer_num = 0; curr_layer_num < num_layers; ++curr_layer_num) {
            auto iter = instance_counts_[curr_layer_num].find(type);
            if (iter != instance_counts_[curr_layer_num].end()) {
                count += iter->second;
            }
        }
        return count;
    } else {
        auto iter = instance_counts_[layer_num].find(type);
        if (iter != instance_counts_[layer_num].end()) {
            //Return count
            count = iter->second;
        }
    }

    return count;
}

void DeviceGrid::clear() {
    grid_.clear();
    instance_counts_.clear();
}

void DeviceGrid::count_instances() {
    int num_layers = (int)grid_.dim_size(0);
    instance_counts_.clear();
    instance_counts_.resize(num_layers);

    //Initialize the instance counts
    for (int layer_num = 0; layer_num < num_layers; ++layer_num) {
        for (size_t x = 0; x < width(); ++x) {
            for (size_t y = 0; y < height(); ++y) {
                auto type = grid_[layer_num][x][y].type;

                if (grid_[layer_num][x][y].width_offset == 0 && grid_[layer_num][x][y].height_offset == 0) {
                    //Add capacity only if this is the root location
                    instance_counts_[layer_num][type] = 0;
                }
            }
        }
    }

    //Count the number of blocks in the grid
    for (int layer_num = 0; layer_num < num_layers; ++layer_num) {
        for (size_t x = 0; x < width(); ++x) {
            for (size_t y = 0; y < height(); ++y) {
                auto type = grid_[layer_num][x][y].type;

                if (grid_[layer_num][x][y].width_offset == 0 && grid_[layer_num][x][y].height_offset == 0) {
                    //Add capacity only if this is the root location
                    instance_counts_[layer_num][type] += type->capacity;
                }
            }
        }
    }
}

void DeviceGrid::initialize_multi_die_data_structures() {
    const size_t num_layers = grid_.dim_size(0);
    const size_t device_width = grid_.dim_size(1);
    const size_t device_height = grid_.dim_size(2);

    // Build the unique Ids for each die. In 2D architectures there's only a single die but this is not the case in 2.5D and 3D architectures.
    short die_region_counter = 0;
    for (size_t layer = 0; layer < num_layers; layer++) {
        const std::vector<int>& horizontal_interposers = horizontal_interposer_cuts_[layer];
        const std::vector<int>& vertical_interposers = vertical_interposer_cuts_[layer];

        vtr::NdMatrix<DeviceDieId, 2> layer_reduced_die_id_matrix({vertical_interposers.size() + 1, horizontal_interposers.size() + 1});

        for (size_t i = 0; i < vertical_interposers.size() + 1; i++) {
            for (size_t j = 0; j < horizontal_interposers.size() + 1; j++) {
                DeviceDieId die_id = (DeviceDieId)die_region_counter;
                layer_reduced_die_id_matrix[i][j] = die_id;

                t_die_region region = {.x_die = static_cast<short>(i), .y_die = static_cast<short>(j), .layer = static_cast<short>(layer)};
                die_region_map_.update(die_id, region);

                die_region_counter++;
            }
        }
        vtr::NdMatrix<DeviceDieId, 2> layer_die_id_matrix = get_device_sized_matrix_from_reduced(device_width,
                                                                                                 device_height,
                                                                                                 horizontal_interposers,
                                                                                                 vertical_interposers,
                                                                                                 layer_reduced_die_id_matrix);
        die_id_matrix_.push_back(std::move(layer_die_id_matrix));
    }
}

static bool check_if_grid_has_interposer_cuts(const DeviceGrid& grid) {
    for (const std::vector<int>& layer_h_cuts : grid.get_horizontal_interposer_cuts()) {
        if (!layer_h_cuts.empty()) {
            return true;
        }
    }

    for (const std::vector<int>& layer_v_cuts : grid.get_vertical_interposer_cuts()) {
        if (!layer_v_cuts.empty()) {
            return true;
        }
    }

    return false;
}

bool DeviceGrid::has_interposer_cuts() const {
    return has_interposer_cuts_;
}

static bool check_if_grid_has_direct_cuts(const std::vector<DirectCutLines>& direct_cuts) {
    for (const DirectCutLines& lines : direct_cuts) {
        if (!lines.empty()) {
            return true;
        }
    }

    return false;
}

static std::unordered_map<std::string, int> build_direct_cut_idx_by_name(const t_grid_def& grid_def) {
    std::unordered_map<std::string, int> direct_cut_idx_by_name;
    for (const t_layer_def& layer_def : grid_def.layers) {
        for (const t_direct_cut_inf& cut_inf : layer_def.direct_cuts) {
            for (size_t i = 0; i < cut_inf.direct_names.size(); i++) {
                direct_cut_idx_by_name.emplace(cut_inf.direct_names[i], cut_inf.direct_indices[i]);
            }
        }
    }

    return direct_cut_idx_by_name;
}

bool DeviceGrid::has_direct_cuts() const {
    return has_direct_cuts_;
}

/*
 * Returns true if the link of direct direct_idx from the tile at `from` to the tile at `to`
 * is removed by a <direct_cut>. Used to skip RR graph edges and reject macro positions.
 */
bool DeviceGrid::is_direct_link_cut(int direct_idx, t_physical_tile_loc from, t_physical_tile_loc to) const {
    // direct_cuts_ is only sized up to the largest cut direct index, so directs that no
    // <direct_cut> lists may be past its end; they are never cut
    if (direct_idx < 0 || direct_idx >= static_cast<int>(direct_cuts_.size())) {
        return false;
    }
    return direct_cuts_[direct_idx].is_link_cut(from, to);
}

/*
 * Same query by direct name, for callers that do not hold the direct index (e.g. tests
 * and tools). A name that no <direct_cut> lists is never cut.
 */
bool DeviceGrid::is_direct_link_cut(std::string_view direct_name, t_physical_tile_loc from, t_physical_tile_loc to) const {
    auto it = direct_cut_idx_by_name_.find(std::string(direct_name));
    if (it == direct_cut_idx_by_name_.end()) {
        return false;
    }
    return is_direct_link_cut(it->second, from, to);
}

bool DeviceGrid::are_locs_on_same_die(t_physical_tile_loc loc_a, t_physical_tile_loc loc_b) const {
    const DeviceDieId first_id = die_id_matrix_[loc_a.layer_num][loc_a.x][loc_a.y];
    const DeviceDieId second_id = die_id_matrix_[loc_b.layer_num][loc_b.x][loc_b.y];

    return first_id == second_id;
}

bool DeviceGrid::do_locs_cross_vertical_cut(t_physical_tile_loc loc_a, t_physical_tile_loc loc_b) const {
    VTR_ASSERT_SAFE_MSG(loc_a.layer_num == loc_b.layer_num,
                        "This method currently always returns true if loc_a and "
                        "loc_b are on different layers. This method takes shortcuts "
                        "to quickly find cuts on 2D devices; it needs to be updated "
                        "to also handle 3D devices.");

    // Dice are guaranteed to be axis-aligned rectangles, so checking the die at loc_a's row
    // is sufficient to tell whether a vertical cut separates the two locations' x coordinates;
    // this is well-defined even when loc_a.y != loc_b.y.
    int y = loc_a.y;
    const DeviceDieId first_id = die_id_matrix_[loc_a.layer_num][loc_a.x][y];
    const DeviceDieId second_id = die_id_matrix_[loc_b.layer_num][loc_b.x][y];

    return first_id != second_id;
}

bool DeviceGrid::do_locs_cross_horizontal_cut(t_physical_tile_loc loc_a, t_physical_tile_loc loc_b) const {
    VTR_ASSERT_SAFE_MSG(loc_a.layer_num == loc_b.layer_num,
                        "This method currently always returns true if loc_a and "
                        "loc_b are on different layers. This method takes shortcuts "
                        "to quickly find cuts on 2D devices; it needs to be updated "
                        "to also handle 3D devices.");

    // Dice are guaranteed to be axis-aligned rectangles, so checking the die at loc_a's column
    // is sufficient to tell whether a horizontal cut separates the two locations' y coordinates;
    // this is well-defined even when loc_a.x != loc_b.x.
    int x = loc_a.x;
    const DeviceDieId first_id = die_id_matrix_[loc_a.layer_num][x][loc_a.y];
    const DeviceDieId second_id = die_id_matrix_[loc_b.layer_num][x][loc_b.y];

    return first_id != second_id;
}

DeviceDieId DeviceGrid::get_loc_die_id(t_physical_tile_loc loc) const {
    return die_id_matrix_[loc.layer_num][loc.x][loc.y];
}

DeviceDieId DeviceGrid::get_die_region_id(t_die_region die_region) const {
    return die_region_map_[die_region];
}

size_t DeviceGrid::get_die_count() const {
    size_t die_count = 0;
    for (size_t layer_num = 0; layer_num < get_num_layers(); layer_num++) {
        die_count += (get_vertical_interposer_cuts()[layer_num].size() + 1) * (get_horizontal_interposer_cuts()[layer_num].size() + 1);
    }

    return die_count;
}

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
 * determine the orientation of the cut line without definining a new enum type.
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

/*
 * Returns true if one of the sorted lines lies between coordinates a and b and applies at
 * along_pos. a and b are rows for horizontal lines and columns for vertical ones.
 */
bool DirectCutLines::lines_separate(const std::vector<t_direct_cut_line>& lines, int a, int b, int along_pos) {
    // The link's direction does not matter: a cut removes the link either way
    const int low = std::min(a, b);
    const int high = std::max(a, b);
    // A line at c lies between rows (columns) c and c + 1, so the lines between low and
    // high are those with low <= loc < high. This also handles offsets larger than one,
    // where a link jumps over several rows (e.g. DSP cascades between tall tiles).
    auto it = std::ranges::lower_bound(lines, low, std::less<>{}, &t_direct_cut_line::loc);
    for (; it != lines.end() && it->loc < high; ++it) {
        if (it->along.contains(along_pos)) {
            return true;
        }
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

/**
 * @file
 * @brief Unit tests for <direct_cut>: the resolved cut lines (DirectCutLines) and their
 *        construction and checking when the device grid is built (DeviceGrid).
 */

#include "catch2/catch_test_macros.hpp"

#include <string>
#include <vector>

#include "arch_error.h"
#include "arch_util.h"
#include "device_grid.h"
#include "physical_types.h"

namespace {

/// A horizontal or vertical cut line at loc, applying along the whole line.
t_direct_cut_line full_line(int loc) {
    return t_direct_cut_line{loc, t_direct_cut_along_range{0, 1000, 0}};
}

TEST_CASE("direct_cut_along_range", "[direct_cut]") {
    SECTION("No repetition: [start, end]") {
        t_direct_cut_along_range range{2, 4, 0};
        CHECK_FALSE(range.contains(1));
        CHECK(range.contains(2));
        CHECK(range.contains(4));
        CHECK_FALSE(range.contains(5));
    }

    SECTION("Repeated: [2, 3], [7, 8], [12, 13], ...") {
        t_direct_cut_along_range range{2, 3, 5};
        CHECK_FALSE(range.contains(1));
        CHECK(range.contains(2));
        CHECK(range.contains(3));
        CHECK_FALSE(range.contains(4));
        CHECK_FALSE(range.contains(6));
        CHECK(range.contains(7));
        CHECK(range.contains(13));
        CHECK_FALSE(range.contains(14));
    }
}

TEST_CASE("direct_cut_lines_separation", "[direct_cut]") {
    DirectCutLines lines(/*num_layers=*/1);
    CHECK(lines.empty());

    // Horizontal line between rows 4 and 5, applying only at columns 0-3
    lines.add_line(0, e_interposer_cut_type::HORZ, t_direct_cut_line{4, t_direct_cut_along_range{0, 3, 0}});
    // Vertical line between columns 6 and 7, everywhere along the line
    lines.add_line(0, e_interposer_cut_type::VERT, full_line(6));
    lines.sort_lines();
    CHECK_FALSE(lines.empty());

    SECTION("Offset of one row") {
        CHECK(lines.is_link_cut({1, 5, 0}, {1, 4, 0}));       // crosses the line
        CHECK(lines.is_link_cut({1, 4, 0}, {1, 5, 0}));       // either direction
        CHECK_FALSE(lines.is_link_cut({1, 4, 0}, {1, 3, 0})); // just below the line
        CHECK_FALSE(lines.is_link_cut({1, 6, 0}, {1, 5, 0})); // just above the line
    }

    SECTION("Offsets larger than one") {
        CHECK(lines.is_link_cut({1, 6, 0}, {1, 2, 0}));       // rows 6 -> 2 span the line at 4
        CHECK(lines.is_link_cut({1, 5, 0}, {1, 3, 0}));       // rows 5 -> 3 span the line at 4
        CHECK_FALSE(lines.is_link_cut({1, 9, 0}, {1, 5, 0})); // rows 9 -> 5 stay above it
    }

    SECTION("The crossing point must be where the cut applies") {
        // The horizontal line only applies at columns 0-3, at the driving tile's column
        CHECK_FALSE(lines.is_link_cut({5, 5, 0}, {5, 4, 0}));
    }

    SECTION("Vertical lines and diagonal links") {
        CHECK(lines.is_link_cut({6, 10, 0}, {7, 10, 0}));
        CHECK_FALSE(lines.is_link_cut({5, 10, 0}, {6, 10, 0}));
        // Diagonal link crossing the vertical line only
        CHECK(lines.is_link_cut({6, 10, 0}, {8, 11, 0}));
        // Diagonal link crossing the horizontal line only
        CHECK(lines.is_link_cut({2, 5, 0}, {3, 3, 0}));
    }
}

/**
 * @brief Builds a W x H single-layer grid of 1x1 "clb" tiles, except for a 1x2 "tall" tile
 *        at column 3, rows 4-5, with the given direct cuts.
 */
DeviceGrid make_grid(int width, int height, const std::vector<t_direct_cut_inf>& direct_cuts) {
    static t_physical_tile_type clb_type;
    static t_physical_tile_type tall_type;
    clb_type.name = "clb";
    clb_type.capacity = 1;
    tall_type.name = "tall";
    tall_type.height = 2;
    tall_type.capacity = 1;

    vtr::NdMatrix<t_grid_tile, 3> tiles({1, size_t(width), size_t(height)});
    for (int x = 0; x < width; x++) {
        for (int y = 0; y < height; y++) {
            tiles[0][x][y].type = &clb_type;
        }
    }
    tiles[0][3][4].type = &tall_type;
    tiles[0][3][5].type = &tall_type;
    tiles[0][3][5].height_offset = 1;

    t_grid_def grid_def;
    grid_def.grid_type = e_grid_def_type::FIXED;
    grid_def.name = "test";
    grid_def.width = width;
    grid_def.height = height;
    grid_def.layers.resize(1);
    grid_def.layers[0].direct_cuts = direct_cuts;

    return DeviceGrid(grid_def, std::move(tiles));
}

/// A <direct_cut> of the given direct (by name and index), with resolved direct indices.
t_direct_cut_inf make_cut(const std::string& name, int idx, e_interposer_cut_type dim, const std::string& loc) {
    t_direct_cut_inf cut;
    cut.direct_names = {name};
    cut.direct_indices = {idx};
    cut.dim = dim;
    cut.loc = loc;
    cut.along_start = "0";
    cut.along_end = (dim == e_interposer_cut_type::VERT) ? "H-1" : "W-1";
    return cut;
}

TEST_CASE("direct_cut_device_grid", "[direct_cut]") {
    // Errors are reported against the architecture file name
    set_arch_file_name("test_direct_cut.xml");

    SECTION("No direct cut") {
        DeviceGrid grid = make_grid(10, 20, {});
        CHECK_FALSE(grid.has_direct_cuts());
        CHECK_FALSE(grid.is_direct_link_cut(0, {1, 9, 0}, {1, 8, 0}));
    }

    SECTION("Repeated horizontal cut: lines at 7, 13 (W/H formulas)") {
        // 7 = H/2 - 3 on a device of height 20; repeat = 6 gives lines at 7 and 13 (19 > H-2)
        t_direct_cut_inf cut = make_cut("carry", 1, e_interposer_cut_type::HORZ, "H/2 - 3");
        cut.repeat = "6";
        DeviceGrid grid = make_grid(10, 20, {cut});

        CHECK(grid.has_direct_cuts());
        CHECK(grid.has_direct_cuts(1));
        CHECK_FALSE(grid.has_direct_cuts(0));

        CHECK(grid.is_direct_link_cut(1, {1, 8, 0}, {1, 7, 0}));
        CHECK(grid.is_direct_link_cut(1, {1, 14, 0}, {1, 13, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(1, {1, 7, 0}, {1, 6, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(1, {1, 19, 0}, {1, 18, 0}));
        // Other directs are never cut
        CHECK_FALSE(grid.is_direct_link_cut(0, {1, 8, 0}, {1, 7, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(2, {1, 8, 0}, {1, 7, 0}));
        // Name-based query
        CHECK(grid.is_direct_link_cut(std::string_view("carry"), {1, 8, 0}, {1, 7, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(std::string_view("other"), {1, 8, 0}, {1, 7, 0}));
    }

    SECTION("Vertical cut with a repeated range along the line") {
        // Cut between columns 4 and 5, applying at rows 0-1, 10-11
        t_direct_cut_inf cut = make_cut("right", 0, e_interposer_cut_type::VERT, "4");
        cut.along_start = "0";
        cut.along_end = "1";
        cut.along_repeat = "10";
        DeviceGrid grid = make_grid(10, 20, {cut});

        CHECK(grid.is_direct_link_cut(0, {4, 0, 0}, {5, 0, 0}));
        CHECK(grid.is_direct_link_cut(0, {4, 11, 0}, {5, 11, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(0, {4, 2, 0}, {5, 2, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(0, {3, 0, 0}, {4, 0, 0}));
    }

    SECTION("A cut on a tile boundary is accepted") {
        // The tall tile covers rows 4-5: a cut between rows 3 and 4 is on its boundary
        t_direct_cut_inf cut = make_cut("carry", 0, e_interposer_cut_type::HORZ, "3");
        DeviceGrid grid = make_grid(10, 20, {cut});
        CHECK(grid.has_direct_cuts());
    }

    SECTION("A cut through a multi-row tile is an error") {
        // A cut between rows 4 and 5 passes through the tall tile at column 3
        t_direct_cut_inf cut = make_cut("carry", 0, e_interposer_cut_type::HORZ, "4");
        CHECK_THROWS_AS(make_grid(10, 20, {cut}), ArchFpgaError);
    }

    SECTION("A cut through a multi-row tile, outside the along range, is accepted") {
        t_direct_cut_inf cut = make_cut("carry", 0, e_interposer_cut_type::HORZ, "4");
        cut.along_start = "4";
        DeviceGrid grid = make_grid(10, 20, {cut});
        CHECK(grid.is_direct_link_cut(0, {5, 5, 0}, {5, 4, 0}));
        CHECK_FALSE(grid.is_direct_link_cut(0, {2, 5, 0}, {2, 4, 0}));
    }

    SECTION("repeat and along_repeat must be positive") {
        t_direct_cut_inf cut = make_cut("carry", 0, e_interposer_cut_type::HORZ, "3");
        cut.repeat = "0";
        CHECK_THROWS_AS(make_grid(10, 20, {cut}), ArchFpgaError);

        cut.repeat = "";
        cut.along_repeat = "2 - 3";
        CHECK_THROWS_AS(make_grid(10, 20, {cut}), ArchFpgaError);
    }

    SECTION("A cut beyond the device gives no line; a negative one is an error") {
        // Auto-sized devices may be smaller than the cut position
        t_direct_cut_inf cut = make_cut("carry", 0, e_interposer_cut_type::HORZ, "40");
        DeviceGrid grid = make_grid(10, 20, {cut});
        CHECK_FALSE(grid.has_direct_cuts());

        cut.loc = "2 - 3";
        CHECK_THROWS_AS(make_grid(10, 20, {cut}), ArchFpgaError);
    }
}

} // namespace

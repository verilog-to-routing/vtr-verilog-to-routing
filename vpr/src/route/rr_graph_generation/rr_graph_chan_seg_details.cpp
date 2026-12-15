#include "rr_graph_chan_seg_details.h"
#include "device_grid.h"
#include "rr_graph_type.h"
#include "globals.h"

/// @brief Initializes per-location channel segment details for one routing axis.
///
/// Builds a 3D t_chan_details array (grid x, grid y, track) by copying the per-track
/// @p seg_details template into every channel location. For each track at each (x, y),
/// computes segment start/end coordinates, then clamps them at interposer cut boundaries.
/// Tracks beyond the channel width at a given location are marked absent (length 0).
///
/// @param nodes_per_chan Per-location CHANX/CHANY widths (x_list and y_list).
/// @param seg_details Per-track segment metadata template (one entry per routing track)
/// @param seg_parallel_axis Axis of the channels being initialized (X_AXIS for CHANX,
///                          Y_AXIS for CHANY).
/// @return Channel segment details for every grid location and track on the given axis
static t_chan_details init_chan_details(const t_chan_width& nodes_per_chan,
                                        const std::vector<t_seg_details>& seg_details,
                                        const e_parallel_axis seg_parallel_axis);

/// @brief Adjusts CHANX and CHANY wire spans around obstructed channel locations.
/// Scans the grid for channels segments with no wires and calls adjust_seg_details() for each.
static void adjust_chan_details(const t_chan_width& nodes_per_chan,
                                t_chan_details& chan_details_x,
                                t_chan_details& chan_details_y);

/// @brief Truncates neighboring wire spans around an obstructed channel segment location.
///
/// Called when the channel segment at (x, y) has no wires. Clips seg_end on channel segments
/// on the negative side of the obstruction and advances seg_start on channel segments on the
/// positive side, propagating along each track until no wire span crosses the obstruction.
///
/// @param x Grid x-coordinate of the obstructed channel segment.
/// @param y Grid y-coordinate of the obstructed channel segment.
/// @param nodes_per_chan Per-location channel widths.
/// @param chan_details Channel segment details to update.
/// @param seg_parallel_axis Axis of the channel segments being adjusted (X_AXIS for CHANX,
///                          Y_AXIS for CHANY).
static void adjust_seg_details(const int x,
                               const int y,
                               const t_chan_width& nodes_per_chan,
                               t_chan_details& chan_details,
                               const e_parallel_axis seg_parallel_axis);

std::vector<t_seg_details> alloc_and_load_seg_details(int* max_chan_width,
                                                      const int max_len,
                                                      const std::vector<t_segment_inf>& segment_inf,
                                                      const bool use_full_seg_groups,
                                                      const e_directionality directionality) {
    // Allocates and loads the seg_details data structure. Max_len gives the
    // maximum length of a segment (dimension of array). The code below tries
    // to:
    // (1) stagger the start points of segments of the same type evenly;
    // (2) spread out the limited number of connection boxes or switch boxes
    //     evenly along the length of a segment, starting at the segment ends;
    // (3) stagger the connection and switch boxes on different long lines,
    //     as they will not be staggered by different segment start points.

    // Unidir tracks are assigned in pairs, and bidir tracks individually
    int fac;
    if (directionality == BI_DIRECTIONAL) {
        fac = 1;
    } else {
        VTR_ASSERT(directionality == UNI_DIRECTIONAL);
        fac = 2;
    }

    if (*max_chan_width % fac != 0) {
        VPR_FATAL_ERROR(VPR_ERROR_ROUTE, "Routing channel width must be divisible by %d (channel width was %d)", fac, *max_chan_width);
    }

    // Map segment type fractions and groupings to counts of tracks
    const std::vector<int> sets_per_seg_type = get_seg_track_counts((*max_chan_width / fac),
                                                                    segment_inf, use_full_seg_groups);

    // Count the number tracks actually assigned.
    int tmp = std::accumulate(sets_per_seg_type.begin(), sets_per_seg_type.end(), 0) * fac;
    VTR_ASSERT(use_full_seg_groups || (tmp == *max_chan_width));
    *max_chan_width = tmp;

    std::vector<t_seg_details> seg_details(*max_chan_width);

    // Setup the seg_details data
    int cur_track = 0;
    for (size_t i = 0; i < segment_inf.size(); ++i) {
        int first_track = cur_track;

        const int num_sets = sets_per_seg_type[i];
        const int ntracks = fac * num_sets;
        if (ntracks < 1) {
            continue;
        }
        // Avoid divide by 0 if ntracks
        const bool longline = segment_inf[i].longline;
        const int length = (longline) ? max_len : segment_inf[i].length;

        const int arch_wire_switch = segment_inf[i].arch_wire_switch;
        const int arch_opin_switch = segment_inf[i].arch_opin_switch;
        const int arch_wire_switch_dec = segment_inf[i].arch_wire_switch_dec;
        const int arch_opin_switch_dec = segment_inf[i].arch_opin_switch_dec;
        VTR_ASSERT((arch_wire_switch == arch_opin_switch && arch_wire_switch_dec == arch_opin_switch_dec) || (directionality != UNI_DIRECTIONAL));

        // Set up the tracks of same type
        int group_start = 0;
        for (int itrack = 0; itrack < ntracks; itrack++) {
            // set the name of the segment type this track belongs to
            seg_details[cur_track].type_name = segment_inf[i].name;

            // Remember the start track of the current wire group
            if ((itrack / fac) % length == 0 && (itrack % fac) == 0) {
                group_start = cur_track;
            }

            seg_details[cur_track].length = length;
            seg_details[cur_track].longline = longline;

            // Stagger the start points in for each track set.
            // The pin mappings should be aware of this when choosing an
            // intelligent way of connecting pins and tracks.
            // cur_track is used as an offset so that extra tracks
            // from different segment types are hopefully better balanced.
            seg_details[cur_track].start = (cur_track / fac) % length;

            // These properties are used for vpr_to_phy_track to determine twisting of wires.
            seg_details[cur_track].group_start = group_start;
            seg_details[cur_track].group_size = std::min(ntracks + first_track - group_start, length * fac);
            VTR_ASSERT(0 == seg_details[cur_track].group_size % fac);
            if (0 == seg_details[cur_track].group_size) {
                seg_details[cur_track].group_size = length * fac;
            }

            // Setup the cb and sb patterns. Global route graphs can't depopulate cb and sb
            // since this is a property of a detailed route.
            seg_details[cur_track].cb = std::make_unique<bool[]>(length);
            seg_details[cur_track].sb = std::make_unique<bool[]>(length + 1);
            for (int j = 0; j < length; ++j) {
                if (seg_details[cur_track].longline) {
                    seg_details[cur_track].cb[j] = true;
                } else {
                    // Use the segment's pattern.
                    int index = j % segment_inf[i].cb.size();
                    seg_details[cur_track].cb[j] = segment_inf[i].cb[index];
                }
            }
            for (int j = 0; j < (length + 1); ++j) {
                if (seg_details[cur_track].longline) {
                    seg_details[cur_track].sb[j] = true;
                } else {
                    // Use the segment's pattern.
                    int index = j % segment_inf[i].sb.size();
                    seg_details[cur_track].sb[j] = segment_inf[i].sb[index];
                }
            }

            seg_details[cur_track].Rmetal = segment_inf[i].Rmetal;
            seg_details[cur_track].Cmetal = segment_inf[i].Cmetal;
            //seg_details[cur_track].Cmetal_per_m = segment_inf[i].Cmetal_per_m;

            if (BI_DIRECTIONAL == directionality) {
                seg_details[cur_track].direction = Direction::BIDIR;
            } else {
                VTR_ASSERT(UNI_DIRECTIONAL == directionality);
                seg_details[cur_track].direction = (itrack % 2) ? Direction::DEC : Direction::INC;
            }

            // check for directionality to set the wire_switch and opin_switch
            // if not specified in the architecture file, we will use a same mux for both directions
            if (seg_details[cur_track].direction == Direction::INC
                || seg_details[cur_track].direction == Direction::BIDIR || arch_wire_switch_dec == -1) {
                seg_details[cur_track].arch_opin_switch = arch_opin_switch;
                seg_details[cur_track].arch_wire_switch = arch_wire_switch;
            } else {
                VTR_ASSERT(seg_details[cur_track].direction == Direction::DEC);
                seg_details[cur_track].arch_opin_switch = arch_opin_switch_dec;
                seg_details[cur_track].arch_wire_switch = arch_wire_switch_dec;
            }

            seg_details[cur_track].index = i;
            seg_details[cur_track].abs_index = segment_inf[i].seg_index;

            ++cur_track;
        }
    } // End for each segment type.

    seg_details.resize(cur_track);
    return seg_details;
}

std::vector<int> get_seg_track_counts(int num_sets,
                                      const std::vector<t_segment_inf>& segment_inf,
                                      bool use_full_seg_groups) {
    // Clock segments (SegResType::GCLK) are placeholders: their RR nodes and
    // edges are built directly by the dedicated clock rr graph code (see
    // clock_network_builders.cpp), which assigns its own track numbers and
    // never goes through the seg_details/cb/sb/arch_wire_switch machinery
    // this function feeds. They must not compete for or receive tracks here.

    // Scale factor so we can divide by any length and still use integers
    double scale = 1;
    int freq_sum = 0;
    for (const t_segment_inf& seg_inf : segment_inf) {
        if (seg_inf.res_type == SegResType::GCLK) {
            continue;
        }
        scale *= seg_inf.length;
        freq_sum += seg_inf.frequency;
    }
    const double reduce = scale * freq_sum;

    // Init assignments to 0 and set the demand values
    std::vector<int> result(segment_inf.size(), 0);
    std::vector<double> demand(segment_inf.size(), 0.);
    for (size_t i = 0; i < segment_inf.size(); ++i) {
        if (segment_inf[i].res_type == SegResType::GCLK) {
            continue;
        }
        demand[i] = scale * num_sets * segment_inf[i].frequency;
        if (use_full_seg_groups) {
            demand[i] /= segment_inf[i].length;
        }
    }

    // Keep assigning tracks until we use them up
    int assigned = 0;
    int imax = 0;
    int size = 0;
    while (assigned < num_sets) {
        // Find current maximum demand
        double max = 0;
        for (size_t i = 0; i < segment_inf.size(); ++i) {
            if (demand[i] > max) {
                imax = i;
                max = demand[i];
            }
        }

        // Assign tracks to the type and reduce the types demand
        size = use_full_seg_groups ? segment_inf[imax].length : 1;
        demand[imax] -= reduce;
        result[imax] += size;
        assigned += size;
    }

    // Undo last assignment if we were closer to goal without it
    if ((assigned - num_sets) > (size / 2)) {
        result[imax] -= size;
    }

    return result;
}

static t_chan_details init_chan_details(const t_chan_width& nodes_per_chan,
                                        const std::vector<t_seg_details>& seg_details,
                                        const e_parallel_axis seg_parallel_axis) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;

    const int num_seg_details = (int)seg_details.size();
    if (seg_parallel_axis == e_parallel_axis::X_AXIS) {
        VTR_ASSERT(num_seg_details <= nodes_per_chan.x_max);
    } else if (seg_parallel_axis == e_parallel_axis::Y_AXIS) {
        VTR_ASSERT(num_seg_details <= nodes_per_chan.y_max);
    }

    // TODO: t_chan_width type doesn't support multiple layers yet.
    //       Interposer cuts can be at different locations on different layers.
    //       This causes wires to be split at different locations on different layers.
    VTR_ASSERT(!grid.has_interposer_cuts() || grid.get_num_layers() == 1);

    // Get interposer cuts along the segment dimension so that wires are
    // split at cut boundaries rather than spanning across them, if any.
    const std::vector<int>& seg_dimension_cuts = (seg_parallel_axis == e_parallel_axis::X_AXIS)
                                                     ? grid.get_vertical_interposer_cuts()[0]
                                                     : grid.get_horizontal_interposer_cuts()[0];

    t_chan_details chan_details({grid.width(), grid.height(), size_t(num_seg_details)});

    for (size_t x = 0; x < grid.width(); ++x) {
        for (size_t y = 0; y < grid.height(); ++y) {
            t_chan_seg_details* p_seg_details = chan_details[x][y].data();
            for (int i = 0; i < num_seg_details; ++i) {
                p_seg_details[i] = t_chan_seg_details(&seg_details[i]);

                // Compute the natural start and end first (without interposer
                // cuts) so that the endpoint is based on the wire's true span.
                // Then clamp both by the interposer cuts.  We must NOT pass
                // a cut-adjusted start into get_seg_end because its internal
                // formula (istart + len - 1) would produce a wrong endpoint.
                int chan_num = -1;
                int seg_num = -1;
                int seg_max = -1;
                if (seg_parallel_axis == e_parallel_axis::X_AXIS) {
                    chan_num = (int)y;
                    seg_num = (int)x;
                    seg_max = (int)grid.width() - 2; //-2 for no perim channels
                } else if (seg_parallel_axis == e_parallel_axis::Y_AXIS) {
                    chan_num = (int)x;
                    seg_num = (int)y;
                    seg_max = (int)grid.height() - 2; //-2 for no perim channels
                }

                // Get the natural start and end first (without interposer cuts)
                int seg_start = get_seg_start(p_seg_details, i, chan_num, seg_num, {});
                int seg_end = get_seg_end(p_seg_details, i, seg_start, chan_num, seg_max, {});

                // If the wire's start point is before a cut and the current channel segment
                // is after the cut, adjust the start point to the point immediately after the cut.
                for (int c : seg_dimension_cuts) {
                    if (c >= seg_start && c < seg_num) {
                        seg_start = c + 1;
                    }
                }

                // If the wire's end point is after the cut but its start point is before the cut,
                // move the end point to the cut position.
                for (int c : seg_dimension_cuts) {
                    if (c >= seg_start && c < seg_end) {
                        seg_end = c;
                    }
                }

                p_seg_details[i].set_seg_start(seg_start);
                p_seg_details[i].set_seg_end(seg_end);
                p_seg_details[i].set_length(seg_end - seg_start + 1);

                // seg_details is sized to x_max/y_max, but channel width may vary by
                // location; mark tracks beyond this channel's width as absent (length 0).
                if (seg_parallel_axis == e_parallel_axis::X_AXIS) {
                    if (i >= nodes_per_chan.x_list[y]) {
                        p_seg_details[i].set_length(0);
                    }
                } else if (seg_parallel_axis == e_parallel_axis::Y_AXIS) {
                    if (i >= nodes_per_chan.y_list[x]) {
                        p_seg_details[i].set_length(0);
                    }
                }
            }
        }
    }
    return chan_details;
}

static void adjust_chan_details(const t_chan_width& nodes_per_chan,
                                t_chan_details& chan_details_x,
                                t_chan_details& chan_details_y) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;

    for (size_t y = 0; y <= grid.height() - 2; ++y) {    // -2 for no perim channels
        for (size_t x = 0; x <= grid.width() - 2; ++x) { // -2 for no perim channels

            // Ignore any non-obstructed channel seg_detail structures
            if (chan_details_x[x][y][0].length() > 0) {
                continue;
            }

            adjust_seg_details(x, y, nodes_per_chan,
                               chan_details_x, e_parallel_axis::X_AXIS);
        }
    }

    for (size_t x = 0; x <= grid.width() - 2; ++x) {      // -2 for no perim channels
        for (size_t y = 0; y <= grid.height() - 2; ++y) { // -2 for no perim channels

            // Ignore any non-obstructed channel seg_detail structures
            if (chan_details_y[x][y][0].length() > 0)
                continue;

            adjust_seg_details(x, y, nodes_per_chan,
                               chan_details_y, e_parallel_axis::Y_AXIS);
        }
    }
}

void alloc_and_load_chan_details(const t_chan_width& nodes_per_chan,
                                 const std::vector<t_seg_details>& seg_details_x,
                                 const std::vector<t_seg_details>& seg_details_y,
                                 t_chan_details& chan_details_x,
                                 t_chan_details& chan_details_y) {
    chan_details_x = init_chan_details(nodes_per_chan, seg_details_x, e_parallel_axis::X_AXIS);
    chan_details_y = init_chan_details(nodes_per_chan, seg_details_y, e_parallel_axis::Y_AXIS);

    // Adjust segment start/end based on obstructed channels, if any.
    adjust_chan_details(nodes_per_chan, chan_details_x, chan_details_y);
}

static void adjust_seg_details(const int x,
                               const int y,
                               const t_chan_width& nodes_per_chan,
                               t_chan_details& chan_details,
                               const e_parallel_axis seg_parallel_axis) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;

    // Channel at (x, y) is obstructed (no wires). seg_index is its coordinate
    // along the wire direction (x for CHANX, y for CHANY).
    int seg_index = (seg_parallel_axis == e_parallel_axis::X_AXIS ? x : y);
    int max_chan_width = 0;
    if (seg_parallel_axis == e_parallel_axis::X_AXIS) {
        max_chan_width = nodes_per_chan.x_max;
    } else if (seg_parallel_axis == e_parallel_axis::Y_AXIS) {
        max_chan_width = nodes_per_chan.y_max;
    } else {
        VTR_ASSERT(seg_parallel_axis == e_parallel_axis::BOTH_AXIS);
        max_chan_width = nodes_per_chan.max;
    }

    // Truncate wires on the negative side of the obstruction (left for CHANX,
    // below for CHANY) whose span reaches into or past seg_index.
    for (int track = 0; track < max_chan_width; ++track) {
        // Start with the channel immediately before the obstruction.
        int lx = (seg_parallel_axis == e_parallel_axis::X_AXIS ? x - 1 : x);
        int ly = (seg_parallel_axis == e_parallel_axis::X_AXIS ? y : y - 1);
        if (lx < 0 || ly < 0 || chan_details[lx][ly][track].length() == 0)
            continue;

        // Clip seg_end to just before the obstruction, then walk further negative
        // along the same track while the wire chain still spans the obstruction.
        while (chan_details[lx][ly][track].seg_end() >= seg_index) {
            chan_details[lx][ly][track].set_seg_end(seg_index - 1);
            lx = (seg_parallel_axis == e_parallel_axis::X_AXIS ? lx - 1 : lx);
            ly = (seg_parallel_axis == e_parallel_axis::X_AXIS ? ly : ly - 1);
            if (lx < 0 || ly < 0 || chan_details[lx][ly][track].length() == 0)
                break;
        }
    }

    // Advance wire start points on the positive side of the obstruction (right
    // for CHANX, above for CHANY) that begin at or before seg_index.
    for (int track = 0; track < max_chan_width; ++track) {
        // Start with the channel immediately after the obstruction.
        size_t lx = (seg_parallel_axis == e_parallel_axis::X_AXIS ? x + 1 : x);
        size_t ly = (seg_parallel_axis == e_parallel_axis::X_AXIS ? y : y + 1);
        if (lx > grid.width() - 2 || ly > grid.height() - 2 || chan_details[lx][ly][track].length() == 0) //-2 for no perim channels
            continue;

        // Move seg_start to just past the obstruction, then walk further positive
        // along the same track while the wire chain still begins at/before seg_index.
        while (chan_details[lx][ly][track].seg_start() <= seg_index) {
            chan_details[lx][ly][track].set_seg_start(seg_index + 1);
            lx = (seg_parallel_axis == e_parallel_axis::X_AXIS ? lx + 1 : lx);
            ly = (seg_parallel_axis == e_parallel_axis::X_AXIS ? ly : ly + 1);
            if (lx > grid.width() - 2 || ly > grid.height() - 2 || chan_details[lx][ly][track].length() == 0) //-2 for no perim channels
                break;
        }
    }
}

const std::vector<int>& get_chan_interposer_cuts(e_rr_type chan_type) {
    const DeviceGrid& grid = g_vpr_ctx.device().grid;

    VTR_ASSERT(!grid.has_interposer_cuts() || grid.get_num_layers() == 1);

    // Hard-coded to layer 0: only 1-layer devices with interposer cuts are supported for now.
    const std::vector<int>& cuts_by_layer = (chan_type == e_rr_type::CHANX)
                                                ? grid.get_vertical_interposer_cuts()[0]
                                                : grid.get_horizontal_interposer_cuts()[0];

    return cuts_by_layer;
}

int get_seg_start(const t_chan_seg_details* seg_details,
                  const int itrack,
                  const int chan_num,
                  const int seg_num,
                  const std::vector<int>& seg_dimension_cuts) {
    int seg_start = 0;
    if (seg_details[itrack].seg_start() >= 0) {
        seg_start = seg_details[itrack].seg_start();
    } else {
        seg_start = 0;
        if (!seg_details[itrack].longline()) {
            int length = seg_details[itrack].length();
            int start = seg_details[itrack].start();

            // Start is guaranteed to be between 0 and length - 1. Hence, adding length to
            // the quantity in brackets below guarantees it will be non-negative.
            VTR_ASSERT(start >= 0);
            VTR_ASSERT(start < length);

            // NOTE: Start points are staggered between different channels.
            // The start point must stagger backwards as chan_num increases.
            // Unidirectional routing expects this to allow the N-to-N
            // assumption to be made with respect to ending wires in the core.
            seg_start = seg_num - (seg_num + length + chan_num - start) % length;
            if (seg_start < 0) {
                seg_start = 0;
            }
        }
    }

    // seg_num is the channel segment coordinate being evaluated (not the wire start).
    // A cut at c splits the channel: positions <= c and > c are on opposite sides.
    // If a cut lies between the natural start and seg_num (seg_start <= c < seg_num),
    // we've crossed the cut, so the effective start is c + 1.
    for (int c : seg_dimension_cuts) {
        if (c >= seg_start && c < seg_num) {
            seg_start = c + 1;
        }
    }

    return seg_start;
}

int get_seg_end(const t_chan_seg_details* seg_details,
                const int itrack,
                const int istart,
                const int chan_num,
                const int seg_max,
                const std::vector<int>& seg_dimension_cuts) {
    int seg_end;

    if (seg_details[itrack].longline()) {
        seg_end = seg_max;
    } else if (seg_details[itrack].seg_end() >= 0) {
        seg_end = seg_details[itrack].seg_end();
    } else {
        int len = seg_details[itrack].length();
        int ofs = seg_details[itrack].start();

        // Normal endpoint
        seg_end = istart + len - 1;

        // If start is against edge it may have been clipped
        if (0 == istart) {
            // If the (staggered) startpoint of first full wire wasn't
            // also 0, we must be the clipped wire
            int first_full = (len - (chan_num % len) + ofs) % len;
            if (first_full > 0) {
                // then we stop just before the first full seg
                seg_end = first_full - 1;
            }
        }

        // Clip against far edge
        if (seg_end > seg_max) {
            seg_end = seg_max;
        }
    }

    // A cut at position c means positions <= c and positions > c are on different
    // sides of the interposer. If any cut lies within the wire span [istart, seg_end)
    // (i.e., istart <= c < seg_end), the wire must end at the cut position.
    for (int c : seg_dimension_cuts) {
        if (c >= istart && c < seg_end) {
            seg_end = c;
        }
    }

    return seg_end;
}

bool is_full_length_wire(const t_chan_seg_details* seg_details,
                         const int itrack,
                         const int chan_num,
                         const int seg_num,
                         const int seg_max,
                         const std::vector<int>& seg_dimension_cuts) {
    if (seg_details[itrack].length() <= 0) {
        return false;
    }

    int start = get_seg_start(seg_details, itrack, chan_num, seg_num, seg_dimension_cuts);
    int end = get_seg_end(seg_details, itrack, start, chan_num, seg_max, seg_dimension_cuts);

    // length() is already clipped, so it cannot tell whether the wire was
    return end - start + 1 == seg_details[itrack].arch_length();
}

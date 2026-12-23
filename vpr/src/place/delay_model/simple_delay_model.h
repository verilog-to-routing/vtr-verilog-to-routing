#pragma once

#include "device_grid.h"
#include "globals.h"
#include "place_delay_model.h"
#include "router_lookahead.h"
#include "vpr_context.h"
#include "vpr_error.h"
#include "vtr_util.h"

#include <cstdio>
#include <string>

/**
 * @class SimpleDelayModel
 * @brief A simple delay model based on the information stored in router lookahead
 * This is in contrast to other placement delay models that get the cost of getting from one location to another by running the router
 * Since this class depends on the lookahead, its lifetime should not exceed the cached lookahead
 * and must be rebuilt in case of an RR Graph rebuild.
 *
 * The model is templated on the concrete lookahead type so that the per-query lookahead
 * call binds statically and can be inlined into delay(). This lookup is in the placer's
 * inner hot loop and therefore needs this optimization.
 */
template<typename LookaheadT>
class SimpleDelayModel final : public PlaceDelayModel {
  public:
    explicit SimpleDelayModel(const LookaheadT& router_lookahead)
        : router_lookahead_(router_lookahead) {}

    /// @brief Nothing to compute in this model. all delay information is queried from the router lookahead.
    void compute(RouterDelayProfiler& /*route_profiler*/,
                 const t_placer_opts& /*placer_opts*/,
                 const t_router_opts& /*router_opts*/,
                 int /*longest_length*/) override {}

    float delay(const t_physical_tile_loc& from_loc, int /*from_pin*/, const t_physical_tile_loc& to_loc, int /*to_pin*/) const override {
        const DeviceGrid& grid = g_vpr_ctx.device().grid;
        int from_tile_idx = grid.get_physical_type(from_loc)->index;

        // The cost is used for placement, so the source is on OPINs; thus, we need the minimum delay
        // starting from OPINs, not from channels.
        return router_lookahead_.get_opin_distance_min_delay(from_tile_idx, from_loc, to_loc);
    }

    /**
     * @brief Writes the delays of the model as one table per source tile type and layer pair.
     *
     * Each table has one column per x distance and one row per y distance, like the echo file of
     * DeltaDelayModel. Tile types without output pins are left out, since they are never a source.
     * If the delay does not depend only on the source tile type, the layers and the distance,
     * the file holds a note that says so and no table.
     */
    void dump_echo(std::string filepath) const override;

    void read(const std::string& /*file*/) override {
        VPR_THROW(VPR_ERROR_PLACE,
                  "SimpleDelayModel does not support reading a placement delay lookup: "
                  "it queries the router lookahead directly instead of storing a delay matrix.");
    }

    void write(const std::string& /*file*/) const override {
        VPR_THROW(VPR_ERROR_PLACE,
                  "SimpleDelayModel does not support writing a placement delay lookup: "
                  "it queries the router lookahead directly instead of storing a delay matrix.");
    }

  private:
    /// @brief The router lookahead queried for the minimum delay between locations.
    const LookaheadT& router_lookahead_;
};

template<typename LookaheadT>
void SimpleDelayModel<LookaheadT>::dump_echo(std::string filepath) const {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const DeviceGrid& grid = device_ctx.grid;

    FILE* f = vtr::fopen(filepath.c_str(), "w");
    fprintf(f, "# Simple placement delay model: delays in seconds, taken from the router lookahead.\n");

    if (!router_lookahead_.opin_min_delay_depends_only_on_distance()) {
        fprintf(f, "# No delay table is written. With this device and router lookahead, the delay between two locations\n");
        fprintf(f, "# does not depend only on the tile type of the source, the two layers and the distance.\n");
        if (grid.has_interposer_cuts()) {
            fprintf(f, "# The device has interposer cuts, so the delay also depends on which dice the two locations are on.\n");
        }
        vtr::fclose(f);
        return;
    }

    fprintf(f, "# One table per tile type of the source and per layer pair. Columns are |dx| and rows are |dy|.\n");
    fprintf(f, "# Tile types without output pins are left out.\n");

    const int num_layers = grid.get_num_layers();
    const int width = static_cast<int>(grid.width());
    const int height = static_cast<int>(grid.height());

    for (const t_physical_tile_type& type : device_ctx.physical_tile_types) {
        // The empty type and any other type without output pins is never the source of a connection.
        if (type.num_output_pins == 0) {
            continue;
        }

        for (int from_layer = 0; from_layer < num_layers; ++from_layer) {
            for (int to_layer = 0; to_layer < num_layers; ++to_layer) {
                fprintf(f, "\ntile_type: %s from_layer: %d to_layer: %d\n", type.name.c_str(), from_layer, to_layer);

                fprintf(f, "         ");
                for (int dx = 0; dx < width; ++dx) {
                    fprintf(f, " %14d", dx);
                }
                fprintf(f, "\n");

                // The delay depends only on the distance, so a source at the origin covers every distance on the grid.
                // Nine significant digits are enough to read back the exact float.
                for (int dy = 0; dy < height; ++dy) {
                    fprintf(f, "%9d", dy);
                    for (int dx = 0; dx < width; ++dx) {
                        float delay = router_lookahead_.get_opin_distance_min_delay(type.index, {0, 0, from_layer}, {dx, dy, to_layer});
                        fprintf(f, " %14.8e", delay);
                    }
                    fprintf(f, "\n");
                }
            }
        }
    }

    vtr::fclose(f);
}

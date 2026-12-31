#pragma once

#include "vtr_ndmatrix.h"
#include "router_lookahead.h"
#include "router_lookahead_map_utils.h"

/**
 * @brief A lookahead that can only read a cost map from a file and query it based on distance.
 *
 * SimpleLookahead cannot compute a cost map, instead it can only read a single cost map from an external file.
 * This cost map is similar to that of MapLookahead, and it only refers to channel segments. There is no additional
 * cost map for sources/opins or intra-cluster estimates.
 */
class SimpleLookahead final : public RouterLookahead {
  protected:
    float get_expected_cost(RRNodeId node, RRNodeId target_node, const t_conn_cost_params& params, float R_upstream) const override;
    std::pair<float, float> get_expected_delay_and_cong(RRNodeId from_node, RRNodeId to_node, const t_conn_cost_params& params, float R_upstream) const override;

    void compute(const std::vector<t_segment_inf>& /*segment_inf*/) override {
        VPR_THROW(VPR_ERROR_ROUTE, "SimpleLookahead::compute unsupported, try to load lookahead from a file.");
    }

    void compute_intra_tile() override {
        VPR_THROW(VPR_ERROR_ROUTE, "SimpleLookahead::compute_intra_tile unimplemented");
    }

    void read(const std::string& file) override;

    void read_intra_cluster(const std::string& /*file*/) override {
        VPR_THROW(VPR_ERROR_ROUTE, "SimpleLookahead::read_intra_cluster unimplemented");
    }

    void write(const std::string& file) const override;

    void write_intra_cluster(const std::string& /*file*/) const override {
        VPR_THROW(VPR_ERROR_ROUTE, "SimpleLookahead::write_intra_cluster unimplemented");
    }

  public:
    // Public so SimpleDelayModel can call it through the
    // concrete type statically, without using dynamic dispatch.
    float get_opin_distance_min_delay(int /*physical_tile_idx*/, const t_physical_tile_loc& /*from_loc*/, const t_physical_tile_loc& /*to_loc*/) const override {
        VPR_THROW(VPR_ERROR_ROUTE, "SimpleLookahead::get_opin_distance_min_delay unimplemented");
    }
};

// This is a 5D array storing the cost to travel from an active wire slice (CHANX/CHANY/CHANZ)
// to a point that is dx, dy further, on the target layer.
// [0..num_layers-1][0..num_layers-1][0..num_active_wire_slices-1][0..device_ctx.grid.width()-1][0..device_ctx.grid.height()-1]
typedef vtr::NdMatrix<util::Cost_Entry, 5> t_simple_cost_map;

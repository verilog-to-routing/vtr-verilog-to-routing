#pragma once

#include "rr_graph_view.h"
#include "rr_graph_cost.h"
#include "rr_graph_mp.h"
#include "device_grid.h"

/**
 * @param mp_params Parameters of the message-passing nodes. Their base costs do not depend on
 *                  base_cost_type: a link node costs mp_params.hop_cost and the INJ and EJ nodes
 *                  cost half of mp_params.message_cost each.
 */
void alloc_and_load_rr_indexed_data(const RRGraphView& rr_graph,
                                    const DeviceGrid& grid,
                                    const std::vector<t_segment_inf>& segment_inf,
                                    const std::vector<t_segment_inf>& segment_inf_x,
                                    const std::vector<t_segment_inf>& segment_inf_y,
                                    const std::vector<t_segment_inf>& segment_inf_z,
                                    vtr::vector<RRIndexedDataId, t_rr_indexed_data>& rr_indexed_data,
                                    e_base_cost_type base_cost_type,
                                    const bool echo_enabled,
                                    const char* echo_file_name,
                                    int route_verbosity,
                                    bool device_model_warnings,
                                    const t_mp_rr_params& mp_params = t_mp_rr_params());

std::vector<int> find_ortho_cost_index(const RRGraphView& rr_graph,
                                       const std::vector<t_segment_inf>& segment_inf_x,
                                       const std::vector<t_segment_inf>& segment_inf_y,
                                       e_parallel_axis parallel_axis);

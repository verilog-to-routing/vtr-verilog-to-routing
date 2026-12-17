#pragma once

/**
 * @file rr_graph_masked_ipin_edges.h
 * @brief Connects block input pins to the segments with a partial input <cb> pattern.
 *
 * The wires of such a segment, called a masked segment here, have input taps at only some positions
 * along them. At a given location, only some of the wires in the channel therefore have a tap.
 *
 * The default flow picks the tracks of each pin once per tile type, without knowing which of them
 * have a tap at each location, and then loses the connections to the wires without one. Here, the
 * pins instead pick among the wires which do have a tap, separately at each location.
 *
 * Usage:
 *   1. extract_masked_fc_in() takes the masked segments out of Fc_in, so the default flow skips them.
 *   2. add_masked_ipin_edges() adds the edges, once the nodes of the RR graph exist.
 */

#include <vector>

#include "physical_types.h"
#include "rr_types.h"
#include "vtr_ndmatrix.h"

class DeviceGrid;
class RRGraphBuilder;
class RRGraphView;

/**
 * @brief Moves the Fc_in values of the masked segments out of Fc_in.
 *
 * @param Fc_in       Number of connections of each pin to each segment type
 *                    ([0..num_types-1][0..num_pins-1][0..num_segments-1]).
 *                    Set to 0 for the masked segments.
 * @param types       All physical tile types.
 * @param segment_inf All segment types.
 * @return The values taken out of Fc_in, with the same dimensions, and 0 for the other segments.
 *         Empty if no pin connects to a masked segment.
 */
std::vector<vtr::Matrix<int>> extract_masked_fc_in(std::vector<vtr::Matrix<int>>& Fc_in,
                                                   const std::vector<t_physical_tile_type>& types,
                                                   const std::vector<t_segment_inf>& segment_inf);

/**
 * @brief Adds the edges from the wires of the masked segments to the input pins.
 *
 * @param rr_graph_builder    The RR graph to add the edges to. Its nodes must already exist.
 * @param rr_graph            Read-only view of the same RR graph.
 * @param grid                The device grid.
 * @param segment_inf         All segment types.
 * @param Fc_in_masked        The result of extract_masked_fc_in(). Must not be empty.
 * @param chan_details_x      Segment details of the x-directed channels.
 * @param chan_details_y      Segment details of the y-directed channels.
 * @param wire_to_ipin_switch Architecture switch which connects wires to input pins.
 * @param directionality      Whether the wires are unidirectional or bidirectional.
 * @return The number of edges added.
 */
int add_masked_ipin_edges(RRGraphBuilder& rr_graph_builder,
                          const RRGraphView& rr_graph,
                          const DeviceGrid& grid,
                          const std::vector<t_segment_inf>& segment_inf,
                          const std::vector<vtr::Matrix<int>>& Fc_in_masked,
                          const t_chan_details& chan_details_x,
                          const t_chan_details& chan_details_y,
                          int wire_to_ipin_switch,
                          e_directionality directionality);

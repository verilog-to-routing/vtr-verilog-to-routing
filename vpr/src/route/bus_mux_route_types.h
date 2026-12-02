#pragma once
/**
 * @file
 * @brief Routing state and control-congestion handling for bus-based multiplexers.
 *
 * A bus multiplexer (`bus="true"`) uses a single select signal to route an
 * entire multi-bit bus at once, meaning all routed output bits must draw from
 * the same input set. However, lowering the pb graph into the routing-resource
 * (RR) graph splits the mux into independent single-pin edges. This module
 * tracks the state required by the flat router to enforce the shared-select
 * constraint across those individual edges.
 *
 * @section bus_mux_terms Terminology
 * Given the following 8-bit, 3-to-1 bus multiplexer:
 * @code{.xml}
 * <mux name="m" input="X.a[7:0] X.b[7:0] X.c[7:0]" output="Y.in[7:0]" bus="true"/>
 * @endcode
 * - **Input set** (`t_pb_graph_edge::driver_set`): One candidate input bus
 *   (`X.a`, `X.b`, or `X.c`). The example contains 3 input sets.
 * - **Output bit**: An individual output pin (`Y.in[0]` through `Y.in[7]`).
 *   The example contains 8 output bits.
 * - **Bus-mux edge**: A single-pin RR edge connecting one bit of an input set
 *   to its corresponding output bit (e.g., `X.a[0]` to `Y.in[0]`). The example
 *   contains 3 * 8 = 24 bus-mux edges, with 3 candidate edges per output bit.
 *
 * Only output bits and bus-mux edges present in the RR graph are tracked.
 *
 * @section bus_mux_congestion Control Congestion and Cost Formulation
 * A bus multiplexer is **control congested** whenever its routed output bits
 * use more than one input set. A legal routing contains no control-congested
 * multiplexers. Similar to Pathfinder wire congestion, control congestion is
 * resolved iteratively using present and historical cost terms:
 *
 * - **Occupancy and present cost**: `t_bus_mux_route_inf::set_occ` tracks the
 *   number of routed output bits currently using each input set. The present
 *   cost of a bus-mux edge scales with the combined occupancy of all *other*
 *   input sets—representing the number of bits that must reroute for the mux
 *   to converge on that edge's input set.
 * - **Historical cost (`t_bus_mux_route_inf::edge_acc_cost`)**: Present cost
 *   alone can stall when a majority of bits occupy one input set (keeping its
 *   present cost low) while a minority of bits on another set cannot reroute.
 *   Each bus-mux edge therefore maintains a multiplicative history factor.
 *   While a mux is control congested, `edge_acc_cost` increases every routing
 *   iteration on occupied edges and remains unchanged on unoccupied edges. This
 *   progressively penalizes bits for remaining on their current edges until the
 *   movable bits switch input sets.
 * - **Per-edge granularity**: History must be tracked per edge rather than per
 *   input set. A set-level history penalty would also penalize unoccupied edges
 *   belonging to the majority input set, raising the cost for minority bits
 *   attempting to switch onto that set.
 * - **History decay**: Once a mux uses at most one input set, `edge_acc_cost`
 *   decays back toward 1.0. Unlike RR-node history, which reflects persistent
 *   physical routing demand, bus-mux history reflects a transient select
 *   conflict and must decay so it does not bias future input-set selection.
 */
#include <algorithm>
#include <string>
#include <vector>

#include "clustered_netlist_fwd.h"
#include "physical_types.h"
#include "rr_graph_fwd.h"
#include "vtr_assert.h"
#include "vtr_strong_id.h"
#include "vtr_util.h"

/// @brief Identifies one bus-based mux instance of the routing resource graph.
typedef vtr::StrongId<struct bus_mux_id_tag> BusMuxId;

/// @brief Identity of one bus-based mux instance: its <mux> tag and the pb instance that owns it.
struct t_bus_mux_key {
    const t_interconnect* interconnect = nullptr;
    const t_pb_graph_node* owner = nullptr;

    bool operator==(const t_bus_mux_key& other) const {
        return interconnect == other.interconnect && owner == other.owner;
    }
};

/// @brief One bus-based mux instance in the routing resource graph (one per mux per cluster).
struct t_rr_bus_mux {
    /// @brief Cluster the mux belongs to (for messages).
    ClusterBlockId cluster;
    /// @brief The <mux> tag of the architecture.
    const t_interconnect* interconnect = nullptr;
    /// @brief pb_graph_node whose mode contains the mux.
    const t_pb_graph_node* owner = nullptr;
    /// @brief Number of input buses the mux can select from.
    int num_sets = 0;

    /// @brief Number of mux output bits present in the RR graph.
    int num_bits = 0;

    /// @brief Describe the mux and its owner, e.g. "'a2a' in one_mult_27x27[0]".
    std::string describe() const {
        return vtr::string_fmt("'%s' in %s[%d]",
                               interconnect->name.c_str(),
                               owner->pb_type->name,
                               owner->placement_index);
    }
};

/// @brief The mux, input set and output bit an rr edge belongs to, see find_bus_mux_edge().
struct t_bus_mux_edge {
    BusMuxId mux_id;
    int set;
    /// @brief Index of the output bit the edge drives [0..t_rr_bus_mux::num_bits-1].
    int bit;
};

/// @brief An rr edge implementing one bit of a bus-based mux, seen from the mux output node.
struct t_rr_bus_mux_in_edge {
    RRNodeId from_node;
    int set;
};

/// @brief The bus-mux edges ending at one output bit of a bus-based mux.
struct t_rr_bus_mux_out_node {
    /// @brief The mux this output bit belongs to.
    BusMuxId mux_id;
    /// @brief Index of this output bit in its mux [0..t_rr_bus_mux::num_bits-1].
    int bit = -1;
    /// @brief The edges driving this output bit, one per input set present in the rr graph.
    std::vector<t_rr_bus_mux_in_edge> in_edges;
};

/// @brief Routing state of one bus-based mux instance.
struct t_bus_mux_route_inf {
    /// @brief Routed bit counts indexed by input set [0..num_sets-1].
    std::vector<int> set_occ;

    /// @brief Route-tree uses of each bus-mux edge, indexed by edge_index(bit, set).
    std::vector<int> edge_occ;

    /// @brief History cost of each bus-mux edge, indexed by edge_index(bit, set).
    ///
    /// Initialized to 1 and updated by pathfinder_update_bus_mux_acc_cost().
    std::vector<float> edge_acc_cost;

    /// @brief Initialize per-set and per-edge occupancy to zero and edge history costs to 1.
    void init(int num_sets, int num_bits) {
        set_occ.assign(num_sets, 0);
        edge_occ.assign((size_t)num_sets * num_bits, 0);
        edge_acc_cost.assign((size_t)num_sets * num_bits, 1.f);
    }

    /// @brief Clear per-set and per-edge occupancy while preserving edge history costs.
    void clear_occ() {
        std::fill(set_occ.begin(), set_occ.end(), 0);
        std::fill(edge_occ.begin(), edge_occ.end(), 0);
    }

    /// @brief Return the index of input set `set` and output bit `bit` in the per-edge vectors.
    size_t edge_index(int bit, int set) const {
        VTR_ASSERT_SAFE(bit >= 0 && set >= 0 && (size_t)set < set_occ.size());
        size_t index = (size_t)bit * set_occ.size() + set;
        VTR_ASSERT_SAFE(index < edge_occ.size());
        return index;
    }

    /// @brief Count input sets driving at least one bit.
    int num_sets_in_use() const {
        int num_in_use = 0;
        for (int occ : set_occ) {
            if (occ > 0) {
                num_in_use++;
            }
        }
        return num_in_use;
    }

    /// @brief Whether the mux uses more than one input set.
    bool is_control_congested() const {
        return num_sets_in_use() > 1;
    }

    /// @brief Count bits that must change inputs if the mux selects set.
    int bits_on_other_sets(int set) const {
        int num_bits = 0;
        for (size_t other_set = 0; other_set < set_occ.size(); other_set++) {
            if ((int)other_set != set) {
                num_bits += set_occ[other_set];
            }
        }
        return num_bits;
    }
};

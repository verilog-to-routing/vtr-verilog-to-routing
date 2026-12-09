#pragma once

#include <map>
#include <unordered_set>

#include "atom_netlist_fwd.h"
#include "clustered_netlist.h"
#include "context.h"
#include "vtr_vector.h"

/**
 * @brief State relating to clustering
 *
 * This should contain only data structures that describe the current
 * clustering/packing, or related clusterer/packer algorithmic state.
 */
struct ClusteringContext : public Context {
    /********************************************************************
     * CLB Netlist
     ********************************************************************/

    /// @brief New netlist class derived from Netlist
    ClusteredNetlist clb_nlist;

    /// @brief Database for nets of each clb block pin after routing stage.
    ///  - post_routing_clb_pin_nets:
    ///     mapping of pb_type pins to clustered net ids.
    ///  - pre_routing_net_pin_mapping:
    ///     a copy of mapping for current pb_route index to previous pb_route index
    ///     Record the previous pin mapping for finding the correct pin index during
    ///     timing analysis.
    std::map<ClusterBlockId, std::map<int, ClusterNetId>> post_routing_clb_pin_nets;
    std::map<ClusterBlockId, std::map<int, int>> pre_routing_net_pin_mapping;

    /// @brief A vector of unordered_sets of AtomBlockIds that are inside each
    ///        clustered block [0 .. num_clustered_blocks-1]
    /// This is populated when the packing is loaded.
    vtr::vector<ClusterBlockId, std::unordered_set<AtomBlockId>> atoms_lookup;
};

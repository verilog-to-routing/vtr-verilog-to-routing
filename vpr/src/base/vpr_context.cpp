/**
 * @file
 * @author  Alex Singer
 * @date    February 2025
 * @brief   Implementation of the more complicated context member functions.
 *          These are methods used to initialize / clean the contexts.
 */

#include "vpr_context.h"
#include "atom_context.h"
#include "clustering_context.h"
#include "device_context.h"
#include "floorplanning_context.h"
#include "noc_context.h"
#include "packing_multithreading_context.h"
#include "placement_context.h"
#include "power_context.h"
#include "routing_context.h"
#include "server_context.h"
#include "timing_context.h"
#include <memory>
#include "compressed_grid.h"
#include "clock_connection_builders.h"
#include "clock_network_builders.h"
#include "globals.h"
#include "noc_routing.h"
#include "route_common.h"
#include "physical_types.h"
#include "place_constraints.h"
#include "place_macro.h"
#include "vpr_types.h"
#include "vtr_memory.h"

DeviceContext::~DeviceContext() = default;

PlacementContext::~PlacementContext() = default;

NocContext::~NocContext() = default;

struct VprContext::t_contexts {
    DeviceContext device;
    AtomContext atom;
    TimingContext timing;
    PowerContext power;
    ClusteringContext clustering;
    PlacementContext placement;
    RoutingContext routing;
    FloorplanningContext constraints;
    NocContext noc;
#ifndef NO_SERVER
    ServerContext server;
#endif // NO_SERVER
    PackingMultithreadingContext packing_multithreading;
};

// Note: The contexts are value-initialized (by the "()"), so members without an initializer start out zeroed. Contexts rely
// on this, and must therefore not have user-provided default constructors.
VprContext::VprContext()
    : contexts_(new t_contexts())
    , device_(contexts_->device)
    , atom_(contexts_->atom)
    , timing_(contexts_->timing)
    , power_(contexts_->power)
    , clustering_(contexts_->clustering)
    , placement_(contexts_->placement)
    , routing_(contexts_->routing)
    , constraints_(contexts_->constraints)
    , noc_(contexts_->noc)
#ifndef NO_SERVER
    , server_(contexts_->server)
#endif // NO_SERVER
    , packing_multithreading_(contexts_->packing_multithreading) {
}

VprContext::~VprContext() {
    delete contexts_;
}

void FloorplanningContext::update_floorplanning_context_post_pack() {
    // Initialize the cluster_constraints using the constraints loaded from the
    // user and clustering generated from packing.
    load_cluster_constraints();
}

void FloorplanningContext::update_floorplanning_context_pre_place(const PlaceMacros& place_macros) {
    // Go through cluster blocks to calculate the tightest placement
    // floorplan constraint for each constrained block.
    propagate_place_constraints(place_macros);

    // Compute and store compressed floorplanning constraints.
    alloc_and_load_compressed_cluster_constraints();
}

void FloorplanningContext::clean_floorplanning_context_post_place() {
    // The cluster constraints are loaded in propagate_place_constraints and are
    // not used outside of placement.
    vtr::release_memory(cluster_constraints);

    // The compressed cluster constraints are loaded in alloc_and_load_compressed
    // cluster_constraints and are not used outside of placement.
    vtr::release_memory(compressed_cluster_constraints);
}

void PlacementContext::init_placement_context(const std::vector<t_direct_inf>& directs) {
    const AtomContext& atom_ctx = g_vpr_ctx.atom();
    const ClusteringContext& cluster_ctx = g_vpr_ctx.clustering();
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const FloorplanningContext& floorplanning_ctx = g_vpr_ctx.floorplanning();

    compressed_block_grids = create_compressed_block_grids();

    // Alloc and load the placement macros.
    place_macros = std::make_unique<PlaceMacros>(directs,
                                                 device_ctx.physical_tile_types,
                                                 cluster_ctx.clb_nlist,
                                                 atom_ctx.netlist(),
                                                 atom_ctx.lookup(),
                                                 floorplanning_ctx.relative_macros);
}

void PlacementContext::clean_placement_context_post_place() {
    // The compressed block grids are currently only used during placement.
    vtr::release_memory(compressed_block_grids);
}

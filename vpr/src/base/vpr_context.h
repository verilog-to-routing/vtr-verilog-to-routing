#pragma once

#include "context.h"

struct AtomContext;
struct ClusteringContext;
struct DeviceContext;
struct FloorplanningContext;
struct NocContext;
struct PackingMultithreadingContext;
struct PlacementContext;
struct PowerContext;
struct RoutingContext;
struct ServerContext;
struct TimingContext;

/**
 * @brief This object encapsulates VPR's state.
 *
 * There is typically a single instance which is
 * accessed via the global variable g_vpr_ctx (see globals.h/.cpp).
 *
 * It is divided up into separate sub-contexts of logically related data structures.
 *
 * Each sub-context can be accessed via member functions which return a reference to the sub-context:
 *  - The default the member function (e.g. device()) return an const (immutable) reference providing
 *    read-only access to the context. This should be the preferred form, as the compiler will detect
 *     unintentional state changes.
 *  - The 'mutable' member function (e.g. mutable_device()) will return a non-const (mutable) reference
 *    allowing modification of the context. This should only be used on an as-needed basis.
 *
 * Typical usage in VPR would be to call the appropriate accessor to get a reference to the context of
 * interest, and then operate on it.
 *
 *
 * For example if we were performing an action which required access to the current placement, we would do:
 *
 * ```
 *    void my_analysis_algorithm() {
 *        //Get read-only access to the placement
 *        auto& place_ctx = g_vpr_ctx.placement();
 *
 *        //Do something that depends on (but does not change)
 *        //the current placement...
 *
 *    }
 * ```
 * <!-- NOTE: Markdown ``` are used to display the code properly in the documentation -->
 *
 * If we needed to modify the placement (e.g. we were implementing another placement algorithm) we would do:
 *
 * ```
 *    void my_placement_algorithm() {
 *        //Get read-write access to the placement
 *        auto& place_ctx = g_vpr_ctx.mutable_placement();
 *
 *        //Do something that modifies the placement
 *        //...
 *    }
 * ```
 *
 *
 * @note This header only forward declares the sub-contexts, so that code which only needs one of them does not pay to
 *       compile all of the others. Include the header of each sub-context you access (e.g. device_context.h to use
 *       g_vpr_ctx.device()).
 *
 * @note The returned contexts are not copyable, so they must be taken by reference.
 */
class VprContext : public Context {
  public:
    VprContext();
    ~VprContext();
    VprContext(const VprContext&) = delete;
    VprContext& operator=(const VprContext&) = delete;

    const AtomContext& atom() const { return atom_; }
    AtomContext& mutable_atom() { return atom_; }

    const DeviceContext& device() const { return device_; }
    DeviceContext& mutable_device() { return device_; }

    const TimingContext& timing() const { return timing_; }
    TimingContext& mutable_timing() { return timing_; }

    const PowerContext& power() const { return power_; }
    PowerContext& mutable_power() { return power_; }

    const ClusteringContext& clustering() const { return clustering_; }
    ClusteringContext& mutable_clustering() { return clustering_; }

    const PlacementContext& placement() const { return placement_; }
    PlacementContext& mutable_placement() { return placement_; }

    const RoutingContext& routing() const { return routing_; }
    RoutingContext& mutable_routing() { return routing_; }

    const FloorplanningContext& floorplanning() const { return constraints_; }
    FloorplanningContext& mutable_floorplanning() { return constraints_; }

    const NocContext& noc() const { return noc_; }
    NocContext& mutable_noc() { return noc_; }

    const PackingMultithreadingContext& packing_multithreading() const { return packing_multithreading_; }
    PackingMultithreadingContext& mutable_packing_multithreading() { return packing_multithreading_; }

#ifndef NO_SERVER
    const ServerContext& server() const { return server_; }
    ServerContext& mutable_server() { return server_; }
#endif // NO_SERVER

  private:
    /// Storage for all the contexts. Only defined in vpr_context.cpp, so that this header does not need their definitions.
    struct t_contexts;

    t_contexts* contexts_; ///< Owned by this class.

    // References into contexts_, so that the accessors above can be inlined.
    DeviceContext& device_;
    AtomContext& atom_;
    TimingContext& timing_;
    PowerContext& power_;
    ClusteringContext& clustering_;
    PlacementContext& placement_;
    RoutingContext& routing_;
    FloorplanningContext& constraints_;
    NocContext& noc_;
#ifndef NO_SERVER
    ServerContext& server_;
#endif // NO_SERVER
    PackingMultithreadingContext& packing_multithreading_;
};

#pragma once

#include <memory>

#include "atom_netlist_fwd.h"
#include "clustered_netlist_fwd.h"
#include "net_pin_timing_invalidator_fwd.h"
#include "routing_netlist_fwd.h"
#include "timing_info_fwd.h"
#include "vpr_types.h"

class AtomLookup;
class ClusteredPinAtomPinsLookup;

/** Make NetPinTimingInvalidator a virtual class since it does nothing for the general case of non-incremental
 * timing updates. It should really be templated on the type of timing update to not pay the cost for vtable
 * lookups, but this is the best approach without putting a template on every function which uses this machine.
 *
 * The invalidator is templated on the type of the IDs of the pins it invalidates, so it only accepts pins of
 * the netlist it was built for: placement uses the invalidator of the pins of the clustered netlist
 * (ClusterPinTimingInvalidator) and routing the invalidator of the pins of a routing netlist
 * (RoutingPinTimingInvalidator). */
template<typename PinId>
class NetPinTimingInvalidator {
  public:
    virtual ~NetPinTimingInvalidator() = default;

    /** Invalidates all timing edges associated with the connection driving the specified pin.
     * Is concurrently safe. */
    virtual void invalidate_connection(PinId pin) = 0;

    /** Resets invalidation state for this class
     * Not concurrently safe! */
    virtual void reset() = 0;
};

/** Make a ClusterPinTimingInvalidator for the pins of the clustered netlist depending on update_type.
 * Will return a NoopInvalidator if it's not INCREMENTAL. */
std::unique_ptr<ClusterPinTimingInvalidator> make_net_pin_timing_invalidator(
    e_timing_update_type update_type,
    const ClusteredNetlist& clb_nlist,
    const ClusteredPinAtomPinsLookup& clb_atom_pin_lookup,
    const AtomNetlist& atom_nlist,
    const AtomLookup& atom_lookup,
    const std::shared_ptr<TimingInfo>& timing_info);

/** Make a RoutingPinTimingInvalidator for the pins of a routing netlist depending on update_type.
 * Will return a NoopInvalidator if it's not INCREMENTAL. */
std::unique_ptr<RoutingPinTimingInvalidator> make_net_pin_timing_invalidator(
    e_timing_update_type update_type,
    const RoutingNetlist& net_list,
    const ClusteredPinAtomPinsLookup& clb_atom_pin_lookup,
    const AtomNetlist& atom_nlist,
    const AtomLookup& atom_lookup,
    const std::shared_ptr<TimingInfo>& timing_info);

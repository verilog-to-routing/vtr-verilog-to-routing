#pragma once
/**
 * @file
 * @brief Forward declarations of the invalidators of the timing edges of the pins of a netlist.
 */

#include "clustered_netlist_fwd.h"
#include "routing_netlist_fwd.h"

template<typename PinId>
class NetPinTimingInvalidator;

/// @brief Invalidator of the timing edges of the pins of the clustered netlist (used by placement)
using ClusterPinTimingInvalidator = NetPinTimingInvalidator<ClusterPinId>;

/// @brief Invalidator of the timing edges of the pins of a routing netlist (used by routing)
using RoutingPinTimingInvalidator = NetPinTimingInvalidator<RoutingPinId>;

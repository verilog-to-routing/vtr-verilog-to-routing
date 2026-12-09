#pragma once

#include <memory>

#include "context.h"
#include "noc_storage.h"
#include "noc_traffic_flows.h"

class NocRouting;

/**
 * @brief State of the Network on Chip (NoC)
 *
 * This should only contain data structures related to describing the
 * NoC within the device.
 */
struct NocContext : public Context {
    ~NocContext(); // Out-of-line, since some members are owning pointers to forward declared types.

    /**
     * @brief A model of the NoC
     *
     * Contains all the routers and links that make up the NoC. The routers contain
     * information regarding the physical tile positions they represent. The links
     * define the connections between every router (topology) and also metrics that describe its
     * "usage".
     *
     *
     * The NoC model is created once from the architecture file description.
     */
    NocStorage noc_model;

    /**
     * @brief Stores all the communication happening between routers in the NoC
     *
     * Contains all of the traffic flows that describe which pairs of logical routers are
     * communicating and also some metrics and constraints on the data transfer between the two routers.
     *
     *
     * This is created from a user supplied .flows file.
     */
    NocTrafficFlows noc_traffic_flows_storage;

    /**
     * @brief Contains the packet routing algorithm used by the NoC.
     *
     * This should be used to route traffic flows within the NoC.
     *
     * This is created from a user supplied command line option "--noc_routing_algorithm"
     */
    std::unique_ptr<NocRouting> noc_flows_router;
};

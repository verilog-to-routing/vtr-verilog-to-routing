#pragma once

#include <mutex>

#include "clustered_netlist_fwd.h"
#include "context.h"
#include "vtr_vector.h"

/**
 * @brief State relating to packing multithreading
 *
 * This contains data structures to synchronize multithreading of packing iterative improvement.
 */
struct PackingMultithreadingContext : public Context {
    vtr::vector<ClusterBlockId, bool> clb_in_flight;
    vtr::vector<ClusterBlockId, std::mutex> mu;
};

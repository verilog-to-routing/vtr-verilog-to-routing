#pragma once

#ifndef NO_SERVER

#include <cstddef>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "context.h"
#include "gateio.h"
#include "taskresolver.h"
#include "tatum/report/TimingPath.hpp"

class SetupHoldTimingInfo;
class PostClusterDelayCalculator;

/**
 * @brief State relating to server mode
 *
 * This should contain only data structures that
 * relate to the vpr server state.
 */
struct ServerContext : public Context {
    /**
     * @brief \ref server::GateIO.
     */
    server::GateIO gate_io;

    /**
     * @brief \ref server::TaskResolver.
     */
    server::TaskResolver task_resolver;

    /**
     * @brief Stores the critical path items.
     *
     * This value is used when rendering the critical path by the selected index.
     * Once calculated upon request, it provides the value for a specific critical path
     * to be rendered upon user request.
     */
    std::vector<tatum::TimingPath> crit_paths;

    /**
     * @brief Stores the selected critical path elements.
     *
     * This value is used to render the selected critical path elements upon client request.
     * The std::map key plays role of path index, where the element indexes are stored as std::set.
     */
    std::map<std::size_t, std::set<std::size_t>> crit_path_element_indexes;

    /**
     * @brief Stores the flag indicating whether to draw the critical path contour.
     *
     * If True, the entire path will be rendered with some level of transparency, regardless of the selection of path elements. However, selected path elements will be drawn in full color.
     * This feature is helpful in visual debugging, to see how the separate path elements are mapped into the whole path.
     */
    bool draw_crit_path_contour = false;

    /**
     * @brief Reference to the SetupHoldTimingInfo calculated during the routing stage.
     */
    std::shared_ptr<SetupHoldTimingInfo> timing_info;

    /**
     * @brief Reference to the PostClusterDelayCalculator calculated during the routing stage.
     */
    std::shared_ptr<PostClusterDelayCalculator> routing_delay_calc;
};

#endif // NO_SERVER

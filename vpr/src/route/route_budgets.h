#pragma once
/*Defines the route_budgets class that contains the minimum, maximum,
 * target, upper bound, and lower bound budgets. These information are
 * used by the router to optimize for hold time. */

#include <vector>
#include <queue>
#include <limits>
#include "routing_netlist_fwd.h"
#include "RoutingDelayCalculator.h"
#include "clustered_netlist_utils.h"
#include "timing_info.h"

enum analysis_type {
    SETUP,
    HOLD
};

enum slack_allocated_type {
    POSITIVE,
    NEGATIVE,
    BOTH
};

#define UNINITIALIZED_PATH_DELAY (-2)
class route_budgets {
  public:
    route_budgets(const RoutingNetlist& net_list);

    route_budgets(std::vector<std::vector<float>> net_delay);

    virtual ~route_budgets();

    /*getter functions*/
    float get_delay_target(RoutingNetId net_id, int ipin);
    float get_min_delay_budget(RoutingNetId net_id, int ipin);
    float get_max_delay_budget(RoutingNetId net_id, int ipin);
    float get_crit_short_path(RoutingNetId net_id, int ipin);
    bool if_set() const;

    /**
     * @brief Returns true if RCV is enabled for the given connection,
     *        specified by its net_id and ipin.
     */
    bool should_use_rcv(RoutingNetId net_id, int ipin) const;

    /**
     * @brief Enables RCV for every connection whose hold slack is negative,
     *        and marks its net for rerouting. Connections are never disabled
     *        once enabled, so a fixed connection is not rerouted back onto a
     *        short path that violates hold again.
     */
    void enable_rcv_on_hold_violations(std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                       const ClusteredPinAtomPinsLookup& netlist_pin_lookup);

    /*main loader function*/
    void load_route_budgets(NetPinsMatrix<float>& net_delay,
                            std::shared_ptr<SetupHoldTimingInfo> timing_info,
                            const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                            const t_router_opts& router_opts);

    /*debugging tools*/
    void print_route_budget(std::string filename, NetPinsMatrix<float>& net_delay);

    /*lower budgets during congestion*/
    void update_congestion_times(RoutingNetId net_id);
    bool increase_min_budgets_if_struggling(float delay_decrement, std::shared_ptr<SetupHoldTimingInfo> timing_info, float worst_neg_slack, const ClusteredPinAtomPinsLookup& netlist_pin_lookup);
    void increase_short_crit(RoutingNetId net_id, float delay_decs);
    void not_congested_this_iteration(RoutingNetId net_id);

    bool get_should_reroute(RoutingNetId net_id);
    void set_should_reroute(RoutingNetId net_id, bool value);
    int get_hold_fac(RoutingNetId net_id);
    void set_hold_fac(RoutingNetId net_id, int value);

    /*One-shot reroute request, independent of get/set_should_reroute's hold-slack gating.
     * Used to force clock connections through the router once their skew budgets are (re)computed,
     * since otherwise an already-legally-routed, non-critical net is never revisited. */
    bool get_should_reroute_for_skew(RoutingNetId net_id) const;
    void set_should_reroute_for_skew(RoutingNetId net_id, bool value);

  private:
    /*For allocating and freeing memory*/
    void free_budgets();
    void alloc_budget_memory();
    void load_initial_budgets();

    /*different ways to set route budgets*/
    void allocate_slack_using_delays_and_criticalities(NetPinsMatrix<float>& net_delay,
                                                       std::shared_ptr<SetupTimingInfo> timing_info,
                                                       const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                                       const t_router_opts& router_opts);
    void allocate_slack_using_weights(NetPinsMatrix<float>& net_delay, const ClusteredPinAtomPinsLookup& netlist_pin_lookup, bool negative_hold_slack);

    /**
     * @brief Sets RCV delay targets on the connections of clock nets to clock pins, to reduce the
     *        clock skew within and between clock domains which have timing paths between them.
     *        All other connections do not use RCV.
     *
     *  @param net_delay
     *      The current (max) delay of every connection, from the first routing iteration.
     *  @param timing_info
     *      Setup and hold timing information which has been updated for the current routing.
     *  @param netlist_pin_lookup
     *      Lookup from clustered netlist pins to the atom pins they connect to.
     *  @param route_verbosity
     *      The router's verbosity. The clock domain groups and their targets are printed when it
     *      is greater than 1.
     */
    void set_low_skew_clock_budgets(NetPinsMatrix<float>& net_delay,
                                    const SetupHoldTimingInfo& timing_info,
                                    const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                    int route_verbosity);

    /**
     * @brief One pass of minimax-PERT slack allocation. Each connection c gets slack in
     *        proportion to its share of its path's delay:
     *        net_delay(c) * path_slack(c) / total_path_delay(c).
     *
     * setup adds this amount to the budget; hold subtracts it. Callers repeat the pass,
     * re-running STA on @p temp_budgets each time, until the return value is below a threshold.
     *
     * @param orig_timing_info   STA on routed delays; gives the total path delay through each connection.
     * @param timing_info        STA on the current budgets; gives the slack that gets allocated.
     * @param temp_budgets       Budgets to update in place (delay_max_budget or delay_min_budget).
     * @param net_delay          Routed delay of each connection, used as its weight.
     * @param netlist_pin_lookup Clustered-to-atom pin lookup.
     * @param analysis_type      SETUP (long-path slack) or HOLD (short-path slack).
     * @param keep_in_bounds     Clamp budgets to [delay_lower_bound, delay_upper_bound].
     * @param slack_type         Update only connections with POSITIVE or NEGATIVE slack, or BOTH.
     * @return Largest absolute budget change in this pass, in seconds.
     */
    float minimax_PERT(std::shared_ptr<SetupHoldTimingInfo> orig_timing_info,
                       std::shared_ptr<SetupHoldTimingInfo> timing_info,
                       NetPinsMatrix<float>& temp_budgets,
                       NetPinsMatrix<float>& net_delay,
                       const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                       analysis_type analysis_type,
                       bool keep_in_bounds,
                       slack_allocated_type slack_type = BOTH);

    void process_negative_slack_using_minimax(NetPinsMatrix<float>& net_delay, const ClusteredPinAtomPinsLookup& netlist_pin_lookup);

    /*Perform static timing analysis*/
    std::shared_ptr<SetupHoldTimingInfo> perform_sta(NetPinsMatrix<float>& temp_budgets);

    /*checks*/
    void keep_budget_in_bounds(NetPinsMatrix<float>& temp_budgets);
    void keep_budget_in_bounds(NetPinsMatrix<float>& temp_budgets, RoutingNetId net_id, RoutingPinId ipin);
    void keep_min_below_max_budget();
    void check_if_budgets_in_bounds();
    void check_if_budgets_in_bounds(RoutingNetId net_id, RoutingPinId pin_id);
    void keep_budget_above_value(NetPinsMatrix<float>& temp_budgets, float bottom_range);

    /*helper functions*/
    float calculate_clb_pin_slack(RoutingNetId net_id,
                                  int ipin,
                                  std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                  const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                  analysis_type type,
                                  AtomPinId& atom_pin);

    float get_total_path_delay(std::shared_ptr<const tatum::SetupHoldTimingAnalyzer> timing_analyzer,
                               analysis_type analysis_type,
                               RoutingNetId net_id,
                               int ipin,
                               AtomPinId& atom_pin);
    void set_min_max_budgets_equal();
    std::shared_ptr<RoutingDelayCalculator> get_routing_calc(NetPinsMatrix<float>& net_delay);
    void calculate_delay_targets();
    void calculate_delay_targets(RoutingNetId net_id, RoutingPinId pin_id);
    tatum::EdgeId get_edge_from_nets(RoutingNetId net_id, int ipin);
    /**
     * @brief Sets the RCV flag of every sink connection on every net to the same value.
     *
     * The source pin entry (index 0) of each net is always set to false, whatever
     * @p flag is, because RCV only applies to sink connections.
     *
     * @note use_rcv must already be allocated (see alloc_budget_memory()).
     *
     * @param flag True to route every connection with RCV, false to turn RCV off everywhere.
     */
    void set_rcv_flag_for_all(bool flag);

    /*debugging tools*/
    void print_temporary_budgets_to_file(NetPinsMatrix<float>& temp_budgets) const;

    /*Budget variables*/
    NetPinsMatrix<float> delay_min_budget;  //[0..num_nets][0..clb_net[inet].pins]
    NetPinsMatrix<float> delay_max_budget;  //[0..num_nets][0..clb_net[inet].pins]
    NetPinsMatrix<float> delay_target;      //[0..num_nets][0..clb_net[inet].pins]
    NetPinsMatrix<float> delay_lower_bound; //[0..num_nets][0..clb_net[inet].pins]
    NetPinsMatrix<float> delay_upper_bound; //[0..num_nets][0..clb_net[inet].pins]
    NetPinsMatrix<float> short_path_crit;   //[0..num_nets][0..clb_net[inet].pins]

    /// Per-connection flag to signify if RCV should be used for that connection.
    /// Connections are uniquely identified by their sink pins. Driver pins are
    /// set to reasonable values, but go unused by the RCV code.
    /// NOTE: Used uint8_t since bool does not work with NetPinsMatrix currently.
    NetPinsMatrix<uint8_t> use_rcv; //[0..num_nets][0..clb_net[inet].pins]

    NetPinsMatrix<float> total_path_delays_hold;
    NetPinsMatrix<float> total_path_delays_setup;

    /*used to keep count the number of continuous time this node was congested*/
    vtr::vector<RoutingNetId, int> num_times_congested; //[0..num_nets]
    std::queue<float> negative_hold_slacks;
    /// @brief best (least negative) hold slack seen so far, used to detect when RCV stops making progress
    float best_hold_slack_ = -std::numeric_limits<float>::infinity();

    const RoutingNetlist& net_list_;

    /*budgets only valid when loaded*/
    bool set;

    /*flag to reroute each net for hold violation*/
    std::map<RoutingNetId, bool> should_reroute_for_hold;
    std::map<RoutingNetId, int> hold_fac;

    /*flag to force a one-shot reroute of a net after its skew budgets are (re)computed*/
    std::map<RoutingNetId, bool> should_reroute_for_skew;
};

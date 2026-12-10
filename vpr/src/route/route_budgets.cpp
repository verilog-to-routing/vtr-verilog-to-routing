/* This loads and manipulates the routing budgets. The budgets can be set
 * using different algorithms. The user chooses which algorithm to use using
 * the --routing_budgets_algorithm option. The minimax-PERT algorithm [H. Youssef,
 * R. B. Lin and E. Shragowitz, "Bounds on net delays for VLSI circuits,"
 * in IEEE Transactions on Circuits and Systems II: Analog and Digital Signal
 * Processing, vol. 39, no. 11, pp. 815-824, Nov 1992.] uses weights
 * and slacks to calculate how much slack to allocate each connection. Slack
 * allocated = slack * weight / max_weight_of_all_paths_through_the_connection.
 * The weight here is the delay of the connection. The other method of slack allocating
 * is to set the max budgets as a scale of the delays by the pin criticality, and setting
 * the min budgets to zero.
 * This is implemented in order to consider hold time during routing.
 * With these minimum and maximum budgets, a target budget is found using RCV
 * (R. Fung, V. Betz and W. Chow, "Slack Allocation and Routing to Improve
 * FPGA Timing While Repairing Short-Path Violations," in IEEE Transactions
 * on Computer-Aided Design of Integrated Circuits and Systems, vol. 27, no. 4, pp. 686-697, April 2008.)
 * The routing cost function tries to get the delay closest to the target.
 */

#include <algorithm>
#include "vpr_context.h"
#include <fstream>
#include "vpr_error.h"
#include "globals.h"
#include "tatum/TimingGraphFwd.hpp"
#include "tatum/TimingGraphFwd.hpp"

#include "vtr_assert.h"
#include "concrete_timing_info.h"
#include "route_budgets.h"
#include "vtr_memory.h"
#include "vtr_time.h"

#include <limits>
#include <map>
#include <optional>

#include "clock_domain_groups.h"
#include "tatum/TimingGraph.hpp"
#include "tatum/TimingConstraints.hpp"
#include "vtr_util.h"
#include "vtr_vector.h"

#define SHORT_PATH_EXP 0.5

route_budgets::route_budgets(const RoutingNetlist& net_list)
    : net_list_(net_list)
    , set(false) {
}

route_budgets::~route_budgets() {
    free_budgets();
}

void route_budgets::free_budgets() {
    /*Free associated budget memory if set
     * if not set, only free the chunk memory that wasn't used*/
    if (set) {
        vtr::release_memory(delay_min_budget);
        vtr::release_memory(delay_max_budget);
        vtr::release_memory(delay_target);
        vtr::release_memory(delay_lower_bound);
        vtr::release_memory(delay_upper_bound);
        vtr::release_memory(short_path_crit);
        vtr::release_memory(use_rcv);
        vtr::release_memory(num_times_congested);

        vtr::release_memory(total_path_delays_hold);
        vtr::release_memory(total_path_delays_setup);
    }
    set = false;
}

void route_budgets::alloc_budget_memory() {
    /*All the budgets are allocated similar to the net delay in order to pass into the delay calculator*/

    delay_min_budget = make_net_pins_matrix<float>(net_list_);
    delay_target = make_net_pins_matrix<float>(net_list_);
    delay_max_budget = make_net_pins_matrix<float>(net_list_);
    delay_lower_bound = make_net_pins_matrix<float>(net_list_);
    delay_upper_bound = make_net_pins_matrix<float>(net_list_);
    short_path_crit = make_net_pins_matrix<float>(net_list_);
    use_rcv = make_net_pins_matrix<uint8_t>(net_list_, false);

    total_path_delays_hold = make_net_pins_matrix<float>(net_list_);
    total_path_delays_setup = make_net_pins_matrix<float>(net_list_);
}

void route_budgets::load_initial_budgets() {
    for (auto net_id : net_list_.nets()) {
        use_rcv[net_id][0] = true;
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            delay_lower_bound[net_id][ipin] = 0;
            delay_upper_bound[net_id][ipin] = 100e-9;

            //before all iterations, delay max budget is equal to the lower bound
            delay_max_budget[net_id][ipin] = delay_lower_bound[net_id][ipin];
            delay_min_budget[net_id][ipin] = delay_lower_bound[net_id][ipin];
            should_reroute_for_hold[net_id] = false;

            short_path_crit[net_id][ipin] = 1;
            use_rcv[net_id][ipin] = true;
            total_path_delays_hold[net_id][ipin] = UNINITIALIZED_PATH_DELAY;
            total_path_delays_setup[net_id][ipin] = UNINITIALIZED_PATH_DELAY;
        }
    }
}

void route_budgets::load_route_budgets(NetPinsMatrix<float>& net_delay,
                                       std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                       const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                       const t_router_opts& router_opts) {
    /*This function loads the routing budgets depending on the option selected by the user
     * the default is to use the minimax algorithm. Other options include disabling this feature
     * or scale the delay by the criticality*/

    num_times_congested.resize(net_list_.nets().size(), 0);

    /*if chosen to be disable, never set the budgets*/
    if (router_opts.routing_budgets_algorithm == DISABLE) {
        //disable budgets
        set = false;
        return;
    }

    vtr::ScopedFinishTimer budget_timer("Calculating Route Budgets");

    /*allocate and load memory for budgets*/
    alloc_budget_memory();
    load_initial_budgets();

    /*go to the associated function depending on user input/default settings*/
    if (router_opts.routing_budgets_algorithm == MINIMAX || router_opts.routing_budgets_algorithm == YOYO) {
        bool use_negative_hold_slacks = router_opts.routing_budgets_algorithm == YOYO;

        allocate_slack_using_weights(net_delay, netlist_pin_lookup, use_negative_hold_slacks);
        calculate_delay_targets();

        // YOYO starts with RCV off everywhere; a later call to enable_rcv_on_hold_violation
        // will turn it on for connections that need hold fixing
        if (router_opts.routing_budgets_algorithm == YOYO) {
            set_rcv_flag_for_all(false);
        }
    } else if (router_opts.routing_budgets_algorithm == SCALE_DELAY) {
        allocate_slack_using_delays_and_criticalities(net_delay, timing_info, netlist_pin_lookup, router_opts);
    } else if (router_opts.routing_budgets_algorithm == LOW_SKEW_CLOCK) {
        set_low_skew_clock_budgets(net_delay, *timing_info, netlist_pin_lookup, router_opts.route_verbosity);
    }
    set = true;
}

/**
 * @brief Finds the latest setup clock launch arrival of each clock domain at the clock pins (CPINs)
 *        reached by the given net sink pin.
 *
 * In the clustered netlist, a sink pin may connect to several atom pins inside its cluster; all of
 * them are considered. In the flat netlist the sink pin is itself an atom pin.
 *
 *  @param pin_id
 *      The sink pin of the routed net.
 *  @param net_list
 *      The routed netlist.
 *  @param netlist_pin_lookup
 *      Lookup from clustered netlist pins to the atom pins they connect to.
 *  @param timing_graph
 *      The timing graph.
 *  @param setup_analyzer
 *      A setup timing analyzer whose timing has been updated.
 *
 *  @return The latest arrival (in seconds) of each clock domain over the reached clock pins, or
 *          std::nullopt if the sink pin reaches no clock pin. The map is empty if the reached clock
 *          pins have no clock arrivals (i.e. their clock is unconstrained).
 */
static std::optional<std::map<tatum::DomainId, float>> find_sink_clock_pin_arrivals(RoutingPinId pin_id,
                                                                                    const RoutingNetlist& net_list,
                                                                                    const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                                                                    const tatum::TimingGraph& timing_graph,
                                                                                    const tatum::SetupTimingAnalyzer& setup_analyzer) {
    const AtomLookup& atom_lookup = g_vpr_ctx.atom().lookup();

    std::vector<AtomPinId> atom_pins;
    if (net_list.is_flat()) {
        atom_pins.push_back(net_list.atom_pin(pin_id));
    } else {
        for (const AtomPinId atom_pin : netlist_pin_lookup.connected_atom_pins(net_list.cluster_pin(pin_id))) {
            atom_pins.push_back(atom_pin);
        }
    }

    std::optional<std::map<tatum::DomainId, float>> arrivals;
    for (const AtomPinId atom_pin : atom_pins) {
        tatum::NodeId tnode = atom_lookup.atom_pin_tnode(atom_pin);
        if (!tnode || timing_graph.node_type(tnode) != tatum::NodeType::CPIN)
            continue;

        if (!arrivals)
            arrivals.emplace();
        for (const tatum::TimingTag& tag : setup_analyzer.setup_tags(tnode, tatum::TagType::CLOCK_LAUNCH)) {
            tatum::DomainId domain_id = tag.launch_clock_domain();
            if (!domain_id || !tag.time().valid())
                continue;

            auto [iter, inserted] = arrivals->emplace(domain_id, tag.time().value());
            if (!inserted)
                iter->second = std::max(iter->second, tag.time().value());
        }
    }

    return arrivals;
}

void route_budgets::set_low_skew_clock_budgets(NetPinsMatrix<float>& net_delay,
                                               const SetupHoldTimingInfo& timing_info,
                                               const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                               int route_verbosity) {
    const RoutingContext& route_ctx = g_vpr_ctx.routing();
    const TimingContext& timing_ctx = g_vpr_ctx.timing();
    const tatum::TimingGraph& timing_graph = *timing_ctx.graph;
    const tatum::TimingConstraints& timing_constraints = *timing_ctx.constraints;
    std::shared_ptr<const tatum::SetupTimingAnalyzer> setup_analyzer = timing_info.setup_analyzer();
    std::shared_ptr<const tatum::HoldTimingAnalyzer> hold_analyzer = timing_info.hold_analyzer();
    VTR_ASSERT(setup_analyzer && hold_analyzer);

    // Group the clock domains which have analyzed (synchronous) transfers between them.
    ClockDomainGroups groups = group_synchronous_clock_domains(timing_graph, timing_constraints, *setup_analyzer, *hold_analyzer);
    const tatum::util::linear_map<tatum::DomainId, ClockDomainGroupId>& domain_group = groups.domain_group;
    size_t num_domains = timing_constraints.clock_domains().size();
    size_t num_groups = groups.num_groups;

    // The insertion delay of each domain is the latest time its clock reaches a clock pin. The
    // setup CLOCK_LAUNCH tags already include the (late) source latency and the max delay of the
    // clock network. Virtual clocks have no clock pins, so they only contribute their source latency.
    tatum::util::linear_map<tatum::DomainId, float> domain_insertion_delay(num_domains, 0.f);
    for (tatum::DomainId domain_id : timing_constraints.clock_domains()) {
        domain_insertion_delay[domain_id] = timing_constraints.source_latency(domain_id, tatum::ArrivalType::LATE).value();
    }
    for (tatum::NodeId node_id : timing_graph.nodes()) {
        if (timing_graph.node_type(node_id) != tatum::NodeType::CPIN)
            continue;
        for (const tatum::TimingTag& tag : setup_analyzer->setup_tags(node_id, tatum::TagType::CLOCK_LAUNCH)) {
            tatum::DomainId domain_id = tag.launch_clock_domain();
            if (!domain_id || !tag.time().valid())
                continue;
            domain_insertion_delay[domain_id] = std::max(domain_insertion_delay[domain_id], tag.time().value());
        }
    }

    // Every domain in a group targets the largest insertion delay in its group.
    vtr::vector<ClockDomainGroupId, float> group_target_delay(num_groups, 0.f);
    for (tatum::DomainId domain_id : timing_constraints.clock_domains()) {
        ClockDomainGroupId group = domain_group[domain_id];
        group_target_delay[group] = std::max(group_target_delay[group], domain_insertion_delay[domain_id]);
    }

    if (route_verbosity > 1) {
        VTR_LOG("Low-skew clock budgets: %zu clock domain(s) in %zu synchronous group(s)\n", num_domains, num_groups);
        for (ClockDomainGroupId group : group_target_delay.keys()) {
            std::string group_domains;
            for (tatum::DomainId domain_id : timing_constraints.clock_domains()) {
                if (domain_group[domain_id] != group)
                    continue;
                group_domains += vtr::string_fmt(" %s (%g ns)",
                                                 timing_constraints.clock_domain_name(domain_id).c_str(),
                                                 domain_insertion_delay[domain_id] * 1e9);
            }
            VTR_LOG("  Group %zu: target insertion delay %g ns, domains (insertion delay):%s\n",
                    size_t(group), group_target_delay[group] * 1e9, group_domains.c_str());
        }
    }

    // Set the per-connection budgets.
    size_t num_clock_pin_connections = 0;
    size_t num_unconstrained_clock_pin_connections = 0;
    size_t num_nets_with_unconstrained_clock_pins = 0;
    size_t num_clock_logic_connections = 0;
    for (RoutingNetId net_id : net_list_.nets()) {
        // By default, connections do not use RCV and route using the default routing algorithm.
        use_rcv[net_id][0] = false;
        for (RoutingPinId pin_id : net_list_.net_sinks(net_id)) {
            use_rcv[net_id][net_list_.pin_net_index(pin_id)] = false;
        }

        if (!route_ctx.is_clock_net[net_id])
            continue;

        bool net_uses_rcv = false;
        bool net_has_unconstrained_clock_pins = false;
        for (RoutingPinId pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);

            std::optional<std::map<tatum::DomainId, float>> arrivals = find_sink_clock_pin_arrivals(pin_id, net_list_, netlist_pin_lookup,
                                                                                                    timing_graph, *setup_analyzer);
            if (!arrivals) {
                // This clock drives logic through this sink; route it like any other connection.
                num_clock_logic_connections++;
                continue;
            }

            if (arrivals->empty()) {
                // The clock pins have no clock tags (no create_clock reaches them), so timing analysis
                // does not analyze any path through them and balancing their skew could not improve
                // the reported timing. Route this connection like any other connection.
                num_unconstrained_clock_pin_connections++;
                net_has_unconstrained_clock_pins = true;
                continue;
            }

            // Shift this connection by how much its domain is short of its group's target. If it
            // carries several domains (e.g. create_clock -add, or a clock mux), use the smallest
            // shift so that no domain is pushed past its group's target.
            float shift = std::numeric_limits<float>::infinity();
            for (const auto& [domain_id, arrival] : *arrivals) {
                shift = std::min(shift, group_target_delay[domain_group[domain_id]] - arrival);
            }
            VTR_ASSERT_MSG(shift >= 0.f, "A group's target insertion delay must not be less than any of its domains' arrivals");

            float target_delay = net_delay[net_id][ipin] + shift;
            delay_min_budget[net_id][ipin] = target_delay;
            delay_max_budget[net_id][ipin] = target_delay;
            delay_target[net_id][ipin] = target_delay;
            use_rcv[net_id][ipin] = true;
            net_uses_rcv = true;
            num_clock_pin_connections++;
        }

        if (net_has_unconstrained_clock_pins)
            num_nets_with_unconstrained_clock_pins++;

        if (net_uses_rcv) {
            use_rcv[net_id][0] = true;

            // An already-routed, non-critical, non-congested clock net would otherwise never be
            // revisited by should_route_net(), so it would keep its pre-budget delays forever.
            // Force it through the router once so it picks up the new targets.
            should_reroute_for_skew[net_id] = true;
        }
    }

    VTR_LOGV(route_verbosity > 1, "Low-skew clock budgets: %zu clock pin connection(s) targeted, %zu clock-to-logic connection(s) left without RCV\n",
             num_clock_pin_connections, num_clock_logic_connections);
    if (num_unconstrained_clock_pin_connections > 0) {
        VTR_LOG("Low-skew clock budgets: %zu clock pin connection(s) on %zu net(s) reach no constrained clock (check for a missing create_clock); routed without RCV\n",
                num_unconstrained_clock_pin_connections, num_nets_with_unconstrained_clock_pins);
    }
}

void route_budgets::calculate_delay_targets() {
    /*Delay target values are calculated based on the function outlined in the RCV algorithm*/
    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            //cap max budget to be bigger or equal than min budget
            if (delay_max_budget[net_id][ipin] < delay_min_budget[net_id][ipin])
                delay_max_budget[net_id][ipin] = delay_min_budget[net_id][ipin];
            calculate_delay_targets(net_id, pin_id);
        }
    }
}

void route_budgets::calculate_delay_targets(RoutingNetId net_id, RoutingPinId pin_id) {
    int ipin = net_list_.pin_net_index(pin_id);

    /*Target delay is calculated using equation in the RCV algorithm*/
    if (delay_min_budget[net_id][ipin] != 0) {
        // The minimum difference between target delay and minimum delay, mentioned in RCV paper
        constexpr double MIN_BUDGET_BUFFER = 0.1e-9;

        delay_target[net_id][ipin] = std::min(0.5 * (delay_min_budget[net_id][ipin] + delay_max_budget[net_id][ipin]), delay_min_budget[net_id][ipin] + MIN_BUDGET_BUFFER);
    } else {
        delay_target[net_id][ipin] = 0;
    }
}

void route_budgets::allocate_slack_using_weights(NetPinsMatrix<float>& net_delay, const ClusteredPinAtomPinsLookup& netlist_pin_lookup, bool negative_hold_slack) {
    /*The minimax PERT algorithm uses a weight based approach to allocate slack for each connection
     * The formula used where c is a connection is
     * slack_allocated(c) = (slack(c)*weight(c)/max_weight_of_all_path_through(c)).
     * Weights here are defined as the delay for the connections
     * Values for conditions in the while loops are pulled from the RCV paper*/
    std::shared_ptr<SetupHoldTimingInfo> timing_info = nullptr;
    std::shared_ptr<SetupHoldTimingInfo> timing_info_min = nullptr;
    std::shared_ptr<SetupHoldTimingInfo> original_timing_info = nullptr;

    /*Preprocessing algorithm in order to consider short paths when setting initial maximum budgets.
     * Not necessary unless budgets are really hard to meet*/
    // process_negative_slack_using_minimax();
    if (negative_hold_slack) {
        process_negative_slack_using_minimax(net_delay, netlist_pin_lookup);
    }

    unsigned iteration = 0;
    float max_budget_change = 900e-12;

    // Cutoff threshold so slack allocator can detect if budgets aren't changing, and stop loop early
    // An experimentally derived constant that allows for a balance between budget calculation time, and quality
    constexpr float MAX_BUDGET_CHANGE_THRESHOLD = 5e-12;

    original_timing_info = perform_sta(net_delay);

    /*This allocates long path slack and increases the budgets*/
    while ((iteration > 3 && max_budget_change > MAX_BUDGET_CHANGE_THRESHOLD) || iteration <= 3) {
        timing_info = perform_sta(delay_max_budget);

        max_budget_change = minimax_PERT(original_timing_info, timing_info, delay_max_budget, net_delay, netlist_pin_lookup, SETUP, true, BOTH);

        iteration++;
        if (iteration > 20)
            break;
    }

    // auto& cluster_ctx = g_vpr_ctx.clustering();

    //     for(auto& net_id : cluster_ctx.clb_nlist.nets()) {
    //         for(auto& pin_id : cluster_ctx.clb_nlist.net_sinks(net_id)) {
    //             auto ipin = cluster_ctx.clb_nlist.pin_net_index(pin_id);
    //             VTR_LOG("MINIMAX DEBUG Delay max budget %e / %e\n", delay_max_budget[net_id][ipin], delay_upper_bound[net_id][ipin]);
    //         }
    //     }

    /*Set the minimum budgets equal to the maximum budgets*/
    set_min_max_budgets_equal();

    original_timing_info = perform_sta(net_delay);
    timing_info_min = perform_sta(delay_min_budget);

    iteration = 0;
    max_budget_change = 900e-12;

    /*Allocate the short path slack to decrease the budgets accordingly*/
    while ((iteration > 3 && max_budget_change > MAX_BUDGET_CHANGE_THRESHOLD) || iteration <= 3) {
        timing_info_min = perform_sta(delay_min_budget);
        max_budget_change = minimax_PERT(original_timing_info, timing_info_min, delay_min_budget, net_delay, netlist_pin_lookup, HOLD, true, POSITIVE);
        iteration++;

        if (iteration > 20)
            break;
    }

    /*Post basic algorithm processing
     *This prevents wasting resources by allowing the minimum budgets to go below
     * the lower bound so it will reflect absolute minimum delays in order to meet long path timing*/
    iteration = 0;
    max_budget_change = 900e-12;
    float bottom_range = -1e-9;

    original_timing_info = perform_sta(net_delay);
    while (iteration < 5 && max_budget_change > MAX_BUDGET_CHANGE_THRESHOLD) {
        /*budgets must be in bounds before timing analysis*/
        if (iteration != 0) {
            keep_budget_in_bounds(delay_min_budget);
        }
        timing_info_min = perform_sta(delay_min_budget);
        max_budget_change = minimax_PERT(original_timing_info, timing_info_min, delay_min_budget, net_delay, netlist_pin_lookup, HOLD, false, POSITIVE);
        iteration++;
    }
    /*budgets may go below minimum delay bound to optimize for setup time*/
    keep_budget_above_value(delay_min_budget, bottom_range);
}

void route_budgets::process_negative_slack_using_minimax(NetPinsMatrix<float>& net_delay, const ClusteredPinAtomPinsLookup& netlist_pin_lookup) {
    /*This function is an optional pre-processing for the maximum budgets.
     * This ensures that the short path slacks are also taken into account for the maximum budgets.
     * Ensures that maximum budgets will always be above minimum budgets.
     * Can be unnecessary for not so strict budgets*/
    std::shared_ptr<SetupHoldTimingInfo> timing_info = nullptr;
    std::shared_ptr<SetupHoldTimingInfo> original_timing_info = nullptr;

    unsigned iteration = 0;
    float max_budget_change = 900e-12;
    float second_max_budget_change = 900e-12;
    original_timing_info = perform_sta(net_delay);

    // Cutoff threshold so if budgets aren't changing, stop early
    constexpr float MAX_BUDGET_CHANGE_THRESHOLD_PREPROCESSING = 5e-12;

    while (iteration < 20 && max_budget_change > MAX_BUDGET_CHANGE_THRESHOLD_PREPROCESSING) {
        if (iteration == 0) {
            max_budget_change = minimax_PERT(original_timing_info, original_timing_info, delay_max_budget, net_delay, netlist_pin_lookup, HOLD, true, NEGATIVE);
            timing_info = perform_sta(delay_max_budget);
        } else {
            second_max_budget_change = minimax_PERT(original_timing_info, timing_info, delay_max_budget, net_delay, netlist_pin_lookup, HOLD, true, NEGATIVE);
            max_budget_change = std::max(max_budget_change, second_max_budget_change);
            timing_info = perform_sta(delay_max_budget);
        }

        iteration++;
    }
}

void route_budgets::keep_budget_above_value(NetPinsMatrix<float>& temp_budgets, float bottom_range) {
    /*In post processing the minimum delay can go below the lower bound*/

    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            temp_budgets[net_id][ipin] = std::max(temp_budgets[net_id][ipin], bottom_range);
        }
    }
}

void route_budgets::keep_budget_in_bounds(NetPinsMatrix<float>& temp_budgets) {
    /*Make sure the budget is between the lower and upper bounds*/

    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            keep_budget_in_bounds(temp_budgets, net_id, pin_id);
        }
    }
}

void route_budgets::keep_budget_in_bounds(NetPinsMatrix<float>& temp_budgets, RoutingNetId net_id, RoutingPinId pin_id) {
    /*Make sure the budget is between the lower and upper bounds*/

    int ipin = net_list_.pin_net_index(pin_id);

    temp_budgets[net_id][ipin] = std::max(temp_budgets[net_id][ipin], delay_lower_bound[net_id][ipin]);
    temp_budgets[net_id][ipin] = std::min(temp_budgets[net_id][ipin], delay_upper_bound[net_id][ipin]);
}

void route_budgets::keep_min_below_max_budget() {
    /*Minimum budgets should always be below the maximum budgets.
     * Make them equal if minimum budget becomes bigger*/

    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            if (delay_min_budget[net_id][ipin] > delay_max_budget[net_id][ipin]) {
                delay_max_budget[net_id][ipin] = delay_min_budget[net_id][ipin];
            }
        }
    }
}

void route_budgets::set_min_max_budgets_equal() {
    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            delay_min_budget[net_id][ipin] = delay_max_budget[net_id][ipin];
        }
    }
}

float route_budgets::minimax_PERT(std::shared_ptr<SetupHoldTimingInfo> orig_timing_info,
                                  std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                  NetPinsMatrix<float>& temp_budgets,
                                  NetPinsMatrix<float>& net_delay,
                                  const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                  analysis_type analysis_type,
                                  bool keep_in_bounds,
                                  slack_allocated_type slack_type) {
    /*This function uses weights to calculate how much slack to allocate to a connection.
     * The weights are determined by how much delay of the whole path is present in this connection*/

    std::shared_ptr<const tatum::SetupHoldTimingAnalyzer> timing_analyzer = orig_timing_info->setup_hold_analyzer();
    float total_path_delay = 0;
    float path_slack;
    float hold_path_slack;
    float max_budget_change = 0;
    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            AtomPinId atom_pin;

            /*calculate slack, save the pin that has min slack to calculate total path delay*/
            if (analysis_type == HOLD) {
                path_slack = calculate_clb_pin_slack(net_id, ipin, timing_info, netlist_pin_lookup, HOLD, atom_pin);

                // Path level guardbands
                if (path_slack > 0) {
                    path_slack = path_slack * 0.70 - 300e-12;
                } else {
                    path_slack = path_slack - 100e-12;
                }
                hold_path_slack = path_slack;
            } else {
                path_slack = calculate_clb_pin_slack(net_id, ipin, timing_info, netlist_pin_lookup, SETUP, atom_pin);
                hold_path_slack = calculate_clb_pin_slack(net_id, ipin, orig_timing_info, netlist_pin_lookup, HOLD, atom_pin);
                if (hold_path_slack > 0) {
                    hold_path_slack = hold_path_slack * 0.70 - 300e-12;
                } else {
                    hold_path_slack = hold_path_slack - 100e-12;
                }
            }

            total_path_delay = get_total_path_delay(timing_analyzer, analysis_type, net_id, ipin, atom_pin);
            // if ((size_t)net_id == 10) {
            //     VTR_LOG("NET 10 TOTAL PATH DELAY IS %e\n", total_path_delay);
            // }

            if (total_path_delay == -1) {
                /*Delay node is not valid, leave the budgets as is*/
                continue;
            }

            /*During hold analysis, increase the budgets when there is negative slack.
             * During setup analysis, decrease the budgets when there is negative slack*/
            if ((slack_type == NEGATIVE && path_slack < 0) || (slack_type == POSITIVE && path_slack > 0) || slack_type == BOTH) {
                if (analysis_type == HOLD) {
                    temp_budgets[net_id][ipin] += -1 * net_delay[net_id][ipin] * path_slack / total_path_delay;
                    max_budget_change = std::max(max_budget_change, std::abs(net_delay[net_id][ipin] * path_slack / total_path_delay));
                } else {
                    if ((slack_type == POSITIVE) || (hold_path_slack > 0)) {
                        temp_budgets[net_id][ipin] += net_delay[net_id][ipin] * path_slack / total_path_delay;
                        max_budget_change = std::max(max_budget_change, std::abs(net_delay[net_id][ipin] * path_slack / total_path_delay));
                    }
                }
            }

            // if ((size_t)net_id == 916 && analysis_type == HOLD) {
            //     VTR_LOG("Path slack %e weight %e max_budget_change %e net min budg %e\n", path_slack, net_delay[net_id][ipin]/total_path_delay, max_budget_change, temp_budgets[net_id][ipin]);
            // }

            /*Budgets need to be between maximum and minimum budgets*/
            if (keep_in_bounds) {
                keep_budget_in_bounds(temp_budgets, net_id, pin_id);
            }

            if ((slack_type == NEGATIVE && path_slack < 0 && analysis_type == HOLD) || hold_path_slack < 0) {
                should_reroute_for_hold[net_id] = true;
            }
        }
    }
    return max_budget_change;
}

float route_budgets::calculate_clb_pin_slack(RoutingNetId net_id,
                                             int ipin,
                                             std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                             const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                             analysis_type type,
                                             AtomPinId& atom_pin) {
    /*Calculates the slack for the specific clb pin. Takes the minimum slack. Keeps track of the pin
     * used in this calculation so it can be used again for getting the total path delay*/

    auto pin = net_list_.net_pin(net_id, ipin);

    float curr_min_slack = delay_upper_bound[net_id][ipin];
    if (net_list_.is_flat()) {
        AtomPinId curr_atom_pin = net_list_.atom_pin(pin);
        atom_pin = curr_atom_pin;

        /*Get the slack according to the requested analysis type (setup vs hold).
         *If the given pin has an infinite slack (e.g. a pin driven by a constant generator), leave
         *the 'curr_min_slack' at its finite 'delay_upper_bound'.
         *If the slack is finite, then we can safely assign the value to 'curr_min_slack'.
         */
        float pin_slack = (type == HOLD) ? timing_info->hold_pin_slack(curr_atom_pin)
                                         : timing_info->setup_pin_slack(curr_atom_pin);
        if (!std::isinf(pin_slack)) {
            curr_min_slack = pin_slack;
        }
    } else {
        /*
         *There may be multiple atom netlist pins connected to this CLB pin. Iterate through them all
         * Take the minimum of the atom pin slack as the CLB pin slack
         * minimum slack is used since it is guarantee then to be freed from long path problems
         */
        for (const AtomPinId curr_atom_pin : netlist_pin_lookup.connected_atom_pins(net_list_.cluster_pin(pin))) {
            if (timing_info->setup_pin_slack(curr_atom_pin) == std::numeric_limits<float>::infinity() && type == SETUP) {
                if (curr_min_slack == delay_upper_bound[net_id][ipin]) {
                    atom_pin = curr_atom_pin;
                }
                continue;
            } else if (timing_info->hold_pin_slack(curr_atom_pin) == std::numeric_limits<float>::infinity() && type == HOLD) {
                if (curr_min_slack == delay_upper_bound[net_id][ipin]) {
                    atom_pin = curr_atom_pin;
                }
                continue;
            } else {
                if (type == HOLD) {
                    if (curr_min_slack > timing_info->hold_pin_slack(curr_atom_pin)) {
                        curr_min_slack = timing_info->hold_pin_slack(curr_atom_pin);
                        atom_pin = curr_atom_pin;
                    }
                } else {
                    if (curr_min_slack > timing_info->setup_pin_slack(curr_atom_pin)) {
                        curr_min_slack = timing_info->setup_pin_slack(curr_atom_pin);
                        atom_pin = curr_atom_pin;
                    }
                }
            }
        }
    }

    return curr_min_slack;
}

float route_budgets::get_total_path_delay(std::shared_ptr<const tatum::SetupHoldTimingAnalyzer> timing_analyzer,
                                          analysis_type analysis_type,
                                          RoutingNetId net_id,
                                          int ipin,
                                          AtomPinId& atom_pin) {
    /*The total path delay through a connection is calculated using the arrival and required time
     * Arrival time describes how long it took to arrive at this node and thus is the value for the
     * delay before this node. The required time describes the time it should arrive this node.
     * To get the future path delay, take the required time at the sink of the longest/shortest path
     * and subtract the required time of the current node from it. The combination of the past
     * and future path delays is the total path delay through this connection. Returns a value
     * of -1 if no total path is found*/

    // Cache total path delays to prevent unnecessary calls to the timing analyzer
    if (total_path_delays_hold[net_id][ipin] != UNINITIALIZED_PATH_DELAY && analysis_type == HOLD) {
        return total_path_delays_hold[net_id][ipin];
    } else if (total_path_delays_setup[net_id][ipin] != UNINITIALIZED_PATH_DELAY && analysis_type == SETUP) {
        return total_path_delays_setup[net_id][ipin];
    }

    auto& atom_ctx = g_vpr_ctx.atom();
    tatum::NodeId timing_node = atom_ctx.lookup().atom_pin_tnode(atom_pin);

    auto arrival_tags = timing_analyzer->setup_tags(timing_node, tatum::TagType::DATA_ARRIVAL);
    auto required_tags = timing_analyzer->setup_tags(timing_node, tatum::TagType::DATA_REQUIRED);

    if (analysis_type == HOLD) {
        arrival_tags = timing_analyzer->hold_tags(timing_node, tatum::TagType::DATA_ARRIVAL);
        required_tags = timing_analyzer->hold_tags(timing_node, tatum::TagType::DATA_REQUIRED);
    }

    /*Check if valid*/
    if (arrival_tags.empty() || required_tags.empty()) {
        if (analysis_type == HOLD)
            total_path_delays_hold[net_id][ipin] = -1;
        else if (analysis_type == SETUP)
            total_path_delays_setup[net_id][ipin] = -1;
        return -1;
    }

    /*To get the maximum path delay, we need
     * maximum arrival tag + (maximum sink required time - minimum current required time)*/

    auto max_arrival_tag_iter = find_maximum_tag(arrival_tags);
    auto min_required_tag_iter = find_minimum_tag(required_tags);

    auto& timing_ctx = g_vpr_ctx.timing();
    /*If its already a sink node, then the total path is the arrival time*/
    if (timing_ctx.graph->node_type(timing_node) == tatum::NodeType::SINK) {
        if (analysis_type == HOLD)
            total_path_delays_hold[net_id][ipin] = max_arrival_tag_iter->time().value();
        else if (analysis_type == SETUP)
            total_path_delays_setup[net_id][ipin] = max_arrival_tag_iter->time().value();
        return max_arrival_tag_iter->time().value();
    }

    tatum::NodeId sink_node = min_required_tag_iter->origin_node();
    if (sink_node == tatum::NodeId::INVALID()) {
        if (analysis_type == HOLD)
            total_path_delays_hold[net_id][ipin] = -1;
        else if (analysis_type == SETUP)
            total_path_delays_setup[net_id][ipin] = -1;
        return -1;
    }

    auto sink_node_tags = timing_analyzer->setup_tags(sink_node, tatum::TagType::DATA_REQUIRED);

    if (analysis_type == HOLD) {
        sink_node_tags = timing_analyzer->hold_tags(sink_node, tatum::TagType::DATA_REQUIRED);
    }

    if (sink_node_tags.empty()) {
        if (analysis_type == HOLD)
            total_path_delays_hold[net_id][ipin] = -1;
        else if (analysis_type == SETUP)
            total_path_delays_setup[net_id][ipin] = -1;
        return -1;
    }

    auto max_sink_node_tag_iter = find_maximum_tag(sink_node_tags);

    if (min_required_tag_iter != required_tags.end() && max_arrival_tag_iter != arrival_tags.end()
        && min_required_tag_iter != sink_node_tags.end()) {
        float final_required_time = max_sink_node_tag_iter->time().value();

        float future_path_delay = final_required_time - min_required_tag_iter->time().value();
        float past_path_delay = max_arrival_tag_iter->time().value();

        if (analysis_type == HOLD)
            total_path_delays_hold[net_id][ipin] = past_path_delay + future_path_delay;
        else if (analysis_type == SETUP)
            total_path_delays_setup[net_id][ipin] = past_path_delay + future_path_delay;

        return past_path_delay + future_path_delay;
    } else {
        if (analysis_type == HOLD)
            total_path_delays_hold[net_id][ipin] = -1;
        else if (analysis_type == SETUP)
            total_path_delays_setup[net_id][ipin] = -1;
        return -1;
    }
}

void route_budgets::allocate_slack_using_delays_and_criticalities(NetPinsMatrix<float>& net_delay,
                                                                  std::shared_ptr<SetupTimingInfo> timing_info,
                                                                  const ClusteredPinAtomPinsLookup& netlist_pin_lookup,
                                                                  const t_router_opts& router_opts) {
    /*Simplifies the budget calculation. The pin criticality describes 1-slack ratio
     * which is deemed a valid way to arrive at the delay budget for a connection. Thus
     * the maximum delay budget = delay through this connection / pin criticality.
     * The minimum delay budget is set to 0 to promote finding the fastest path*/

    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            float pin_criticality = calculate_net_pin_criticality(*timing_info, netlist_pin_lookup, net_list_, pin_id);

            /* Pin criticality is between 0 and 1.
             * Shift it downwards by 1 - max_criticality (max_criticality is 0.99 by default,
             * so shift down by 0.01) and cut off at 0.  This means that all pins with small
             * criticalities (<0.01) get criticality 0 and are ignored entirely, and everything
             * else becomes a bit less critical. This effect becomes more pronounced if
             * max_criticality is set lower. */
            // VTR_ASSERT(pin_criticality[ipin] > -0.01 && pin_criticality[ipin] < 1.01);
            pin_criticality = std::max(pin_criticality - (1.0 - router_opts.max_criticality), 0.0);

            /* Take pin criticality to some power (1 by default). */
            pin_criticality = std::pow(pin_criticality, router_opts.criticality_exp);

            /* Cut off pin criticality at max_criticality. */
            pin_criticality = std::min(pin_criticality, router_opts.max_criticality);

            int ipin = net_list_.pin_net_index(pin_id);
            delay_min_budget[net_id][ipin] = 0;
            delay_lower_bound[net_id][ipin] = 0;
            delay_upper_bound[net_id][ipin] = 100e-9;

            if (pin_criticality == 0) {
                //prevent invalid division
                delay_max_budget[net_id][ipin] = delay_upper_bound[net_id][ipin];
            } else {
                delay_max_budget[net_id][ipin] = std::min(net_delay[net_id][ipin] / pin_criticality, delay_upper_bound[net_id][ipin]);
            }
            check_if_budgets_in_bounds(net_id, pin_id);
            /*Use RCV algorithm for delay target
             * Tend towards minimum to consider short path timing delay more*/
            delay_target[net_id][ipin] = std::min(0.5 * (delay_min_budget[net_id][ipin] + delay_max_budget[net_id][ipin]), delay_min_budget[net_id][ipin] + 0.1e-9);
        }
    }
}

void route_budgets::check_if_budgets_in_bounds(RoutingNetId net_id, RoutingPinId pin_id) {
    /*All budgets need to be between the minimum and maximum bound*/

    int ipin = net_list_.pin_net_index(pin_id);

    VTR_ASSERT_MSG(delay_max_budget[net_id][ipin] >= delay_min_budget[net_id][ipin]
                       && delay_lower_bound[net_id][ipin] <= delay_min_budget[net_id][ipin]
                       && delay_upper_bound[net_id][ipin] >= delay_max_budget[net_id][ipin]
                       && delay_upper_bound[net_id][ipin] >= delay_lower_bound[net_id][ipin],
                   "Delay budgets do not fit in delay bounds");
}

void route_budgets::check_if_budgets_in_bounds() {
    for (auto net_id : net_list_.nets()) {
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            check_if_budgets_in_bounds(net_id, pin_id);
        }
    }
}

std::shared_ptr<SetupHoldTimingInfo> route_budgets::perform_sta(NetPinsMatrix<float>& temp_budgets) {
    auto& atom_ctx = g_vpr_ctx.atom();
    /*Perform static timing analysis to get the delay and path weights for slack allocation*/
    //TODO: the budgets only have one delay per connection, so it is used as both the min and max
    //      delay. The hold analysis here should use the min delays of the routing.
    std::shared_ptr<RoutingDelayCalculator> routing_delay_calc = std::make_shared<RoutingDelayCalculator>(atom_ctx.netlist(), atom_ctx.lookup(), net_list_, temp_budgets, temp_budgets);

    //TODO: now that we support incremental timing updates, we should avoid re-building the timing analyzer from scratch and try
    //      to calculate this incrementally
    std::shared_ptr<SetupHoldTimingInfo> timing_info = make_setup_hold_timing_info(routing_delay_calc, e_timing_update_type::AUTO);

    /*Unconstrained nodes should be warned in the main routing function, do not report it here*/
    timing_info->set_warn_unconstrained(false);
    timing_info->update();

    return timing_info;
}

void route_budgets::update_congestion_times(RoutingNetId net_id) {
    /*Calling this function indicates this net is congested in
     * this routing iteration. This vector keeps the number of
     * consecutive times this net is congested */
    num_times_congested[net_id]++;
}

void route_budgets::not_congested_this_iteration(RoutingNetId net_id) {
    /*Any time the net is not congested, clear this counter to only
     * count the /consecutive/ congested times*/
    num_times_congested[net_id] = 0;
}

/* If the router is failing to resolve worst hold slack, increase the min delay budgets on nets with negative hold slack */
bool route_budgets::increase_min_budgets_if_struggling(float delay_increment,
                                                       std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                                       float current_hold_slack,
                                                       const ClusteredPinAtomPinsLookup& netlist_pin_lookup) {
    constexpr float IMPROVEMENT_THRES_PER = 0.005;
    constexpr float IMPROVEMENT_THRES_VAL = 5e-12;
    // RCV made no progress if hold slack didn't improve on the best seen so far
    // The gain must beat both a percentage of the best slack and a fixed value, in case the negative hold slack is really small.
    // On the first call best_hold_slack is -inf, so the gain is +inf and counts as an improvement
    float hold_slack_diff = current_hold_slack - best_hold_slack_;
    bool hold_slack_improved = hold_slack_diff >= std::abs(best_hold_slack_) * IMPROVEMENT_THRES_PER
                               && hold_slack_diff >= IMPROVEMENT_THRES_VAL;
    best_hold_slack_ = std::max(current_hold_slack, best_hold_slack_);

    // Keep a history of previous neg slacks
    // Instead track number of hold violating nets being resolved in the future?
    negative_hold_slacks.push(current_hold_slack);

    // How many iterations back to compare hold slack to
    // Determining factor to decide whether or not the router is still resolving hold slack effectively
    constexpr int NUM_ITERATIONS_LOOKBACK = 3;

    // Percentage change compared to the oldest hold slack where it will detect that the router is struggling to resolve hold
    // A larger value will make the budget increaser happen more often, but can make it overly excitable and react when it shouldn't
    constexpr float PERCENT_CHANGE_THRESHOLD = 0.5;

    // Maximum short path criticality
    constexpr int MAX_SHORT_PATH_CRIT = 200;

    if ((negative_hold_slacks.size() == NUM_ITERATIONS_LOOKBACK)) {
        // Check if it's within a PERCENTAGE_CHANGE_THRESHOLD% difference
        float d_slack = negative_hold_slacks.back() - negative_hold_slacks.front();
        if (std::abs(d_slack) < std::abs(negative_hold_slacks.front() * PERCENT_CHANGE_THRESHOLD) && negative_hold_slacks.front() != 0) {
            /*Increase the budgets by a delay increment when the congested times is high enough*/
            for (auto net_id : net_list_.nets()) {
                for (auto pin_id : net_list_.net_sinks(net_id)) {
                    int ipin = net_list_.pin_net_index(pin_id);
                    // For now, if there is any negative hold slack increase the budget of the pin
                    // TODO look into smartly increasing budgets using calculated hold slack

                    bool update_budget = false;
                    if (net_list_.is_flat()) {
                        float hold_slack = timing_info->hold_pin_slack(net_list_.atom_pin(pin_id));

                        if (hold_slack < 0)
                            update_budget = true;

                    } else {
                        for (auto& atom_pin : netlist_pin_lookup.connected_atom_pins(net_list_.cluster_pin(pin_id))) {
                            float hold_slack = timing_info->hold_pin_slack(atom_pin);

                            if (hold_slack < 0) {
                                update_budget = true;
                                // if (!cluster_ctx.clb_nlist.net_is_ignored(net_id)) VTR_LOG("SLACK ON NET %d PIN %d slack: %e min_budget: %e short_crit: %e REROUTE?: %s ignored: %s\n", net_id, ipin, hold_slack, delay_min_budget[net_id][ipin], short_path_crit[net_id][ipin], get_should_reroute(net_id) ? "true" : "false", cluster_ctx.clb_nlist.net_is_ignored(net_id) ? "true" : "false");
                                break;
                            }
                        }
                    }

                    // If the hold_slack on this pin is less than zero, decrement by a constant amount
                    if (update_budget) {
                        // Don't do anything to ignored nets
                        if (net_list_.net_is_ignored(net_id)) {
                            continue;
                        }

                        set_should_reroute(net_id, true);

                        // Increase the minimum and maximum budgets by a delay increment
                        if (delay_min_budget[net_id][ipin] < 0.1 * delay_upper_bound[net_id][ipin]) {
                            delay_min_budget[net_id][ipin] += delay_increment;
                            delay_max_budget[net_id][ipin] += 2 * delay_increment;
                        }

                        // Increase short path criticality as well, this encourages the router to meet the lower delay budgets more aggressively
                        if (short_path_crit[net_id][ipin] < MAX_SHORT_PATH_CRIT) short_path_crit[net_id][ipin] *= 2;
                    }
                }
            }

            // Empty queue so we are giving the router time to re stabilize
            // std::queue<float> empty;
            // std::swap(empty, negative_hold_slacks);
        }

        negative_hold_slacks.pop();
    } else {
        return false;
    }

    // Return whether or not hold slack improved a meaningful amount in the latest iteration of RCV;
    // The router can use this to decide when to give up on hold
    return !hold_slack_improved;
}

void route_budgets::increase_short_crit(RoutingNetId net_id, float delay_decs) {
    if (num_times_congested[net_id] % 3 == 0 && num_times_congested[net_id] != 0) {
        // VTR_LOG("Increasing short path crit for net %d\n", net_id);
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            short_path_crit[net_id][ipin] *= delay_decs;
        }
        num_times_congested[net_id] = 0;
    }

    // if (num_times_congested[net_id] >= 9) {
    //     for (auto pin_id : cluster_ctx.clb_nlist.net_sinks(net_id)) {
    //         int ipin = cluster_ctx.clb_nlist.pin_net_index(pin_id);
    //         delay_min_budget[net_id][ipin] *= 1.5;
    //         keep_budget_in_bounds(delay_min_budget, net_id, pin_id);
    //     }

    //     num_times_congested[net_id] = 0;
    // }
}

/*Getter functions*/
float route_budgets::get_delay_target(RoutingNetId net_id, int ipin) {
    //cannot get delay from a source
    VTR_ASSERT(ipin);

    return delay_target[net_id][ipin];
}

float route_budgets::get_min_delay_budget(RoutingNetId net_id, int ipin) {
    //cannot get delay from a source
    VTR_ASSERT(ipin);

    return delay_min_budget[net_id][ipin];
}

float route_budgets::get_max_delay_budget(RoutingNetId net_id, int ipin) {
    //cannot get delay from a source
    VTR_ASSERT(ipin);

    return delay_max_budget[net_id][ipin];
}

float route_budgets::get_crit_short_path(RoutingNetId net_id, int ipin) {
    //cannot get delay from a source
    VTR_ASSERT(ipin);
    if (delay_target[net_id][ipin] == 0) {
        return 0;
    }
    // return pow(((delay_target[net_id][ipin] - delay_lower_bound[net_id][ipin]) / delay_target[net_id][ipin]), SHORT_PATH_EXP);
    return short_path_crit[net_id][ipin];
}

void route_budgets::print_route_budget(std::string filename, NetPinsMatrix<float>& net_delay) {
    /*Used for debugging. Prints out all the delay budget class variables to an external
     * file named route_budgets.txt*/

    std::fstream fp;
    fp.open(filename, std::fstream::out | std::fstream::trunc);

    /* Prints out general info for easy error checking*/
    if (!fp.is_open() || !fp.good()) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "could not open \"route_budget.txt\" for generating route budget file\n");
    }

    fp << "Minimum Delay Budgets:" << std::endl;
    for (auto net_id : net_list_.nets()) {
        fp << std::endl
           << "Net: " << size_t(net_id) << "            ";
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            fp << delay_min_budget[net_id][ipin] << " ";
        }
    }

    fp << std::endl
       << std::endl
       << "Maximum Delay Budgets:" << std::endl;
    for (auto net_id : net_list_.nets()) {
        fp << std::endl
           << "Net: " << size_t(net_id) << "            ";
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            fp << delay_max_budget[net_id][ipin] << " ";
        }
    }

    fp << std::endl
       << std::endl
       << "Target Delay Budgets:" << std::endl;

    for (auto net_id : net_list_.nets()) {
        fp << std::endl
           << "Net: " << size_t(net_id) << "            ";
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            fp << delay_target[net_id][ipin] << " ";
        }
    }

    fp << std::endl
       << std::endl
       << "Net Delay:" << std::endl;
    for (auto net_id : net_list_.nets()) {
        fp << std::endl
           << "Net: " << size_t(net_id) << "            ";
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            fp << net_delay[net_id][ipin] << " ";
        }
    }

    fp << std::endl
       << std::endl
       << "Net Fanout:" << std::endl;
    for (auto net_id : net_list_.nets()) {
        fp << std::endl
           << "Net: " << size_t(net_id) << "            ";
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            fp << net_list_.net_sinks(net_id).size() << " " << (size_t)pin_id;
        }
    }

    fp.close();
}

void route_budgets::print_temporary_budgets_to_file(NetPinsMatrix<float>& temp_budgets) const {
    /*Used for debugging. Print one specific budget to an external file called
     * temporary_budgets.txt. This can be used to see how the budgets change between
     * each minimax PERT iteration*/

    std::fstream fp;
    fp.open("temporary_budgets.txt", std::fstream::out | std::fstream::trunc);

    fp << "Temporary Budgets:" << std::endl;
    for (auto net_id : net_list_.nets()) {
        fp << std::endl
           << "Net: " << size_t(net_id) << "            ";
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            fp << temp_budgets[net_id][ipin] << " ";
        }
    }
}

bool route_budgets::if_set() const {
    /*Returns if the budgets have been loaded yet*/
    return set;
}

bool route_budgets::should_use_rcv(RoutingNetId net_id, int ipin) const {
    if (!set) return false;

    return use_rcv[net_id][ipin];
}

void route_budgets::enable_rcv_on_hold_violations(std::shared_ptr<SetupHoldTimingInfo> timing_info,
                                                  const ClusteredPinAtomPinsLookup& netlist_pin_lookup) {
    // Return if the budget hasn't been loaded;
    // use_rcv is only allocated when budget is loaded
    if (!set) return;

    for (auto net_id : net_list_.nets()) {
        // Don't do anything to global/ignored nets
        if (net_list_.net_is_ignored(net_id)) continue;

        for (auto pin_id : net_list_.net_sinks(net_id)) {
            int ipin = net_list_.pin_net_index(pin_id);
            AtomPinId atom_pin;
            float hold_slack = calculate_clb_pin_slack(net_id, ipin, timing_info, netlist_pin_lookup, HOLD, atom_pin);

            if (hold_slack < 0) {
                use_rcv[net_id][ipin] = true;
                set_should_reroute(net_id, true);
            }
        }
    }
}

bool route_budgets::get_should_reroute(RoutingNetId net_id) {
    /*Returns if the budgets have been loaded yet*/
    return (set && should_reroute_for_hold[net_id]);
}

void route_budgets::set_should_reroute(RoutingNetId net_id, bool value) {
    /*Returns if the budgets have been loaded yet*/
    if (set) {
        should_reroute_for_hold[net_id] = value;
    }
}

bool route_budgets::get_should_reroute_for_skew(RoutingNetId net_id) const {
    if (!set)
        return false;

    VTR_ASSERT_SAFE(net_id.is_valid());
    auto iter = should_reroute_for_skew.find(net_id);

    // If the map does not contain the net id, the net should not be rerouted
    // for skew (false by default).
    if (iter == should_reroute_for_skew.end())
        return false;

    return iter->second;
}

void route_budgets::set_should_reroute_for_skew(RoutingNetId net_id, bool value) {
    VTR_ASSERT_SAFE(net_id.is_valid());
    if (set) {
        should_reroute_for_skew[net_id] = value;
    }
}

void route_budgets::set_rcv_flag_for_all(bool flag) {
    for (auto net_id : net_list_.nets()) {
        use_rcv[net_id][0] = false;
        for (auto pin_id : net_list_.net_sinks(net_id)) {
            use_rcv[net_id][net_list_.pin_net_index(pin_id)] = flag;
        }
    }
}

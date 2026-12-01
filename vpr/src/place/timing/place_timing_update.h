#pragma once
/**
 * @file place_timing_update.h
 * @brief Timing update routines used by the VPR placer.
 */

#include <optional>

#include "net_pin_timing_invalidator_fwd.h"

class PlacerState;
struct t_pl_blocks_to_be_moved;
struct PlaceCritParams;
class PlacerCriticalities;
class PlacerSetupSlacks;
class PlaceDelayModel;
class SetupTimingInfo;
class t_placer_costs;

///@brief Initialize the timing information and structures in the placer.
void initialize_timing_info(const PlaceCritParams& crit_params,
                            const PlaceDelayModel* delay_model,
                            PlacerCriticalities* criticalities,
                            std::optional<PlacerSetupSlacks>& setup_slacks,
                            ClusterPinTimingInvalidator* pin_timing_invalidator,
                            SetupTimingInfo* timing_info,
                            t_placer_costs* costs,
                            PlacerState& placer_state);

///@brief Updates every timing related classes, variables and structures.
void perform_full_timing_update(const PlaceCritParams& crit_params,
                                const PlaceDelayModel* delay_model,
                                PlacerCriticalities* criticalities,
                                std::optional<PlacerSetupSlacks>& setup_slacks,
                                ClusterPinTimingInvalidator* pin_timing_invalidator,
                                SetupTimingInfo* timing_info,
                                t_placer_costs* costs,
                                PlacerState& placer_state);

///@brief Update timing information based on the current block positions.
void update_timing_classes(const PlaceCritParams& crit_params,
                           SetupTimingInfo* timing_info,
                           PlacerCriticalities* criticalities,
                           std::optional<PlacerSetupSlacks>& setup_slacks,
                           ClusterPinTimingInvalidator* pin_timing_invalidator);

///@brief Invalidates the timing of the connections affected by the specified block moves.
void invalidate_affected_connections(const t_pl_blocks_to_be_moved& blocks_affected,
                                     ClusterPinTimingInvalidator* pin_timing_invalidator);

///@brief Updates the timing driven (td) costs.
void update_timing_cost(const PlaceDelayModel* delay_model,
                        const PlacerCriticalities* criticalities,
                        PlacerState& placer_state,
                        double* timing_cost);

///@brief Incrementally updates timing cost based on the current delays and criticality estimates.
void update_td_costs(const PlaceDelayModel* delay_model,
                     const PlacerCriticalities& place_crit,
                     PlacerState& placer_state,
                     double* timing_cost);

///@brief Recomputes timing cost from scratch based on the current delays and criticality estimates.
void comp_td_costs(const PlaceDelayModel* delay_model,
                   const PlacerCriticalities& place_crit,
                   PlacerState& placer_state,
                   double* timing_cost);

/**
 * @brief Commit all the setup slack values from the PlacerSetupSlacks
 *        class to `connection_setup_slack`.
 */
void commit_setup_slacks(const PlacerSetupSlacks& setup_slacks,
                         PlacerState& placer_state);

///@brief Verify that the values in `connection_setup_slack` matches PlacerSetupSlacks.
bool verify_connection_setup_slacks(const PlacerSetupSlacks& setup_slacks,
                                    const PlacerState& placer_state);

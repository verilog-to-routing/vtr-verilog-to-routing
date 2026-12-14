#pragma once
/**
 * @file
 * @brief Factory functions for the implementations of the timing info interfaces (timing_info.h).
 *
 * The implementations instantiate the (heavily templated) tatum timing analyzers, which are very slow to compile. They are
 * therefore confined to concrete_timing_info.cpp, instead of being compiled by every file which performs timing analysis.
 */

#include <memory>

#include "timing_info.h"
#include "vpr_types.h"

/** Create a SetupTimingInfo for the given delay calculator */
std::unique_ptr<SetupTimingInfo> make_setup_timing_info(std::shared_ptr<const tatum::DelayCalculator> delay_calculator, e_timing_update_type update_type);

/** Create a HoldTimingInfo for the given delay calculator */
std::unique_ptr<HoldTimingInfo> make_hold_timing_info(std::shared_ptr<const tatum::DelayCalculator> delay_calculator, e_timing_update_type update_type);

/** Create a SetupHoldTimingInfo for the given delay calculator */
std::unique_ptr<SetupHoldTimingInfo> make_setup_hold_timing_info(std::shared_ptr<const tatum::DelayCalculator> delay_calculator, e_timing_update_type update_type);

/** Create a timing info object which does no timing analysis, and returns
 * place-holder values. This is useful to running timing driven algorithms
 * with timing disabled */
std::unique_ptr<SetupHoldTimingInfo> make_constant_timing_info(const float criticality);

/** Create a tatum analyzer which performs a full (i.e. non-incremental) setup analysis. Use this instead of a SetupTimingInfo
 * if the slacks and criticalities of the individual pins are not needed. */
std::unique_ptr<tatum::SetupTimingAnalyzer> make_full_setup_timing_analyzer(const tatum::TimingGraph& timing_graph,
                                                                            const tatum::TimingConstraints& timing_constraints,
                                                                            const tatum::DelayCalculator& delay_calculator);

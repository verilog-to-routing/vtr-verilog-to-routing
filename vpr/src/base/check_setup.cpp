
#include "check_setup.h"

#include "vtr_log.h"
#include "vpr_types.h"
#include "vpr_error.h"
#include "globals.h"
#include "setup_grid.h"

static constexpr int DYMANIC_PORT_RANGE_MIN = 49152;
static constexpr int DYNAMIC_PORT_RANGE_MAX = 65535;

void check_setup(const t_vpr_setup& vpr_setup, const t_chan_width_dist& chans) {
    const t_packer_opts& packer_opts = vpr_setup.PackerOpts;
    const t_placer_opts& placer_opts = vpr_setup.PlacerOpts;
    const t_ap_opts& ap_opts = vpr_setup.APOpts;
    const t_router_opts& router_opts = vpr_setup.RouterOpts;
    const t_server_opts& server_opts = vpr_setup.ServerOpts;
    const t_det_routing_arch& routing_arch = vpr_setup.RoutingArch;
    const std::vector<t_segment_inf>& segments = vpr_setup.Segments;
    const t_timing_inf& timing = vpr_setup.Timing;
    const int device_width = vpr_setup.device_width;
    const std::string& device_layout = vpr_setup.device_layout;

    if (!timing.timing_analysis_enabled && packer_opts.timing_driven) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Packing cannot be timing driven without timing analysis enabled\n");
    }

    if (device_width > 0 && device_layout != "auto") {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "--device_width is only valid when --device is 'auto'\n");
    }

    if (device_width < 0 && device_layout == "auto") {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "--device_width must be non-negative when --device is 'auto'\n");
    }

    if (packer_opts.load_flat_placement) {
        if (!has_fixed_device_size(vpr_setup)) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Legalization requires a fixed device layout.\n");
        }
        if (!placer_opts.constraints_file.empty()) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Cannot specify a fixed clusters file when running legalization.\n");
        }
    }

    if (e_route_type::GLOBAL == router_opts.route_type
        && placer_opts.place_algorithm.is_timing_driven()) {
        /* Works, but very weird.  Can't optimize timing well, since you're
         * not doing proper architecture delay modelling. */
        VTR_LOG_WARN(
            "Using global routing with timing-driven placement. "
            "This is allowed, but strange, and circuit speed will suffer.\n");
    }

    if (!timing.timing_analysis_enabled
        && (placer_opts.place_algorithm.is_timing_driven())) {
        /* May work, not tested */
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Timing analysis must be enabled for timing-driven placement.\n");
    }

    // The placer only builds its timing data structures when the anneal is timing driven.
    if (placer_opts.place_quench_algorithm.is_timing_driven()
        && !placer_opts.place_algorithm.is_timing_driven()) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "A timing-driven --place_quench_algorithm requires a timing-driven --place_algorithm.\n");
    }

    if (placer_opts.do_placement == e_stage_action::SKIP && (!placer_opts.constraints_file.empty())) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "A block location file requires that placement is enabled.\n");
    }

    if (placer_opts.place_algorithm.is_timing_driven() && placer_opts.place_static_move_prob.size() > NUM_PL_MOVE_TYPES) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "The number of provided placer move probabilities (%d) should equal or less than the total number of supported moves (%d).\n",
                        placer_opts.place_static_move_prob.size(),
                        NUM_PL_MOVE_TYPES);
    }

    if (!placer_opts.place_algorithm.is_timing_driven() && placer_opts.place_static_move_prob.size() > NUM_PL_NONTIMING_MOVE_TYPES) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "The number of placer non timing move probabilities (%d) should equal to or less than the total number of supported moves (%d).\n",
                        placer_opts.place_static_move_prob.size(),
                        NUM_PL_MOVE_TYPES);
    }

    if (placer_opts.place_auto_init_t_scale < 0.0) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Cannot have negative annealer auto initial temperature scale.\n");
    }

    if (placer_opts.interposer_cost_params.net_cost_change_threshold < 0.0) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Cannot have negative interposer net cost change threshold.\n");
    }

    if (placer_opts.interposer_cost_params.two_stage_net_cost_first_stage_type == e_interposer_net_cost_type::TWO_STAGE
        || placer_opts.interposer_cost_params.two_stage_net_cost_second_stage_type == e_interposer_net_cost_type::TWO_STAGE) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Two-stage interposer net cost stage types must be concrete cost models.\n");
    }

    // Rules for doing Analytical Placement
    if (ap_opts.doAP != e_stage_action::SKIP) {
        // Make sure that the --place option was not set.
        if (placer_opts.do_placement != e_stage_action::SKIP) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Cannot perform both analytical and non-analytical placement.\n");
        }
        // Make sure that the --pack option was not set.
        if (packer_opts.doPacking != e_stage_action::SKIP) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Analytical placement should skip packing.\n");
        }

        // Make sure that the timing tradeoff is valid.
        if (ap_opts.ap_timing_tradeoff < 0.0f || ap_opts.ap_timing_tradeoff > 1.0f) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "ap_timing_tradeoff expects a value between 0.0 and 1.0");
        }

        // Make sure that the high fanout threshold for solver is valid.
        if (ap_opts.ap_high_fanout_threshold <= 1) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "ap_high_fanout_threshold should be greater than 1");
        }

        // When only running global placement, there is no clustered placement
        // for the later stages of the flow to use.
        if (ap_opts.stop_after_global_placement) {
            if (router_opts.doRouting != e_stage_action::SKIP
                || vpr_setup.AnalysisOpts.doAnalysis != e_stage_action::SKIP) {
                VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                                "--global_place only runs global placement and cannot be combined with "
                                "routing or analysis. Use --analytical_place to run the full analytical "
                                "placement flow.\n");
            }
            if (!vpr_setup.FileNameOpts.write_flat_place_file.empty()) {
                VTR_LOG_WARN("--write_flat_place is ignored when only running global placement "
                             "(--global_place). Use --write_post_gp_flat_place instead.\n");
            }
            if (!vpr_setup.FileNameOpts.write_legalized_flat_place_file.empty()) {
                VTR_LOG_WARN("--write_legalized_flat_place is ignored when only running global "
                             "placement (--global_place). Use --write_post_gp_flat_place instead.\n");
            }
        }

        // Delta delay override model is not supported for AP.
        if (placer_opts.delay_model_type == PlaceDelayModelType::DELTA_OVERRIDE) {
            // NOTE: This is disabled for AP since this uses pins on the tile to
            //       estimate delay; however, AP uses a flat placement.
            // TODO: It may be possible for global placement to use one delay model
            //       and detailed placement to use another. I do not know if there
            //       will ever be a benefit to this; so for now it should be safe
            //       to just error out here.
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Analytical placement does not support the delta_override model. "
                            "Use either simple or delta instead.");
        }
    }

    if (router_opts.doRouting != e_stage_action::SKIP) {
        if (!timing.timing_analysis_enabled
            && (DEMAND_ONLY != router_opts.base_cost_type && DEMAND_ONLY_NORMALIZED_LENGTH != router_opts.base_cost_type)) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "base_cost_type must be demand_only or demand_only_normalized_length when timing analysis is disabled.\n");
        }
    }

    if (router_opts.mp.enabled) {
        // An RR node's capacity is stored in a short
        constexpr int MAX_RR_NODE_CAPACITY = 32767;
        if (router_opts.mp.link_capacity < 1 || router_opts.mp.link_capacity > MAX_RR_NODE_CAPACITY
            || router_opts.mp.endpoint_capacity < 1 || router_opts.mp.endpoint_capacity > MAX_RR_NODE_CAPACITY) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "mp_link_capacity and mp_endpoint_capacity must be between 1 and %d.\n", MAX_RR_NODE_CAPACITY);
        }
        if (router_opts.mp.hop_cost < 0. || router_opts.mp.message_cost < 0.) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "mp_hop_cost and mp_message_cost must not be negative.\n");
        }
        if (e_route_type::DETAILED != router_opts.route_type) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "mp_routing requires detailed routing.\n");
        }
    }

    if (e_route_type::DETAILED == router_opts.route_type) {
        if ((chans.chan_x_dist.type != e_stat::UNIFORM)
            || (chans.chan_y_dist.type != e_stat::UNIFORM)) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Detailed routing currently only supported on FPGAs with uniform channel distributions.\n");
        }
    }

    for (int i = 0; i < (int)segments.size(); ++i) {
        int opin_switch_idx = segments[i].arch_opin_switch;
        auto& device_ctx = g_vpr_ctx.device();
        if (!device_ctx.arch_switch_inf[opin_switch_idx].buffered()) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "arch_opin_switch (#%d) of segment type #%d is not buffered.\n", opin_switch_idx, i);
        }
    }

    if ((placer_opts.place_chan_width != NO_FIXED_CHANNEL_WIDTH) && placer_opts.place_chan_width < 0) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Place channel width must be positive.\n");
    }
    if ((router_opts.fixed_channel_width != NO_FIXED_CHANNEL_WIDTH) && router_opts.fixed_channel_width < 0) {
        VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                        "Routing channel width must be positive.\n");
    }

    if (UNI_DIRECTIONAL == routing_arch.directionality) {
        if ((router_opts.fixed_channel_width != NO_FIXED_CHANNEL_WIDTH)
            && (router_opts.fixed_channel_width % 2 > 0)) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Routing channel width must be even for unidirectional.\n");
        }
        if ((placer_opts.place_chan_width != NO_FIXED_CHANNEL_WIDTH)
            && (placer_opts.place_chan_width % 2 > 0)) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Place channel width must be even for unidirectional.\n");
        }
    }

    if (server_opts.is_server_mode_enabled) {
        if (server_opts.port_num < DYMANIC_PORT_RANGE_MIN || server_opts.port_num > DYNAMIC_PORT_RANGE_MAX) {
            VPR_FATAL_ERROR(VPR_ERROR_OTHER,
                            "Specified server port number `--port %d` is out of range [%d-%d]. Please specify a port number within that range.\n",
                            server_opts.port_num, DYMANIC_PORT_RANGE_MIN, DYNAMIC_PORT_RANGE_MAX);
        }
    }
}

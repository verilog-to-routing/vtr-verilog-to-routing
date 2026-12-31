/**
 * @file
 * @author  Alex Singer and Robert Luo
 * @date    October 2024
 * @brief   The definitions of the analytical solvers used in the AP flow and
 *          their base class.
 */

#include "analytical_solver.h"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <memory>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include "PreClusterTimingManager.h"
#include "atom_netlist.h"
#include "atom_netlist_fwd.h"
#include "device_grid.h"
#include "flat_placement_types.h"
#include "partial_placement.h"
#include "ap_netlist.h"
#include "place_delay_model.h"
#include "timing_info.h"
#include "vpr_error.h"
#include "vtr_assert.h"
#include "vtr_math.h"
#include "vtr_time.h"
#include "vtr_vector.h"

#ifdef VPR_USE_TBB
#include <tbb/parallel_for.h>
#include <tbb/parallel_invoke.h>
#endif

// The eigen library contains a warning in GCC13 for a null dereference. This
// causes the CI build to fail due to the warning. Ignoring the warning for
// these include files. Using push to return to the state of GCC diagnostics.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnull-dereference"

#include <Eigen/src/Core/products/Parallelizer.h>
#include <Eigen/src/SparseCore/SparseMatrix.h>
#include <Eigen/SVD>
#include <Eigen/Sparse>
#include <Eigen/Eigenvalues>
#include <Eigen/IterativeLinearSolvers>

// Pop the GCC diagnostics state back to what it was before.
#pragma GCC diagnostic pop

/**
 * @brief Decides if the per dimension linear systems are solved at the same
 *        time for the given threading mode.
 *
 * Errors out if the concurrent mode has fewer threads than linear systems.
 */
static bool should_solve_systems_concurrently(e_ap_solver_threading solver_threading,
                                              unsigned num_threads,
                                              unsigned num_systems) {
    switch (solver_threading) {
        case e_ap_solver_threading::Sequential:
            return false;
        case e_ap_solver_threading::Concurrent:
            // The concurrent mode needs at least one thread per linear system.
            if (num_threads < num_systems) {
                VPR_FATAL_ERROR(VPR_ERROR_AP,
                                "--ap_solver_threading concurrent needs at least %u threads (one per linear system), but only %u are available.\n"
                                "Increase --num_workers or use a different --ap_solver_threading mode.\n",
                                num_systems, num_threads);
            }
            return true;
        case e_ap_solver_threading::Auto:
            // Solve concurrently only when each system can get at least two threads.
            return num_threads >= 2 * num_systems;
        default:
            VPR_FATAL_ERROR(VPR_ERROR_AP, "Unrecognized analytical solver threading mode");
    }
    return false;
}

std::unique_ptr<AnalyticalSolver> make_analytical_solver(e_ap_analytical_solver solver_type,
                                                         const APNetlist& netlist,
                                                         const DeviceGrid& device_grid,
                                                         const AtomNetlist& atom_netlist,
                                                         const PreClusterTimingManager& pre_cluster_timing_manager,
                                                         std::shared_ptr<PlaceDelayModel> place_delay_model,
                                                         float ap_timing_tradeoff,
                                                         unsigned num_threads,
                                                         e_ap_solver_threading solver_threading,
                                                         int log_verbosity) {
    // Get the total number of threads that the solver can use.
    unsigned total_num_threads = num_threads;
    if (num_threads == 0) {
        total_num_threads = std::thread::hardware_concurrency();
    }

    // Get the number of linear systems the solver solves in each iteration.
    // There is one system per dimension. The z dimension is only solved on
    // multi-layer devices.
    unsigned num_systems = 2;
    if (device_grid.get_num_layers() > 1) {
        num_systems = 3;
    }

    // Decide if the linear systems are solved at the same time.
    bool solve_systems_concurrently = should_solve_systems_concurrently(solver_threading,
                                                                        total_num_threads,
                                                                        num_systems);

    // When the systems are solved concurrently, the threads are split evenly
    // between them. Otherwise each solve uses every thread.
    unsigned eigen_num_threads = total_num_threads;
    if (solve_systems_concurrently) {
        VTR_ASSERT(total_num_threads >= num_systems);
        eigen_num_threads = total_num_threads / num_systems;

        // Warn if the threads cannot be split evenly between the systems.
        if (total_num_threads % num_systems != 0) {
            VTR_LOG_WARN("The number of threads (%u) is not divisible by the number of "
                         "linear systems solved concurrently (%u). The analytical solver "
                         "will use %u threads per system (%u threads in total).\n",
                         total_num_threads, num_systems,
                         eigen_num_threads, eigen_num_threads * num_systems);
        }
    }
    // Set the number of threads globally used by Eigen (if OpenMP is enabled).
    // NOTE: Since this is a global update, all solvers will have this number
    //       of threads.
    Eigen::setNbThreads(eigen_num_threads);

    // Based on the solver type passed in, build the solver.
    switch (solver_type) {
        case e_ap_analytical_solver::Identity:
            return std::make_unique<IdentityAnalyticalSolver>(netlist,
                                                              device_grid,
                                                              atom_netlist,
                                                              ap_timing_tradeoff,
                                                              log_verbosity);
        case e_ap_analytical_solver::QP_Hybrid:
            return std::make_unique<QPHybridSolver>(netlist,
                                                    device_grid,
                                                    atom_netlist,
                                                    pre_cluster_timing_manager,
                                                    ap_timing_tradeoff,
                                                    solve_systems_concurrently,
                                                    log_verbosity);
        case e_ap_analytical_solver::LP_B2B:
            return std::make_unique<B2BSolver>(netlist,
                                               device_grid,
                                               atom_netlist,
                                               pre_cluster_timing_manager,
                                               place_delay_model,
                                               ap_timing_tradeoff,
                                               total_num_threads,
                                               solve_systems_concurrently,
                                               log_verbosity);
        default:
            VPR_FATAL_ERROR(VPR_ERROR_AP,
                            "Unrecognized analytical solver type");
            break;
    }
    return nullptr;
}

AnalyticalSolver::AnalyticalSolver(const APNetlist& netlist,
                                   const AtomNetlist& atom_netlist,
                                   const DeviceGrid& device_grid,
                                   float ap_timing_tradeoff,
                                   int log_verbosity)
    : netlist_(netlist)
    , atom_netlist_(atom_netlist)
    , blk_id_to_row_id_(netlist.blocks().size(), APRowId::INVALID())
    , row_id_to_blk_id_(netlist.blocks().size(), APBlockId::INVALID())
    , net_weights_(netlist.nets().size(), 1.0f)
    , device_grid_width_(device_grid.width())
    , device_grid_height_(device_grid.height())
    , device_grid_num_layers_(device_grid.get_num_layers())
    , ap_timing_tradeoff_(ap_timing_tradeoff)
    , log_verbosity_(log_verbosity) {

    // Mark completely disconnected blocks. Since these blocks are not connected
    // to any nets that we care about for AP, we should not pass them into the
    // AP solver.
    vtr::vector<APBlockId, bool> block_is_used(netlist.blocks().size(), false);
    for (APNetId net_id : netlist.nets()) {
        if (netlist.net_is_ignored(net_id))
            continue;
        for (APPinId pin_id : netlist.net_pins(net_id)) {
            APBlockId blk_id = netlist.pin_block(pin_id);
            block_is_used[blk_id] = true;
        }
    }

    // Get the number of moveable blocks in the netlist and create a unique
    // row ID from [0, num_moveable_blocks) for each moveable block in the
    // netlist.
    num_moveable_blocks_ = 0;
    num_fixed_blocks_ = 0;
    size_t current_row_id = 0;
    for (APBlockId blk_id : netlist.blocks()) {
        if (netlist.block_mobility(blk_id) == APBlockMobility::FIXED)
            num_fixed_blocks_++;
        if (netlist.block_mobility(blk_id) != APBlockMobility::MOVEABLE)
            continue;
        // If this block is disconnected (unused), add it to the disconnected
        // blocks vector and skip creating a row ID for it.
        if (!block_is_used[blk_id]) {
            disconnected_blocks_.push_back(blk_id);
            continue;
        }
        APRowId new_row_id = APRowId(current_row_id);
        blk_id_to_row_id_[blk_id] = new_row_id;
        row_id_to_blk_id_[new_row_id] = blk_id;
        current_row_id++;
        num_moveable_blocks_++;
    }
}

void IdentityAnalyticalSolver::solve(unsigned iteration, PartialPlacement& p_placement) {
    // If this is not the first iteration, return the partial placement (i.e.
    // the previously partially legalized solution).
    if (iteration != 0)
        return;

    // If this is the first iteration, we need to create a starting placement
    // to act as the starting point.
    // TODO: It may be convenient to create a class which creates the initial
    //       placement. That way we can use different initial placements with
    //       the identity solver not optimizing.
    // Place all of the moveable blocks at the center of the device.
    for (APBlockId blk_id : netlist_.blocks()) {
        VTR_ASSERT_DEBUG(blk_id.is_valid());
        if (netlist_.block_mobility(blk_id) != APBlockMobility::MOVEABLE)
            continue;

        p_placement.block_x_locs[blk_id] = device_grid_width_ / 2.0;
        p_placement.block_y_locs[blk_id] = device_grid_height_ / 2.0;
        VTR_ASSERT_SAFE(device_grid_num_layers_ > 0);
        p_placement.block_layer_nums[blk_id] = (device_grid_num_layers_ - 1) / 2.0;
    }
}

void IdentityAnalyticalSolver::update_net_weights(const PreClusterTimingManager& pre_cluster_timing_manager) {
    (void)pre_cluster_timing_manager;
    // Do nothing.
}

void IdentityAnalyticalSolver::print_statistics() {
    // Do nothing.
}

/**
 * @brief Helper method to add a connection between a src moveable node and a
 *        target APBlock with the given weight. This updates the tripleList and
 *        the constant vectors with the values necessary to solve the quadratic
 *        objective function.
 *
 * The A_sparse matrix is square and symmetric, so the use of the "row_id" as
 * input is arbitrary; it could easily have been "src_col_id".
 *
 * The src_row_id always represents a moveable node in the linear system. It can
 * represent a moveable APBlock or a star node.
 *
 * The target_blk_id may be either a moveable or fixed block.
 *
 * If the target block (t) is moveable, with source row s:
 *      A[s][s] = A[s][s] + weight
 *      A[t][t] = A[t][t] + weight
 *      A[s][t] = A[s][t] - weight
 *      A[t][s] = A[t][s] - weight
 * If the target block is fixed:
 *      A[s][s] = A[s][s] + weight
 *      b[s] = b[s] + pos[block(t)] * weight
 *
 * These update equations come from taking the partial derivatives of the
 * quadratic objective function w.r.t the moveable block locations. This is
 * explained in detail in the FastPlace paper.
 */
static inline void add_connection_to_system(size_t src_row_id,
                                            APBlockId target_blk_id,
                                            double weight,
                                            std::vector<Eigen::Triplet<double>>& tripletList,
                                            Eigen::VectorXd& b_x,
                                            Eigen::VectorXd& b_y,
                                            Eigen::SparseMatrix<double>& A_sparse,
                                            vtr::vector<APBlockId, APRowId>& blk_id_to_row_id,
                                            const APNetlist& netlist) {
    // Verify that this is a valid row.
    VTR_ASSERT_DEBUG(src_row_id < (size_t)A_sparse.rows());
    VTR_ASSERT_DEBUG(A_sparse.rows() == A_sparse.cols());
    // Verify that this is a valid block id.
    VTR_ASSERT_DEBUG(target_blk_id.is_valid());
    // The src_row_id is always a moveable block (rows in the matrix always
    // correspond to a moveable APBlock or a star node.
    if (netlist.block_mobility(target_blk_id) == APBlockMobility::MOVEABLE) {
        // If the target is also moveable, update the coefficient matrix.
        size_t target_row_id = (size_t)blk_id_to_row_id[target_blk_id];
        VTR_ASSERT_DEBUG(target_row_id < (size_t)A_sparse.rows());
        tripletList.emplace_back(src_row_id, src_row_id, weight);
        tripletList.emplace_back(target_row_id, target_row_id, weight);
        tripletList.emplace_back(src_row_id, target_row_id, -weight);
        tripletList.emplace_back(target_row_id, src_row_id, -weight);
    } else {
        // If the target is fixed, update the coefficient matrix and the
        // constant vectors.
        tripletList.emplace_back(src_row_id, src_row_id, weight);
        VTR_ASSERT_DEBUG(netlist.block_loc(target_blk_id).x >= 0);
        VTR_ASSERT_DEBUG(netlist.block_loc(target_blk_id).y >= 0);
        // FIXME: These fixed block locations are aligned to the anchor of
        //        the tiles they are in. This is not correct. A method
        //        should be added to the netlist class or to a util file
        //        which can get a more accurate position.
        double blk_loc_x = netlist.block_loc(target_blk_id).x;
        double blk_loc_y = netlist.block_loc(target_blk_id).y;
        b_x(src_row_id) += weight * blk_loc_x;
        b_y(src_row_id) += weight * blk_loc_y;
    }
}

void QPHybridSolver::init_linear_system() {
    // Count the number of star nodes that the netlist will have.
    size_t num_star_nodes = 0;
    unsigned num_nets = 0;
    for (APNetId net_id : netlist_.nets()) {
        if (netlist_.net_is_ignored(net_id))
            continue;
        num_nets++;
        if (netlist_.net_pins(net_id).size() > star_num_pins_threshold)
            num_star_nodes++;
    }

    // Initialize the linear system with zeros.
    num_variables_ = num_moveable_blocks_ + num_star_nodes;
    A_sparse = Eigen::SparseMatrix<double>(num_variables_, num_variables_);
    b_x = Eigen::VectorXd::Zero(num_variables_);
    b_y = Eigen::VectorXd::Zero(num_variables_);

    // Create a list of triplets that will be used to create the sparse
    // coefficient matrix. This is the method recommended by Eigen to initialize
    // this matrix.
    // A triplet represents a non-zero entry in a sparse matrix:
    //      (row index, col index, value)
    // Where triplets at the same (row index, col index) are summed together.
    std::vector<Eigen::Triplet<double>> tripletList;
    // Reserve enough space for the triplets. This is just to help with
    // performance.
    // TODO: This can be made more space-efficient by getting the average fanout
    //       of all nets in the APNetlist. Ideally this should be not enough
    //       space, but be within a constant factor.
    tripletList.reserve(num_nets);

    // Create the connections using a hybrid connection model of the star and
    // clique connection models.
    size_t star_node_offset = 0;
    for (APNetId net_id : netlist_.nets()) {
        if (netlist_.net_is_ignored(net_id))
            continue;
        size_t num_pins = netlist_.net_pins(net_id).size();
        VTR_ASSERT_DEBUG(num_pins > 1);

        double net_weight = net_weights_[net_id];

        if (num_pins > star_num_pins_threshold) {
            // Create a star node and connect each block in the net to the star
            // node.
            // Using the weight from FastPlace
            // TODO: Investigate other weight terms.
            double w = net_weight * static_cast<double>(num_pins) / static_cast<double>(num_pins - 1);
            size_t star_node_id = num_moveable_blocks_ + star_node_offset;
            for (APPinId pin_id : netlist_.net_pins(net_id)) {
                APBlockId blk_id = netlist_.pin_block(pin_id);
                add_connection_to_system(star_node_id, blk_id, w, tripletList,
                                         b_x, b_y, A_sparse, blk_id_to_row_id_,
                                         netlist_);
            }
            star_node_offset++;
        } else {
            // Create a clique connection where every block in a net connects
            // exactly once to every other block in the net.
            // Using the weight from FastPlace
            // TODO: Investigate other weight terms.
            double w = net_weight * 1.0 / static_cast<double>(num_pins - 1);
            for (size_t ipin_idx = 0; ipin_idx < num_pins; ipin_idx++) {
                APPinId first_pin_id = netlist_.net_pin(net_id, ipin_idx);
                APBlockId first_blk_id = netlist_.pin_block(first_pin_id);
                for (size_t jpin_idx = ipin_idx + 1; jpin_idx < num_pins; jpin_idx++) {
                    APPinId second_pin_id = netlist_.net_pin(net_id, jpin_idx);
                    APBlockId second_blk_id = netlist_.pin_block(second_pin_id);
                    // Make sure that the first node is moveable. This makes
                    // creating the connection easier.
                    if (netlist_.block_mobility(first_blk_id) == APBlockMobility::FIXED) {
                        // If both blocks are fixed, no connection needs to be
                        // made; just continue.
                        if (netlist_.block_mobility(second_blk_id) == APBlockMobility::FIXED) {
                            continue;
                        }
                        // If the second block is moveable, swap the first and
                        // second block so the first block is the moveable one.
                        std::swap(first_blk_id, second_blk_id);
                    }
                    size_t first_row_id = (size_t)blk_id_to_row_id_[first_blk_id];
                    add_connection_to_system(first_row_id, second_blk_id, w, tripletList,
                                             b_x, b_y, A_sparse, blk_id_to_row_id_,
                                             netlist_);
                }
            }
        }
    }

    // Make sure that the number of star nodes created matches the number of
    // star nodes we pre-calculated we would have.
    VTR_ASSERT_SAFE(num_star_nodes == star_node_offset);

    // Populate the A_sparse matrix using the triplets.
    A_sparse.setFromTriplets(tripletList.begin(), tripletList.end());
}

void QPHybridSolver::update_linear_system_with_anchors(
    Eigen::SparseMatrix<double>& A_sparse_diff,
    Eigen::VectorXd& b_x_diff,
    Eigen::VectorXd& b_y_diff,
    PartialPlacement& p_placement,
    unsigned iteration) {
    // Anchor weights grow exponentially with iteration.
    double coeff_pseudo_anchor = anchor_weight_mult_ * std::exp((double)iteration / anchor_weight_exp_fac_);
    for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
        APRowId row_id = APRowId(row_id_idx);
        APBlockId blk_id = row_id_to_blk_id_[row_id];
        double pseudo_w = coeff_pseudo_anchor;
        A_sparse_diff.coeffRef(row_id_idx, row_id_idx) += pseudo_w;
        b_x_diff(row_id_idx) += pseudo_w * p_placement.block_x_locs[blk_id];
        b_y_diff(row_id_idx) += pseudo_w * p_placement.block_y_locs[blk_id];
    }
}

void QPHybridSolver::init_guesses(const DeviceGrid& device_grid) {
    // If the number of fixed blocks is zero, initialized the guesses to the
    // center of the device.
    if (num_fixed_blocks_ == 0) {
        guess_x = Eigen::VectorXd::Constant(num_variables_, device_grid.width() / 2.0);
        guess_y = Eigen::VectorXd::Constant(num_variables_, device_grid.height() / 2.0);
        return;
    }

    // Compute the centroid of all fixed blocks in the netlist.
    t_flat_pl_loc centroid({0.0f, 0.0f, 0.0f});
    unsigned num_blks_summed = 0;
    for (APBlockId blk_id : netlist_.blocks()) {
        // We only get the centroid of fixed blocks since these are the only
        // blocks with positions that we know.
        if (netlist_.block_mobility(blk_id) != APBlockMobility::FIXED)
            continue;
        // Get the flat location of the fixed block.
        APFixedBlockLoc fixed_blk_loc = netlist_.block_loc(blk_id);
        VTR_ASSERT_SAFE(fixed_blk_loc.x != APFixedBlockLoc::UNFIXED_DIM);
        VTR_ASSERT_SAFE(fixed_blk_loc.y != APFixedBlockLoc::UNFIXED_DIM);
        VTR_ASSERT_SAFE(fixed_blk_loc.layer_num != APFixedBlockLoc::UNFIXED_DIM);
        t_flat_pl_loc flat_blk_loc;
        flat_blk_loc.x = fixed_blk_loc.x;
        flat_blk_loc.y = fixed_blk_loc.y;
        flat_blk_loc.layer = fixed_blk_loc.layer_num;
        // Accumulate into the centroid.
        centroid += flat_blk_loc;
        num_blks_summed++;
    }
    // Divide the sum by the number of fixed blocks.
    VTR_ASSERT_SAFE(num_blks_summed == num_fixed_blocks_);
    centroid /= static_cast<float>(num_blks_summed);

    // Set the guesses to the centroid location.
    guess_x = Eigen::VectorXd::Constant(num_variables_, centroid.x);
    guess_y = Eigen::VectorXd::Constant(num_variables_, centroid.y);
}

void QPHybridSolver::solve(unsigned iteration, PartialPlacement& p_placement) {
    // In the first iteration, if the number of fixed blocks is 0, set the
    // placement to be equal to the guess. The solver below will just set the
    // solution to the zero vector if we do not set it to the guess directly.
    if (iteration == 0 && num_fixed_blocks_ == 0) {
        store_solution_into_placement(guess_x, guess_y, p_placement);

        // Store disconnected blocks into solution at the center of the device
        for (APBlockId blk_id : disconnected_blocks_) {
            // All disconnected blocks should not have row IDs or be fixed blocks.
            VTR_ASSERT_SAFE(!blk_id_to_row_id_[blk_id].is_valid() && netlist_.block_mobility(blk_id) != APBlockMobility::FIXED);
            p_placement.block_x_locs[blk_id] = device_grid_width_ / 2.0f;
            p_placement.block_y_locs[blk_id] = device_grid_height_ / 2.0f;
        }

        return;
    }

    // Create a temporary linear system which will contain the original linear
    // system which may be updated to include the anchor points.
    Eigen::SparseMatrix<double> A_sparse_diff = Eigen::SparseMatrix<double>(A_sparse);
    Eigen::VectorXd b_x_diff = Eigen::VectorXd(b_x);
    Eigen::VectorXd b_y_diff = Eigen::VectorXd(b_y);
    // In the first iteration, the original linear system is used.
    // In any other iteration, use the moveable APBlocks current placement as
    //                         anchor-points (fixed block positions).
    if (iteration != 0) {
        update_linear_system_with_anchors(A_sparse_diff, b_x_diff, b_y_diff,
                                          p_placement, iteration);
    }
    // Verify that the constant vectors are valid.
    VTR_ASSERT_SAFE_MSG(!b_x_diff.hasNaN(), "b_x has NaN!");
    VTR_ASSERT_SAFE_MSG(!b_y_diff.hasNaN(), "b_y has NaN!");

    // Solve for x and y using the constant vectors. Both dimensions share the
    // same coefficient matrix.
    Eigen::VectorXd x;
    Eigen::VectorXd y;
    unsigned x_cg_iters = 0;
    unsigned y_cg_iters = 0;
    bool x_solve_succeeded = false;
    bool y_solve_succeeded = false;
    if (!solve_systems_concurrently_) {
        // Solve the systems one after the other, each using every thread.
        x_solve_succeeded = solve_linear_system(A_sparse_diff, b_x_diff, guess_x, x, x_cg_iters);
        y_solve_succeeded = solve_linear_system(A_sparse_diff, b_y_diff, guess_y, y, y_cg_iters);
    } else {
        // Solve the systems at the same time.
        thread_pool_->schedule_work([&]() {
            y_solve_succeeded = solve_linear_system(A_sparse_diff, b_y_diff, guess_y, y, y_cg_iters);
        });
        // The x system is solved on the calling thread.
        x_solve_succeeded = solve_linear_system(A_sparse_diff, b_x_diff, guess_x, x, x_cg_iters);
        thread_pool_->wait_for_all();
    }
    VTR_ASSERT_MSG(x_solve_succeeded, "Conjugate Gradient failed at solving b_x!");
    VTR_ASSERT_MSG(y_solve_succeeded, "Conjugate Gradient failed at solving b_y!");
    total_num_cg_iters_ += x_cg_iters + y_cg_iters;

    // Write the results back into the partial placement object.
    store_solution_into_placement(x, y, p_placement);

    // In the very first iteration, the solver must provide a location for all
    // of the blocks. The disconnected blocks will not be given a placement by
    // the solver above. Just put them in the middle of the device and let the
    // legalizer find good places for them. In future iterations, the prior
    // position of these blocks will already be in the p_placement object.
    if (iteration == 0) {
        for (APBlockId blk_id : disconnected_blocks_) {
            p_placement.block_x_locs[blk_id] = device_grid_width_ / 2.0;
            p_placement.block_y_locs[blk_id] = device_grid_height_ / 2.0;
        }
    }

    // Update the guess. The guess for the next iteration is the solution in
    // this iteration.
    guess_x = x;
    guess_y = y;
}

bool QPHybridSolver::solve_linear_system(const Eigen::SparseMatrix<double>& A,
                                         const Eigen::VectorXd& b,
                                         const Eigen::VectorXd& guess,
                                         Eigen::VectorXd& solution,
                                         unsigned& num_cg_iters) {
    // Set up the ConjugateGradient Solver using the coefficient matrix.
    // TODO: can change cg.tolerance to increase performance when needed
    //  - This tolerance may need to be a function of the number of nets.
    //  - Instead of normalizing the fixed blocks, the tolerance can be scaled
    //    by the size of the device.
    Eigen::ConjugateGradient<Eigen::SparseMatrix<double>, Eigen::Lower | Eigen::Upper> cg;
    cg.compute(A);
    if (cg.info() != Eigen::Success)
        return false;

    solution = cg.solveWithGuess(b, guess);
    num_cg_iters = cg.iterations();

    return cg.info() == Eigen::Success;
}

void QPHybridSolver::store_solution_into_placement(const Eigen::VectorXd& x_soln,
                                                   const Eigen::VectorXd& y_soln,
                                                   PartialPlacement& p_placement) {

    // NOTE: The first [0, num_moveable_blocks_) rows always represent the
    //       moveable APBlocks. The star nodes always come after and are ignored
    //       in the solution.
    for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
        APRowId row_id = APRowId(row_id_idx);
        APBlockId blk_id = row_id_to_blk_id_[row_id];
        VTR_ASSERT_DEBUG(blk_id.is_valid());
        VTR_ASSERT_DEBUG(netlist_.block_mobility(blk_id) == APBlockMobility::MOVEABLE);
        // Due to the iterative nature of CG, it is possible for the solver to
        // overstep 0 and return a negative number by an incredibly small margin.
        // Clamp the number to 0 in this case.
        // TODO: Should investigate good bounds on this, the bounds below were
        //       chosen since any difference higher than 1e-9 would concern me.
        double x_pos = x_soln[row_id_idx];
        if (x_pos < 0.0) {
            VTR_ASSERT_SAFE(std::abs(x_pos) < negative_soln_tolerance_);
            x_pos = 0.0;
        }
        double y_pos = y_soln[row_id_idx];
        if (y_pos < 0.0) {
            VTR_ASSERT_SAFE(std::abs(y_pos) < negative_soln_tolerance_);
            y_pos = 0.0;
        }
        p_placement.block_x_locs[blk_id] = x_pos;
        p_placement.block_y_locs[blk_id] = y_pos;
    }
}

void QPHybridSolver::update_net_weights(const PreClusterTimingManager& pre_cluster_timing_manager) {
    // For the quadratic solver, we use a basic net weighting scheme for adding
    // timing to the objective.
    //
    // NOTE: This is only for the quadratic solver, other solvers (like B2B) will
    //       likely set these weights to something else.

    // If the pre-cluster timing manager has not been initialized (i.e. timing
    // analysis is off), no need to update.
    if (!pre_cluster_timing_manager.is_valid())
        return;

    // For each of the nets, update the net weights.
    for (APNetId net_id : netlist_.nets()) {
        // Note: To save time, we do not compute the weights of nets that we
        //       do not care about for AP. This leaves their weights at 1.0 just
        //       in case they are accidentally used.
        if (netlist_.net_is_ignored(net_id))
            continue;

        AtomNetId atom_net_id = netlist_.net_atom_net(net_id);
        VTR_ASSERT_SAFE(atom_net_id.is_valid());

        float crit = pre_cluster_timing_manager.calc_net_setup_criticality(atom_net_id, atom_netlist_);

        // When optimizing for WL, the net weights are just set to 1 (meaning
        // that we want to minimize the WL of nets).
        // When optimizing for timing, the net weights are set to the timing
        // criticality, which is based on the lowest slack of any edge belonging
        // to this net.
        // The intuition is that we care more about shrinking the wirelength of
        // more critical connections than less critical ones.
        // Use the AP timing trade-off term to linearly interpolate between these
        // weighting terms.
        net_weights_[net_id] = ap_timing_tradeoff_ * crit + (1.0f - ap_timing_tradeoff_);
    }
}

void QPHybridSolver::print_statistics() {
    VTR_LOG("QP-Hybrid Solver Statistics:\n");
    VTR_LOG("\tTotal number of CG iterations: %u\n", total_num_cg_iters_);
}

B2BSolver::B2BSolver(const APNetlist& ap_netlist,
                     const DeviceGrid& device_grid,
                     const AtomNetlist& atom_netlist,
                     const PreClusterTimingManager& pre_cluster_timing_manager,
                     std::shared_ptr<PlaceDelayModel> place_delay_model,
                     float ap_timing_tradeoff,
                     unsigned num_threads,
                     bool solve_systems_concurrently,
                     int log_verbosity)
    : AnalyticalSolver(ap_netlist,
                       atom_netlist,
                       device_grid,
                       ap_timing_tradeoff,
                       log_verbosity)
    , pre_cluster_timing_manager_(pre_cluster_timing_manager)
    , place_delay_model_(place_delay_model)
#ifdef VPR_USE_TBB
    , num_threads_(std::max(1u, num_threads))
#endif
    , solve_systems_concurrently_(solve_systems_concurrently) {
#ifndef VPR_USE_TBB
    (void)num_threads;
#endif

    // The calling thread solves the x system, so the pool needs one thread for
    // each of the other systems.
    if (solve_systems_concurrently_) {
        size_t num_pool_threads = 1;
        if (has_multiple_layers()) {
            num_pool_threads = 2;
        }
        thread_pool_.emplace(num_pool_threads);
    }

    // Reserve space for the triplet lists once here, since their buffers are
    // reused for every linear system built by this solver.
    // Roughly 4 triplets are emitted per pin; reserving less than that was
    // measured to cause several reallocations per build.
    size_t triplet_reserve = (9 * ap_netlist.pins().size()) / 2;
    triplet_list_x_.reserve(triplet_reserve);
    triplet_list_y_.reserve(triplet_reserve);
    if (has_multiple_layers()) {
        triplet_list_z_.reserve(triplet_reserve);
    }
}

void B2BSolver::solve(unsigned iteration, PartialPlacement& p_placement) {
    // Store an initial placement into the p_placement object as a starting point
    // for the B2B solver.
    if (iteration == 0) {
        // If there are no fixed blocks, running bound2bound will always yield
        // the trivial solution (all blocks on top of each other anywhere on the
        // device). Skip having to solve for this by just putting all the blocks
        // at the center of the device.
        // TODO: This can be further improved by using the average compatible
        //       tile location for each AP block. The center is just an
        //       approximation.
        if (num_fixed_blocks_ == 0) {
            for (APBlockId blk_id : netlist_.blocks()) {
                VTR_ASSERT_SAFE(netlist_.block_mobility(blk_id) != APBlockMobility::FIXED);
                p_placement.block_x_locs[blk_id] = device_grid_width_ / 2.0;
                p_placement.block_y_locs[blk_id] = device_grid_height_ / 2.0;
            }

            block_x_locs_solved = p_placement.block_x_locs;
            block_y_locs_solved = p_placement.block_y_locs;
            if (has_multiple_layers()) {
                std::ranges::fill(p_placement.block_layer_nums, (device_grid_num_layers_ - 1) / 2.0);
                block_z_locs_solved = p_placement.block_layer_nums;
            }
            return;
        }

        // In the first iteration, we have no prior information.
        // Run the initial placer to get a first guess.
        switch (initial_placement_ty_) {
            case e_initial_placement_type::LeastDense:
                initialize_placement_least_dense(p_placement);
                break;
            default:
                VPR_FATAL_ERROR(VPR_ERROR_AP, "Unknown initial placement type");
        }
    } else {
        // After the first iteration, the prior solved solution will serve as
        // the best starting points for the bounds.

        // Save the legalized solution; we need it for the anchors.
        block_x_locs_legalized = p_placement.block_x_locs;
        block_y_locs_legalized = p_placement.block_y_locs;
        if (has_multiple_layers()) {
            block_z_locs_legalized = p_placement.block_layer_nums;
        }

        // Store last solved position into p_placement for b2b model
        p_placement.block_x_locs = block_x_locs_solved;
        p_placement.block_y_locs = block_y_locs_solved;
        if (has_multiple_layers()) {
            p_placement.block_layer_nums = block_z_locs_solved;
        }
    }

    // Pre-compute the timing connection weights. They are constant for the whole
    // B2B loop below, so this avoids recomputing them on every bound update.
    if (pre_cluster_timing_manager_.is_valid() && iteration != 0) {
        compute_timing_conn_weights();
    }

    // Run the B2B solver using p_placement as a starting point.
    b2b_solve_loop(iteration, p_placement);

    // Store the solved solutions for the next iteration.
    block_x_locs_solved = p_placement.block_x_locs;
    block_y_locs_solved = p_placement.block_y_locs;
    if (has_multiple_layers()) {
        block_z_locs_solved = p_placement.block_layer_nums;
    }
}

void B2BSolver::initialize_placement_least_dense(PartialPlacement& p_placement) {
    // Find a gap for the blocks such that each block can fit onto the device
    // if they were evenly spaced by this gap.
    size_t num_tiles_per_layer = device_grid_width_ * device_grid_height_;
    VTR_ASSERT_SAFE(device_grid_num_layers_ > 0);
    unsigned num_blocks_per_layer = num_moveable_blocks_ / device_grid_num_layers_;
    num_blocks_per_layer = std::max<size_t>(1, num_blocks_per_layer);
    double gap = std::sqrt(num_tiles_per_layer / static_cast<double>(num_blocks_per_layer));

    // Assuming this gap, get how many columns/rows of blocks there will be.
    size_t cols = std::ceil(device_grid_width_ / gap);
    size_t rows = std::ceil(device_grid_height_ / gap);

    // Spread the blocks at these grid coordinates.
    size_t current_row_idx = 0;
    for (size_t d = 0; d < device_grid_num_layers_; d++) {
        for (size_t r = 0; r <= rows; r++) {
            for (size_t c = 0; c <= cols; c++) {
                if (current_row_idx >= num_moveable_blocks_)
                    break;
                APRowId row_id = APRowId(current_row_idx);
                APBlockId blk_id = row_id_to_blk_id_[row_id];
                p_placement.block_x_locs[blk_id] = c * gap;
                p_placement.block_y_locs[blk_id] = r * gap;
                p_placement.block_layer_nums[blk_id] = d;
                current_row_idx++;
            }
        }
    }

    // Any blocks which are disconnected can be put anywhere. Just put them at
    // the center of the device for now.
    for (APBlockId blk_id : disconnected_blocks_) {
        p_placement.block_x_locs[blk_id] = device_grid_width_ / 2.0;
        p_placement.block_y_locs[blk_id] = device_grid_height_ / 2.0;
        if (has_multiple_layers()) {
            p_placement.block_layer_nums[blk_id] = (device_grid_num_layers_ - 1) / 2.0;
        }
    }
}

void B2BSolver::b2b_solve_loop(unsigned iteration, PartialPlacement& p_placement) {
    // Set up the guesses for x and y to help CG converge faster
    // A good guess for B2B is the last solved solution.
    Eigen::VectorXd x_guess(num_moveable_blocks_);
    Eigen::VectorXd y_guess(num_moveable_blocks_);
    Eigen::VectorXd z_guess(num_moveable_blocks_);
    for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
        APRowId row_id = APRowId(row_id_idx);
        APBlockId blk_id = row_id_to_blk_id_[row_id];
        x_guess(row_id_idx) = p_placement.block_x_locs[blk_id];
        y_guess(row_id_idx) = p_placement.block_y_locs[blk_id];
        if (has_multiple_layers()) {
            z_guess(row_id_idx) = p_placement.block_layer_nums[blk_id];
        }
    }

    // Create a timer to keep track of how long each part of the solver take.
    vtr::Timer runtime_timer;

    // To solve B2B, we need to do the following:
    //      1) Set up the connectivity matrix and constant vectors based on the
    //         bounds of the current solution (stored in p_placement).
    //      2) Solve the system of equations using CG and store the result into
    //         p_placement.
    //      3) Repeat. Note: We need to repeat step 1 and 2 iteratively since
    //         the bounds are likely to have changed after step 2.
    // We stop when it looks like the placement is converging (the change in
    // HPWL is sufficiently small for a few iterations).
    // Seeding the convergence check with the HPWL of the incoming placement.
    double prev_hpwl = p_placement.get_hpwl(netlist_);
    double curr_hpwl = prev_hpwl;
    unsigned num_convergence = 0;
    for (unsigned counter = 0; counter < max_num_bound_updates_; counter++) {
        // prev_hpwl is the HPWL of the placement currently in p_placement.
        VTR_LOGV(log_verbosity_ >= 10, "\tPlacement HPWL in b2b loop: %f\n", prev_hpwl);

        // Set up the linear system, including anchor points.
        float build_linear_system_start_time = runtime_timer.elapsed_sec();
        init_linear_system(p_placement, iteration);
        total_time_spent_building_linear_system_ += runtime_timer.elapsed_sec() - build_linear_system_start_time;
        VTR_ASSERT_SAFE_MSG(!b_x.hasNaN(), "b_x has NaN!");
        VTR_ASSERT_SAFE_MSG(!b_y.hasNaN(), "b_y has NaN!");
        VTR_ASSERT_SAFE_MSG((b_x.array() >= 0).all(), "b_x has NaN!");
        VTR_ASSERT_SAFE_MSG((b_y.array() >= 0).all(), "b_y has NaN!");

        // Solve the linear system of each dimension.
        float solve_linear_system_start_time = runtime_timer.elapsed_sec();
        Eigen::VectorXd x;
        Eigen::VectorXd y;
        Eigen::VectorXd z;
        solve_linear_systems(x_guess, y_guess, z_guess, x, y, z);
        total_time_spent_solving_linear_system_ += runtime_timer.elapsed_sec() - solve_linear_system_start_time;

        // Save the result into the partial placement object.
        store_solution_into_placement(x, p_placement.block_x_locs, device_grid_width_);
        store_solution_into_placement(y, p_placement.block_y_locs, device_grid_height_);
        if (has_multiple_layers()) {
            store_solution_into_placement(z, p_placement.block_layer_nums, device_grid_num_layers_);
        }

        // If the current HPWL is larger than the previous HPWL (i.e. the HPWL
        // got worst since last B2B iter) or the gap between the two solutions
        // is small. Increment a counter.
        // TODO: Since, in theory, the HPWL could get worst due to numerical
        //       reasons, should we save the best result? May not be worth it...
        curr_hpwl = p_placement.get_hpwl(netlist_);
        double target_gap = b2b_convergence_gap_fac_ * curr_hpwl;
        if (curr_hpwl > prev_hpwl || std::abs(curr_hpwl - prev_hpwl) < target_gap)
            num_convergence++;

        // If the HPWL got close enough times, stop. This is to allow the HPWL
        // to "bounce", which can happen as it converges.
        // This trades-off quality for run time.
        if (num_convergence >= target_num_b2b_convergences_)
            break;
        prev_hpwl = curr_hpwl;

        // Update the guesses with the most recent answer
        x_guess = x;
        y_guess = y;
        if (has_multiple_layers()) {
            z_guess = z;
        }
    }

    // Disconnected blocks are not optimized by the solver.
    if (iteration == 0) {
        // In the first iteration of GP, just place the disconnected blocks at the
        // center of the device. The legalizer will find a good place to put
        // them.
        for (APBlockId blk_id : disconnected_blocks_) {
            p_placement.block_x_locs[blk_id] = device_grid_width_ / 2.0;
            p_placement.block_y_locs[blk_id] = device_grid_height_ / 2.0;
            if (has_multiple_layers()) {
                p_placement.block_layer_nums[blk_id] = (device_grid_num_layers_ - 1) / 2.0;
            }
        }
    } else {
        // If a legalized solution is available (after the first iteration of GP), then
        // set the disconnected blocks to their legalized position.
        for (APBlockId blk_id : disconnected_blocks_) {
            p_placement.block_x_locs[blk_id] = block_x_locs_legalized[blk_id];
            p_placement.block_y_locs[blk_id] = block_y_locs_legalized[blk_id];
            if (has_multiple_layers()) {
                p_placement.block_layer_nums[blk_id] = block_z_locs_legalized[blk_id];
            }
        }
    }
}

Eigen::VectorXd B2BSolver::solve_linear_system(Eigen::SparseMatrix<double>& A,
                                               Eigen::VectorXd& b,
                                               Eigen::VectorXd& guess,
                                               unsigned& num_cg_iters) {
    // Set up the system of equation solver.
    Eigen::ConjugateGradient<Eigen::SparseMatrix<double>, Eigen::Lower | Eigen::Upper> cg;
    cg.compute(A);
    VTR_ASSERT_SAFE_MSG(cg.info() == Eigen::Success, "Conjugate Gradient failed at compute!");

    // Solve.
    cg.setMaxIterations(max_cg_iterations_);
    cg.setTolerance(cg_convergence_tolerance_);
    Eigen::VectorXd solution = cg.solveWithGuess(b, guess);

    num_cg_iters = cg.iterations();

    return solution;
}

void B2BSolver::solve_linear_systems(Eigen::VectorXd& x_guess,
                                     Eigen::VectorXd& y_guess,
                                     Eigen::VectorXd& z_guess,
                                     Eigen::VectorXd& x,
                                     Eigen::VectorXd& y,
                                     Eigen::VectorXd& z) {
    unsigned x_cg_iters = 0;
    unsigned y_cg_iters = 0;
    unsigned z_cg_iters = 0;

    if (!solve_systems_concurrently_) {
        // Solve the systems one after the other, each using every thread.
        x = solve_linear_system(A_sparse_x, b_x, x_guess, x_cg_iters);
        y = solve_linear_system(A_sparse_y, b_y, y_guess, y_cg_iters);
        if (has_multiple_layers()) {
            z = solve_linear_system(A_sparse_z, b_z, z_guess, z_cg_iters);
        }
    } else {
        // Solve the systems at the same time. The y and z systems are solved
        // on the thread pool, each on its own thread.
        VTR_ASSERT(thread_pool_.has_value());
        thread_pool_->schedule_work([&]() {
            y = solve_linear_system(A_sparse_y, b_y, y_guess, y_cg_iters);
        });
        if (has_multiple_layers()) {
            thread_pool_->schedule_work([&]() {
                z = solve_linear_system(A_sparse_z, b_z, z_guess, z_cg_iters);
            });
        }
        // The x system is solved on the calling thread.
        x = solve_linear_system(A_sparse_x, b_x, x_guess, x_cg_iters);

        thread_pool_->wait_for_all();
    }

    total_num_cg_iters_ += x_cg_iters + y_cg_iters + z_cg_iters;
    VTR_LOGV(log_verbosity_ >= 20, "\t\tNum CG iter: x=%u y=%u z=%u\n", x_cg_iters, y_cg_iters, z_cg_iters);
}

namespace {
/**
 * @brief Struct used to hold the bounding blocks of an AP net.
 */
struct APNetBounds {
    /// @brief The leftmost block in the net.
    APBlockId min_x_blk;
    /// @brief The rightmost block in the net.
    APBlockId max_x_blk;
    /// @brief The bottom-most block in the net.
    APBlockId min_y_blk;
    /// @brief The top-most block in the net.
    APBlockId max_y_blk;
    /// @brief The lower-most block in the net (lowest-layer).
    APBlockId min_z_blk;
    /// @brief The upper-most block in the net (upper-most-layer).
    APBlockId max_z_blk;
};

} // namespace

/**
 * @brief Helper method to get the unique bounding blocks of a given net.
 *
 * In the B2B model, we do not want the same block to be the bounds in a given
 * dimension. Therefore, if all blocks share the same x location for example,
 * different bounds will be chosen for the x dimension.
 */
static inline APNetBounds get_unique_net_bounds(APNetId net_id,
                                                const PartialPlacement& p_placement,
                                                const APNetlist& netlist) {
    VTR_ASSERT_SAFE_MSG(netlist.net_pins(net_id).size() != 0,
                        "Cannot get the bounds of an empty net");
    VTR_ASSERT_SAFE_MSG(netlist.net_pins(net_id).size() >= 2,
                        "Expect nets to have at least 2 pins");

    APNetBounds bounds;
    double max_x_pos = std::numeric_limits<double>::lowest();
    double min_x_pos = std::numeric_limits<double>::max();
    double max_y_pos = std::numeric_limits<double>::lowest();
    double min_y_pos = std::numeric_limits<double>::max();
    double max_z_pos = std::numeric_limits<double>::lowest();
    double min_z_pos = std::numeric_limits<double>::max();

    for (APPinId pin_id : netlist.net_pins(net_id)) {
        // Update the bounds based on the position of the block that has this pin.
        APBlockId blk_id = netlist.pin_block(pin_id);
        double x_pos = p_placement.block_x_locs[blk_id];
        double y_pos = p_placement.block_y_locs[blk_id];
        double z_pos = p_placement.block_layer_nums[blk_id];
        if (x_pos < min_x_pos) {
            min_x_pos = x_pos;
            bounds.min_x_blk = blk_id;
        }
        if (y_pos < min_y_pos) {
            min_y_pos = y_pos;
            bounds.min_y_blk = blk_id;
        }
        if (z_pos < min_z_pos) {
            min_z_pos = z_pos;
            bounds.min_z_blk = blk_id;
        }
        if (x_pos > max_x_pos) {
            max_x_pos = x_pos;
            bounds.max_x_blk = blk_id;
        }
        if (y_pos > max_y_pos) {
            max_y_pos = y_pos;
            bounds.max_y_blk = blk_id;
        }
        if (z_pos > max_z_pos) {
            max_z_pos = z_pos;
            bounds.max_z_blk = blk_id;
        }

        // In the case of a tie, we do not want to have the same blocks as bounds.
        // If there is a tie for the max position, and the current min bound is
        // not this block, take the incoming block.
        if (x_pos == max_x_pos && bounds.min_x_blk != blk_id) {
            max_x_pos = x_pos;
            bounds.max_x_blk = blk_id;
        }
        if (y_pos == max_y_pos && bounds.min_y_blk != blk_id) {
            max_y_pos = y_pos;
            bounds.max_y_blk = blk_id;
        }
        if (z_pos == max_z_pos && bounds.min_z_blk != blk_id) {
            max_z_pos = z_pos;
            bounds.max_z_blk = blk_id;
        }
    }

    // Ensure the same block is set as the bounds.
    // If there is not a bug in the above code, then this could imply that a
    // net only connects to a single APBlock, which does not make sense in this
    // context.
    VTR_ASSERT_SAFE(bounds.min_x_blk != bounds.max_x_blk);
    VTR_ASSERT_SAFE(bounds.min_y_blk != bounds.max_y_blk);
    VTR_ASSERT_SAFE(bounds.min_z_blk != bounds.max_z_blk);

    return bounds;
}

void B2BSolver::add_connection_to_system(APBlockId first_blk_id,
                                         APBlockId second_blk_id,
                                         size_t num_pins,
                                         double net_w,
                                         const vtr::vector<APBlockId, double>& blk_locs,
                                         std::vector<Eigen::Triplet<double>>& triplet_list,
                                         std::vector<double>& matrix_diagonal,
                                         Eigen::VectorXd& b) {
    // To make the code below simpler, we assume that the first block is always
    // moveable.
    if (netlist_.block_mobility(first_blk_id) != APBlockMobility::MOVEABLE) {
        if (netlist_.block_mobility(second_blk_id) != APBlockMobility::MOVEABLE) {
            // If both blocks are fixed, do not connect them.
            return;
        }
        // If the first block is fixed and the second block is moveable, swap them.
        std::swap(first_blk_id, second_blk_id);
    }

    // Compute the weight of the connection.
    //  From the Kraftwerk2 paper:
    //          w = (2 / (P - 1)) * (1 / distance)
    //
    // epsilon is needed to prevent numerical instability. If two nodes are on top of each other.
    // The denominator of weight is zero, which causes infinity term in the matrix. Another way of
    // interpreting epsilon is the minimum distance two nodes are considered to be in placement.
    double dist = std::max(std::abs(blk_locs[first_blk_id] - blk_locs[second_blk_id]), distance_epsilon_);
    double w = net_w * (2.0 / static_cast<double>(num_pins - 1)) * (1.0 / dist);

    // Update the connectivity matrix and the constant vector.
    // This is similar to how connections are added for the quadratic formulation.
    // Diagonal contributions are accumulated in a dense vector instead of being
    // emitted as triplets. This roughly halves the number of triplets that
    // setFromTriplets must sort and merge when the matrix is assembled.
    size_t first_row_id = (size_t)blk_id_to_row_id_[first_blk_id];
    if (netlist_.block_mobility(second_blk_id) == APBlockMobility::MOVEABLE) {
        size_t second_row_id = (size_t)blk_id_to_row_id_[second_blk_id];
        matrix_diagonal[first_row_id] += w;
        matrix_diagonal[second_row_id] += w;
        triplet_list.emplace_back(first_row_id, second_row_id, -w);
        triplet_list.emplace_back(second_row_id, first_row_id, -w);
    } else {
        matrix_diagonal[first_row_id] += w;
        b(first_row_id) += w * blk_locs[second_blk_id];
    }
}

double B2BSolver::get_central_difference(const t_physical_tile_loc& driver_block_loc,
                                         const t_physical_tile_loc& sink_block_loc,
                                         double current_edge_delay,
                                         B2BSolver::CentralDifferenceDim dim) {
    // Get the location of a block one step away from the driver (in the direction
    // of the sink) and one step towards the driver (from the direction of the
    // sink) in the selected dimension. We also collect some information about
    // the selected dim.
    int signed_delta_dist = 0;
    int forward_step = 0;
    t_physical_tile_loc forward_block_loc(sink_block_loc.x,
                                          sink_block_loc.y,
                                          sink_block_loc.layer_num);
    t_physical_tile_loc backward_block_loc(sink_block_loc.x,
                                           sink_block_loc.y,
                                           sink_block_loc.layer_num);
    int forward_pos = -1;
    int backward_pos = -1;
    int max_val = -1;
    switch (dim) {
        case B2BSolver::CentralDifferenceDim::X:
            signed_delta_dist = sink_block_loc.x - driver_block_loc.x;
            forward_step = signed_delta_dist >= 0 ? 1 : -1;
            forward_block_loc.x += forward_step;
            backward_block_loc.x -= forward_step;
            forward_pos = forward_block_loc.x;
            backward_pos = backward_block_loc.x;
            max_val = device_grid_width_;
            break;
        case B2BSolver::CentralDifferenceDim::Y:
            signed_delta_dist = sink_block_loc.y - driver_block_loc.y;
            forward_step = signed_delta_dist >= 0 ? 1 : -1;
            forward_block_loc.y += forward_step;
            backward_block_loc.y -= forward_step;
            forward_pos = forward_block_loc.y;
            backward_pos = backward_block_loc.y;
            max_val = device_grid_height_;
            break;
        case B2BSolver::CentralDifferenceDim::Layer:
            signed_delta_dist = sink_block_loc.layer_num - driver_block_loc.layer_num;
            forward_step = signed_delta_dist >= 0 ? 1 : -1;
            forward_block_loc.layer_num += forward_step;
            backward_block_loc.layer_num -= forward_step;
            forward_pos = forward_block_loc.layer_num;
            backward_pos = backward_block_loc.layer_num;
            max_val = device_grid_num_layers_;
            break;
        default:
            VPR_FATAL_ERROR(VPR_ERROR_AP, "Unknown central difference dim.");
    }

    // Next, we compute the forward delay, if the forward block is on the device.
    float forward_edge_delay = -1.0f;
    bool forward_edge_delay_valid = false;
    if (forward_pos >= 0 && forward_pos < max_val) {
        forward_edge_delay = place_delay_model_->delay(driver_block_loc,
                                                       0 /*from_pin*/,
                                                       forward_block_loc,
                                                       0 /*to_pin*/);
        // NOTE: The lookahead uses ROUTER_LOOKAHEAD_NO_PATH_SENTINEL as a
        //       placeholder when no routing path was found for a given pair.
        //       Arithmetic on this value is meaningless, so we exclude it.
        if (forward_edge_delay < ROUTER_LOOKAHEAD_NO_PATH_SENTINEL)
            forward_edge_delay_valid = true;
    }
    // Similarly for the backward delay.
    float backward_edge_delay = -1.0f;
    bool backward_edge_delay_valid = false;
    if (backward_pos >= 0 && backward_pos < max_val) {
        backward_edge_delay = place_delay_model_->delay(driver_block_loc,
                                                        0 /*from_pin*/,
                                                        backward_block_loc,
                                                        0 /*to_pin*/);
        // NOTE: Same sentinel check as above.
        if (backward_edge_delay < ROUTER_LOOKAHEAD_NO_PATH_SENTINEL)
            backward_edge_delay_valid = true;
    }

    // Use Finite Differences to compute the instantanious derivative of delay
    // with respect to tile position at this current distance from the driver
    // block to the sink block.
    //
    // Finite Differences are used to compute the derivative of a discrete
    // function at a given point.
    //
    // To compute the derivative of a discrete function at a point, we get the
    // difference in delay one tile ahead of the current point (the forward
    // difference) and one tile behind the current point (the backward difference).
    // We can then approximate the derivative by averaging the forward and backward
    // differences to get what is called the central difference.
    // NOTE: These are computed unconditionally, but the validity guards below
    //       ensure each difference is only returned when its delay was valid.
    float forward_difference = forward_edge_delay - current_edge_delay;
    float backward_difference = current_edge_delay - backward_edge_delay;
    float central_difference = (forward_difference + backward_difference) / 2.0f;

    // If both the forward and backwards blocks are off the device, set the
    // central difference to 0. This should only occur in the case when the
    // device is only size 1 in the given dimension.
    if (!forward_edge_delay_valid && !backward_edge_delay_valid)
        return 0.0;

    // If one of the backward or forward delays are invalid, return the other's
    // difference.
    if (!backward_edge_delay_valid)
        return forward_difference;
    if (!forward_edge_delay_valid)
        return backward_difference;

    // For approximating the derivative of our PlaceDelayModel, there is a special
    // case when the distance between the driver and sink are 0 in the chosen
    // dimension. Since our delay models are symmetric, the forward and backward
    // differences will be equal in magnitude and opposite in sign, making the
    // central difference 0. This is not good since it would cause the objective
    // to ignore the delay of blocks within the same cluster (making them more
    // incentivized to not be in the same cluster together). To prevent this, we
    // use the forward difference instead. It must be the forward difference since
    // the backward difference will likely be negative. This basically sets the
    // derivative to be the penalty for putting the driver and sink in different
    // tiles.
    if (signed_delta_dist == 0) {
        return forward_difference;
    }

    // In the usual case, return the central difference.
    return central_difference;
}

// Use Finite Differences to compute derivative.
std::tuple<double, double, double> B2BSolver::get_delay_derivative(APBlockId driver_blk,
                                                                   APBlockId sink_blk) {
    // Get the physical tile location of the legalized blocks. The PlaceDelayModel
    // may use this position to determine the physical tile the wire is coming from.
    // When the placement is being solved, the driver may be moved to a physical tile
    // which cannot implement any wires and the delays become infinite. By using the
    // legalized position of the driver block, we ensure that the delays always exist
    // (assuming the partial legalizer only places blocks in locations that a block
    // can be implemented, which it currently does).
    t_physical_tile_loc driver_block_loc(block_x_locs_legalized[driver_blk],
                                         block_y_locs_legalized[driver_blk],
                                         has_multiple_layers() ? block_z_locs_legalized[driver_blk] : 0);
    t_physical_tile_loc sink_block_loc(block_x_locs_legalized[sink_blk],
                                       block_y_locs_legalized[sink_blk],
                                       has_multiple_layers() ? block_z_locs_legalized[sink_blk] : 0);

    // Get the delay of a wire going from the given driver block location to the
    // given sink block location.
    float current_edge_delay = place_delay_model_->delay(driver_block_loc,
                                                         0 /*from_pin*/,
                                                         sink_block_loc,
                                                         0 /*to_pin*/);

    // Set the resulting derivative to be equal to the central difference.
    float d_delay_x = get_central_difference(driver_block_loc, sink_block_loc, current_edge_delay, CentralDifferenceDim::X);
    float d_delay_y = get_central_difference(driver_block_loc, sink_block_loc, current_edge_delay, CentralDifferenceDim::Y);
    float d_delay_z = 0.0;
    if (has_multiple_layers()) {
        d_delay_z = get_central_difference(driver_block_loc, sink_block_loc, current_edge_delay, CentralDifferenceDim::Layer);
    }

    return std::make_tuple(d_delay_x, d_delay_y, d_delay_z);
}

std::tuple<double, double, double> B2BSolver::get_delay_normalization_facs(APBlockId driver_blk) {
    // We want to find normalization factors for the delays along connections.
    // A simple normalization factor to use is 1 over the delay of leaving a
    // tile. This should be able to remove the units without changing the value
    // too much.

    // Similar to calculating the derivative, we want to use the legalized position
    // of the driver block to try and estimate the delay from that block type.
    t_physical_tile_loc driver_block_loc(block_x_locs_legalized[driver_blk],
                                         block_y_locs_legalized[driver_blk],
                                         has_multiple_layers() ? block_z_locs_legalized[driver_blk] : 0);

    // Get the delay of exiting the block in each dimension. We pick the nearest
    // neighbor that stays on the device, or 0 if the dimension is one tile wide.
    auto pick_step = [](int coord, int max_val) -> int {
        if (coord < max_val - 1)
            return 1;
        if (coord > 0)
            return -1;
        return 0;
    };

    int dx = pick_step(driver_block_loc.x, device_grid_width_);
    int dy = pick_step(driver_block_loc.y, device_grid_height_);

    // TODO: For each dimension, we should investigate what happens when
    //       the sentinel is hit and potentially choose either 0 or infinity.
    //       Using infinity would cause this timing arc to be ignored; using 0
    //       would cause it to be very heavily weighted.
    double norm_fac_inv_x = place_delay_model_->delay(driver_block_loc,
                                                      0 /*from_pin*/,
                                                      {driver_block_loc.x + dx, driver_block_loc.y, driver_block_loc.layer_num},
                                                      0 /*to_pin*/);
    if (norm_fac_inv_x >= ROUTER_LOOKAHEAD_NO_PATH_SENTINEL)
        norm_fac_inv_x = 1.0;

    double norm_fac_inv_y = place_delay_model_->delay(driver_block_loc,
                                                      0 /*from_pin*/,
                                                      {driver_block_loc.x, driver_block_loc.y + dy, driver_block_loc.layer_num},
                                                      0 /*to_pin*/);
    if (norm_fac_inv_y >= ROUTER_LOOKAHEAD_NO_PATH_SENTINEL)
        norm_fac_inv_y = 1.0;

    double norm_fac_inv_z = 1.0;
    if (has_multiple_layers()) {
        int dlayer = pick_step(driver_block_loc.layer_num, device_grid_num_layers_);
        norm_fac_inv_z = place_delay_model_->delay(driver_block_loc,
                                                   0 /*from_pin*/,
                                                   {driver_block_loc.x, driver_block_loc.y, driver_block_loc.layer_num + dlayer},
                                                   0 /*to_pin*/);
        if (norm_fac_inv_z >= ROUTER_LOOKAHEAD_NO_PATH_SENTINEL)
            norm_fac_inv_z = 1.0;
    }

    // Normalization factors are expected to be non-negative.
    norm_fac_inv_x = std::max(norm_fac_inv_x, 0.0);
    norm_fac_inv_y = std::max(norm_fac_inv_y, 0.0);
    norm_fac_inv_z = std::max(norm_fac_inv_z, 0.0);

    // The normalization factors will become infinite if we divide by 0 delay.
    // If the normalization factor is near 0, just set it to 1e-9 (or on the order
    // of a nanosecond). This should not be hit, but this is just a safety to
    // prevent infinities from entering the objective by mistake.
    if (vtr::isclose(norm_fac_inv_x, 0.0))
        norm_fac_inv_x = 1e-9;
    if (vtr::isclose(norm_fac_inv_y, 0.0))
        norm_fac_inv_y = 1e-9;
    if (vtr::isclose(norm_fac_inv_z, 0.0))
        norm_fac_inv_z = 1e-9;

    // Return the normalization factors.
    return std::make_tuple(1.0 / norm_fac_inv_x, 1.0 / norm_fac_inv_y, 1.0 / norm_fac_inv_z);
}

void B2BSolver::compute_timing_conn_weights() {
    timing_conn_weights_.resize(netlist_.pins().size());

    auto compute_net_range = [&](size_t begin_idx, size_t end_idx) {
        for (size_t net_idx = begin_idx; net_idx < end_idx; net_idx++) {
            APNetId net_id(net_idx);
            if (netlist_.net_is_ignored(net_id))
                continue;

            APPinId driver_pin = netlist_.net_driver(net_id);
            APBlockId driver_blk = netlist_.pin_block(driver_pin);

            // The normalization factors depend only on the driver block, so they
            // are computed once for the whole net rather than once per sink.
            auto [delay_x_norm, delay_y_norm, delay_z_norm] = get_delay_normalization_facs(driver_blk);

            for (APPinId sink_pin : netlist_.net_sinks(net_id)) {
                APBlockId sink_blk = netlist_.pin_block(sink_pin);

                // Get the instantaneous derivative of delay at the given distance
                // from driver to sink. This will provide a value which is higher
                // if the tradeoff between delay and wirelength is better, and
                // lower when the tradeoff between delay and wirelength is worse.
                auto [d_delay_x, d_delay_y, d_delay_z] = get_delay_derivative(driver_blk,
                                                                              sink_blk);

                // Since the delay between two blocks may not monotonically increase
                // (it may go down with distance due to different length wires), it
                // is possible for the derivative of delay to be negative. The weight
                // terms in this formulation should not be negative to prevent infinite
                // answers. To prevent this, clamp the derivative to 0.
                // TODO: If this is negative, it means that the sink should try to move
                //       away from the driver. Perhaps add an anchor point to pull the
                //       sink away.
                d_delay_x = std::max(d_delay_x, 0.0);
                d_delay_y = std::max(d_delay_y, 0.0);
                d_delay_z = std::max(d_delay_z, 0.0);

                // Get the criticality of this timing edge from driver to sink.
                double crit = pre_cluster_timing_manager_.get_timing_info().setup_pin_criticality(netlist_.pin_atom_pin(sink_pin));

                // Set the weight of the connection from driver to sink equal to:
                //      weight_tradeoff_terms * (1 + crit) * d_delay * delay_norm
                // The intuition is that we want the solver to shrink the distance
                // from drivers to sinks (which would improve timing) for edges
                // with the best tradeoff between delay and wire, with a focus
                // on the more critical edges.
                // The ap_timing_tradeoff serves to trade-off between the wirelength
                // and timing net weights. The net weights are the general net weights
                // based on prior knowledge about the nets.
                double timing_net_w = ap_timing_tradeoff_ * net_weights_[net_id] * timing_slope_fac_ * (1.0 + crit);

                // The units for delay are in seconds; however the units for
                // the wirelength term are in tiles. To ensure the units match,
                // the normalization factors above remove the time units.
                timing_conn_weights_[sink_pin] = std::make_tuple(timing_net_w * d_delay_x * delay_x_norm,
                                                                 timing_net_w * d_delay_y * delay_y_norm,
                                                                 timing_net_w * d_delay_z * delay_z_norm);
            }
        }
    };

    const size_t num_nets = netlist_.nets().size();
#ifdef VPR_USE_TBB
    constexpr size_t PARALLEL_NET_THRESHOLD = 1024;
    if (num_threads_ > 1 && num_nets >= PARALLEL_NET_THRESHOLD) {
        tbb::parallel_for(tbb::blocked_range<size_t>(0, num_nets, 256),
                          [&](const tbb::blocked_range<size_t>& r) {
                              compute_net_range(r.begin(), r.end());
                          });
        return;
    }
#endif
    compute_net_range(0, num_nets);
}

#ifdef VPR_USE_TBB
void B2BSolver::init_linear_system_parallel(PartialPlacement& p_placement,
                                            unsigned iteration,
                                            std::vector<double>& matrix_diagonal_x,
                                            std::vector<double>& matrix_diagonal_y,
                                            std::vector<double>& matrix_diagonal_z) {
    const size_t num_nets = netlist_.nets().size();
    const bool use_timing = pre_cluster_timing_manager_.is_valid() && iteration != 0;
    const bool multi_layer = has_multiple_layers();

    const size_t num_chunks = std::min<size_t>(static_cast<size_t>(num_threads_) * 4,
                                               (num_nets + 255) / 256);
    if (chunk_build_buffers_.size() < num_chunks) {
        chunk_build_buffers_.resize(num_chunks);
    }

    auto emit_connection = [&](APBlockId first_blk_id,
                               APBlockId second_blk_id,
                               size_t num_pins,
                               double net_w,
                               const vtr::vector<APBlockId, double>& blk_locs,
                               std::vector<Eigen::Triplet<double>>& triplets,
                               std::vector<ChunkRowValue>& diag,
                               std::vector<ChunkRowValue>& rhs) {
        if (netlist_.block_mobility(first_blk_id) != APBlockMobility::MOVEABLE) {
            if (netlist_.block_mobility(second_blk_id) != APBlockMobility::MOVEABLE) {
                return;
            }
            std::swap(first_blk_id, second_blk_id);
        }
        double dist = std::max(std::abs(blk_locs[first_blk_id] - blk_locs[second_blk_id]), distance_epsilon_);
        double w = net_w * (2.0 / static_cast<double>(num_pins - 1)) * (1.0 / dist);

        size_t first_row_id = (size_t)blk_id_to_row_id_[first_blk_id];
        if (netlist_.block_mobility(second_blk_id) == APBlockMobility::MOVEABLE) {
            size_t second_row_id = (size_t)blk_id_to_row_id_[second_blk_id];
            diag.push_back({first_row_id, w});
            diag.push_back({second_row_id, w});
            triplets.emplace_back(first_row_id, second_row_id, -w);
            triplets.emplace_back(second_row_id, first_row_id, -w);
        } else {
            diag.push_back({first_row_id, w});
            rhs.push_back({first_row_id, w * blk_locs[second_blk_id]});
        }
    };

    tbb::parallel_for(size_t(0), num_chunks, [&](size_t chunk_idx) {
        size_t begin_idx = (num_nets * chunk_idx) / num_chunks;
        size_t end_idx = (num_nets * (chunk_idx + 1)) / num_chunks;
        ChunkBuildBuffers& buf = chunk_build_buffers_[chunk_idx];
        buf.triplets_x.clear();
        buf.triplets_y.clear();
        buf.diag_x.clear();
        buf.diag_y.clear();
        buf.rhs_x.clear();
        buf.rhs_y.clear();
        if (multi_layer) {
            buf.triplets_z.clear();
            buf.diag_z.clear();
            buf.rhs_z.clear();
        }

        for (size_t net_idx = begin_idx; net_idx < end_idx; net_idx++) {
            APNetId net_id(net_idx);
            if (netlist_.net_is_ignored(net_id))
                continue;
            size_t num_pins = netlist_.net_pins(net_id).size();
            VTR_ASSERT_SAFE_MSG(num_pins > 1, "net must have at least 2 pins");

            double wl_net_w = (1.0f - ap_timing_tradeoff_) * net_weights_[net_id];
            APNetBounds net_bounds = get_unique_net_bounds(net_id, p_placement, netlist_);

            for (APPinId pin_id : netlist_.net_pins(net_id)) {
                APBlockId blk_id = netlist_.pin_block(pin_id);
                if (blk_id != net_bounds.max_x_blk && blk_id != net_bounds.min_x_blk) {
                    emit_connection(blk_id, net_bounds.max_x_blk, num_pins, wl_net_w, p_placement.block_x_locs, buf.triplets_x, buf.diag_x, buf.rhs_x);
                    emit_connection(blk_id, net_bounds.min_x_blk, num_pins, wl_net_w, p_placement.block_x_locs, buf.triplets_x, buf.diag_x, buf.rhs_x);
                }
                if (blk_id != net_bounds.max_y_blk && blk_id != net_bounds.min_y_blk) {
                    emit_connection(blk_id, net_bounds.max_y_blk, num_pins, wl_net_w, p_placement.block_y_locs, buf.triplets_y, buf.diag_y, buf.rhs_y);
                    emit_connection(blk_id, net_bounds.min_y_blk, num_pins, wl_net_w, p_placement.block_y_locs, buf.triplets_y, buf.diag_y, buf.rhs_y);
                }
                if (multi_layer && blk_id != net_bounds.max_z_blk && blk_id != net_bounds.min_z_blk) {
                    emit_connection(blk_id, net_bounds.max_z_blk, num_pins, wl_net_w, p_placement.block_layer_nums, buf.triplets_z, buf.diag_z, buf.rhs_z);
                    emit_connection(blk_id, net_bounds.min_z_blk, num_pins, wl_net_w, p_placement.block_layer_nums, buf.triplets_z, buf.diag_z, buf.rhs_z);
                }
            }

            emit_connection(net_bounds.max_x_blk, net_bounds.min_x_blk, num_pins, wl_net_w, p_placement.block_x_locs, buf.triplets_x, buf.diag_x, buf.rhs_x);
            emit_connection(net_bounds.max_y_blk, net_bounds.min_y_blk, num_pins, wl_net_w, p_placement.block_y_locs, buf.triplets_y, buf.diag_y, buf.rhs_y);
            if (multi_layer) {
                emit_connection(net_bounds.max_z_blk, net_bounds.min_z_blk, num_pins, wl_net_w, p_placement.block_layer_nums, buf.triplets_z, buf.diag_z, buf.rhs_z);
            }

            if (use_timing) {
                APPinId driver_pin = netlist_.net_driver(net_id);
                APBlockId driver_blk = netlist_.pin_block(driver_pin);
                for (APPinId sink_pin : netlist_.net_sinks(net_id)) {
                    APBlockId sink_blk = netlist_.pin_block(sink_pin);
                    const auto& [timing_conn_w_x, timing_conn_w_y, timing_conn_w_z] = timing_conn_weights_[sink_pin];

                    emit_connection(driver_blk, sink_blk, 2 /*num_pins*/, timing_conn_w_x,
                                    p_placement.block_x_locs, buf.triplets_x, buf.diag_x, buf.rhs_x);
                    emit_connection(driver_blk, sink_blk, 2 /*num_pins*/, timing_conn_w_y,
                                    p_placement.block_y_locs, buf.triplets_y, buf.diag_y, buf.rhs_y);
                    if (multi_layer) {
                        emit_connection(driver_blk, sink_blk, 2 /*num_pins*/, timing_conn_w_z,
                                        p_placement.block_layer_nums, buf.triplets_z, buf.diag_z, buf.rhs_z);
                    }
                }
            }
        }
    });

    // Deterministically merge chunk outputs in exact net order and assemble
    // each dimension's sparse matrix concurrently.
    double pseudo_w = (iteration != 0)
                          ? (anchor_weight_mult_ * std::exp((double)iteration / anchor_weight_exp_fac_) * 2.0)
                          : 0.0;

    auto finalize_dim = [&](auto get_triplets,
                            auto get_diag,
                            auto get_rhs,
                            std::vector<Eigen::Triplet<double>>& triplet_list,
                            std::vector<double>& matrix_diagonal,
                            Eigen::VectorXd& b,
                            const vtr::vector<APBlockId, double>& legalized_locs,
                            Eigen::SparseMatrix<double>& A_sparse) {
        size_t total_triplets = num_moveable_blocks_;
        for (size_t c = 0; c < num_chunks; c++) {
            total_triplets += get_triplets(chunk_build_buffers_[c]).size();
        }
        if (triplet_list.capacity() < total_triplets) {
            triplet_list.reserve(total_triplets);
        }
        for (size_t c = 0; c < num_chunks; c++) {
            const auto& t = get_triplets(chunk_build_buffers_[c]);
            triplet_list.insert(triplet_list.end(), t.begin(), t.end());
            for (const ChunkRowValue& e : get_diag(chunk_build_buffers_[c])) {
                matrix_diagonal[e.row] += e.val;
            }
            for (const ChunkRowValue& e : get_rhs(chunk_build_buffers_[c])) {
                b(e.row) += e.val;
            }
        }
        if (iteration != 0) {
            for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
                APBlockId blk_id = row_id_to_blk_id_[APRowId(row_id_idx)];
                matrix_diagonal[row_id_idx] += pseudo_w;
                b(row_id_idx) += pseudo_w * legalized_locs[blk_id];
            }
        }
        for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
            if (matrix_diagonal[row_id_idx] != 0.0) {
                triplet_list.emplace_back(row_id_idx, row_id_idx, matrix_diagonal[row_id_idx]);
            }
        }
        A_sparse.setFromTriplets(triplet_list.begin(), triplet_list.end());
    };

    auto finalize_x = [&]() {
        finalize_dim(
            [](const ChunkBuildBuffers& b) -> const auto& { return b.triplets_x; },
            [](const ChunkBuildBuffers& b) -> const auto& { return b.diag_x; },
            [](const ChunkBuildBuffers& b) -> const auto& { return b.rhs_x; },
            triplet_list_x_, matrix_diagonal_x, b_x, block_x_locs_legalized, A_sparse_x);
    };
    auto finalize_y = [&]() {
        finalize_dim(
            [](const ChunkBuildBuffers& b) -> const auto& { return b.triplets_y; },
            [](const ChunkBuildBuffers& b) -> const auto& { return b.diag_y; },
            [](const ChunkBuildBuffers& b) -> const auto& { return b.rhs_y; },
            triplet_list_y_, matrix_diagonal_y, b_y, block_y_locs_legalized, A_sparse_y);
    };
    if (multi_layer) {
        auto finalize_z = [&]() {
            finalize_dim(
                [](const ChunkBuildBuffers& b) -> const auto& { return b.triplets_z; },
                [](const ChunkBuildBuffers& b) -> const auto& { return b.diag_z; },
                [](const ChunkBuildBuffers& b) -> const auto& { return b.rhs_z; },
                triplet_list_z_, matrix_diagonal_z, b_z, block_z_locs_legalized, A_sparse_z);
        };
        tbb::parallel_invoke(finalize_x, finalize_y, finalize_z);
    } else {
        tbb::parallel_invoke(finalize_x, finalize_y);
    }
}
#endif

void B2BSolver::init_linear_system(PartialPlacement& p_placement, unsigned iteration) {
    // Reset the linear system
    A_sparse_x = Eigen::SparseMatrix<double>(num_moveable_blocks_, num_moveable_blocks_);
    A_sparse_y = Eigen::SparseMatrix<double>(num_moveable_blocks_, num_moveable_blocks_);
    b_x.setZero(num_moveable_blocks_);
    b_y.setZero(num_moveable_blocks_);
    if (has_multiple_layers()) {
        A_sparse_z = Eigen::SparseMatrix<double>(num_moveable_blocks_, num_moveable_blocks_);
        b_z.setZero(num_moveable_blocks_);
    }

    // The triplet lists hold the off-diagonal entries of the matrices. The
    // diagonal entries are accumulated in dense vectors and appended later.
    // NOTE: These are data members, so their memory is reused between calls
    //       (they are reserved in the constructor).
    //       They must be cleared before any triplets are added below.
    triplet_list_x_.clear();
    triplet_list_y_.clear();
    triplet_list_z_.clear();

    std::vector<double> matrix_diagonal_x(num_moveable_blocks_, 0.0);
    std::vector<double> matrix_diagonal_y(num_moveable_blocks_, 0.0);
    std::vector<double> matrix_diagonal_z;
    if (has_multiple_layers()) {
        matrix_diagonal_z.assign(num_moveable_blocks_, 0.0);
    }

#ifdef VPR_USE_TBB
    constexpr size_t PARALLEL_NET_THRESHOLD = 1024;
    if (num_threads_ > 1 && netlist_.nets().size() >= PARALLEL_NET_THRESHOLD) {
        init_linear_system_parallel(p_placement,
                                    iteration,
                                    matrix_diagonal_x,
                                    matrix_diagonal_y,
                                    matrix_diagonal_z);
        return;
    }
#endif

    const bool use_timing = pre_cluster_timing_manager_.is_valid() && iteration != 0;
    const bool multi_layer = has_multiple_layers();

    for (APNetId net_id : netlist_.nets()) {
        if (netlist_.net_is_ignored(net_id))
            continue;
        size_t num_pins = netlist_.net_pins(net_id).size();
        VTR_ASSERT_SAFE_MSG(num_pins > 1, "net must have at least 2 pins");

        // ====================================================================
        // Wirelength Connections
        // ====================================================================
        // In the objective there is are wirelength connections and timing
        // connections, trade-off between the weight of each type of connection.
        // TODO: Investigate having different wirelength factors per dimension.
        //       The intuition is that moving a block in one dimension may be
        //       cheaper than moving it in another. For example, moving a block
        //       in the z dimension should be more expensive than the x/y.
        double wl_net_w = (1.0f - ap_timing_tradeoff_) * net_weights_[net_id];

        // Find the bounding blocks
        APNetBounds net_bounds = get_unique_net_bounds(net_id, p_placement, netlist_);

        // Add an edge from every block to their bounds (ignoring the bounds
        // themselves for now).
        // FIXME: If one block has multiple pins, it may connect to the bounds
        //        multiple times. Should investigate the effect of this.
        for (APPinId pin_id : netlist_.net_pins(net_id)) {
            APBlockId blk_id = netlist_.pin_block(pin_id);
            if (blk_id != net_bounds.max_x_blk && blk_id != net_bounds.min_x_blk) {
                add_connection_to_system(blk_id, net_bounds.max_x_blk, num_pins, wl_net_w, p_placement.block_x_locs, triplet_list_x_, matrix_diagonal_x, b_x);
                add_connection_to_system(blk_id, net_bounds.min_x_blk, num_pins, wl_net_w, p_placement.block_x_locs, triplet_list_x_, matrix_diagonal_x, b_x);
            }
            if (blk_id != net_bounds.max_y_blk && blk_id != net_bounds.min_y_blk) {
                add_connection_to_system(blk_id, net_bounds.max_y_blk, num_pins, wl_net_w, p_placement.block_y_locs, triplet_list_y_, matrix_diagonal_y, b_y);
                add_connection_to_system(blk_id, net_bounds.min_y_blk, num_pins, wl_net_w, p_placement.block_y_locs, triplet_list_y_, matrix_diagonal_y, b_y);
            }
            if (multi_layer && blk_id != net_bounds.max_z_blk && blk_id != net_bounds.min_z_blk) {
                add_connection_to_system(blk_id, net_bounds.max_z_blk, num_pins, wl_net_w, p_placement.block_layer_nums, triplet_list_z_, matrix_diagonal_z, b_z);
                add_connection_to_system(blk_id, net_bounds.min_z_blk, num_pins, wl_net_w, p_placement.block_layer_nums, triplet_list_z_, matrix_diagonal_z, b_z);
            }
        }

        // Connect the bounds to each other. Its just easier to put these here
        // instead of in the for loop above.
        add_connection_to_system(net_bounds.max_x_blk, net_bounds.min_x_blk, num_pins, wl_net_w, p_placement.block_x_locs, triplet_list_x_, matrix_diagonal_x, b_x);
        add_connection_to_system(net_bounds.max_y_blk, net_bounds.min_y_blk, num_pins, wl_net_w, p_placement.block_y_locs, triplet_list_y_, matrix_diagonal_y, b_y);
        if (multi_layer) {
            add_connection_to_system(net_bounds.max_z_blk, net_bounds.min_z_blk, num_pins, wl_net_w, p_placement.block_layer_nums, triplet_list_z_, matrix_diagonal_z, b_z);
        }

        // ====================================================================
        // Timing Connections
        // ====================================================================
        // Only add timing connection if timing analysis is on and we are not
        // in the first iteration. The current timing flow needs legalized
        // positions to compute the delay derivative, which do not exist until
        // the next iteration. Its fine to do one wirelength driven iteration first.
        if (use_timing) {
            // Create connections from each driver pin to each of it's sink pins.
            // This will incentivize shrinking the distance from drivers to sinks
            // of connections which would improve the timing.
            APPinId driver_pin = netlist_.net_driver(net_id);
            APBlockId driver_blk = netlist_.pin_block(driver_pin);
            for (APPinId sink_pin : netlist_.net_sinks(net_id)) {
                APBlockId sink_blk = netlist_.pin_block(sink_pin);

                const auto& [timing_conn_w_x, timing_conn_w_y, timing_conn_w_z] = timing_conn_weights_[sink_pin];

                add_connection_to_system(driver_blk, sink_blk,
                                         2 /*num_pins*/, timing_conn_w_x,
                                         p_placement.block_x_locs, triplet_list_x_, matrix_diagonal_x, b_x);

                add_connection_to_system(driver_blk, sink_blk,
                                         2 /*num_pins*/, timing_conn_w_y,
                                         p_placement.block_y_locs, triplet_list_y_, matrix_diagonal_y, b_y);

                if (multi_layer) {
                    add_connection_to_system(driver_blk, sink_blk,
                                             2 /*num_pins*/, timing_conn_w_z,
                                             p_placement.block_layer_nums, triplet_list_z_, matrix_diagonal_z, b_z);
                }
            }
        }
    }

    if (iteration != 0) {
        update_linear_system_with_anchors(iteration, matrix_diagonal_x, matrix_diagonal_y, matrix_diagonal_z);
    }

    // Append the accumulated diagonal entries as one triplet per row.
    for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
        if (matrix_diagonal_x[row_id_idx] != 0.0) {
            triplet_list_x_.emplace_back(row_id_idx, row_id_idx, matrix_diagonal_x[row_id_idx]);
        }
        if (matrix_diagonal_y[row_id_idx] != 0.0) {
            triplet_list_y_.emplace_back(row_id_idx, row_id_idx, matrix_diagonal_y[row_id_idx]);
        }
        if (multi_layer && matrix_diagonal_z[row_id_idx] != 0.0) {
            triplet_list_z_.emplace_back(row_id_idx, row_id_idx, matrix_diagonal_z[row_id_idx]);
        }
    }

    // Build the sparse connectivity matrices from the triplets.
#ifdef VPR_USE_TBB
    if (num_threads_ > 1) {
        if (multi_layer) {
            tbb::parallel_invoke(
                [&]() { A_sparse_x.setFromTriplets(triplet_list_x_.begin(), triplet_list_x_.end()); },
                [&]() { A_sparse_y.setFromTriplets(triplet_list_y_.begin(), triplet_list_y_.end()); },
                [&]() { A_sparse_z.setFromTriplets(triplet_list_z_.begin(), triplet_list_z_.end()); });
        } else {
            tbb::parallel_invoke(
                [&]() { A_sparse_x.setFromTriplets(triplet_list_x_.begin(), triplet_list_x_.end()); },
                [&]() { A_sparse_y.setFromTriplets(triplet_list_y_.begin(), triplet_list_y_.end()); });
        }
        return;
    }
#endif
    A_sparse_x.setFromTriplets(triplet_list_x_.begin(), triplet_list_x_.end());
    A_sparse_y.setFromTriplets(triplet_list_y_.begin(), triplet_list_y_.end());
    if (multi_layer) {
        A_sparse_z.setFromTriplets(triplet_list_z_.begin(), triplet_list_z_.end());
    }
}

// This function adds anchors for legalized solution. Anchors are treated as fixed node,
// each connecting to a movable node. Number of nodes in a anchor net is always 2.
void B2BSolver::update_linear_system_with_anchors(unsigned iteration,
                                                  std::vector<double>& matrix_diagonal_x,
                                                  std::vector<double>& matrix_diagonal_y,
                                                  std::vector<double>& matrix_diagonal_z) {
    VTR_ASSERT_SAFE_MSG(iteration != 0,
                        "no fixed solution to anchor to in the first iteration");
    // Get the anchor weight based on the iteration number. We want the anchor
    // weights to get stronger as we get later in global placement. Found that
    // an exponential weight term worked well for this.
    double coeff_pseudo_anchor = anchor_weight_mult_ * std::exp((double)iteration / anchor_weight_exp_fac_);

    // Add an anchor for each moveable block to its solved position.
    for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
        APRowId row_id = APRowId(row_id_idx);
        APBlockId blk_id = row_id_to_blk_id_[row_id];
        double pseudo_w_x = coeff_pseudo_anchor * 2.0;
        double pseudo_w_y = coeff_pseudo_anchor * 2.0;
        matrix_diagonal_x[row_id_idx] += pseudo_w_x;
        matrix_diagonal_y[row_id_idx] += pseudo_w_y;
        b_x(row_id_idx) += pseudo_w_x * block_x_locs_legalized[blk_id];
        b_y(row_id_idx) += pseudo_w_y * block_y_locs_legalized[blk_id];

        if (has_multiple_layers()) {
            double pseudo_w_z = coeff_pseudo_anchor * 2.0;
            matrix_diagonal_z[row_id_idx] += pseudo_w_z;
            b_z(row_id_idx) += pseudo_w_z * block_z_locs_legalized[blk_id];
        }
    }
}

void B2BSolver::store_solution_into_placement(Eigen::VectorXd& dim_soln,
                                              vtr::vector<APBlockId, double>& block_dim_locs,
                                              double dim_max_pos) {
    for (size_t row_id_idx = 0; row_id_idx < num_moveable_blocks_; row_id_idx++) {
        // Since we are capping the number of iterations, the solver may not
        // have enough time to converge on a solution that is on the device.
        // Set the solution to be within the device grid. To prevent round-off
        // errors causing the position to move outside of the device, we add a
        // small buffer (epsilon) to the position.
        // TODO: Create a helper method to clamp a position to just within the
        //       device grid.
        // TODO: Should handle this better. If the solution is very negative
        //       it may indicate a bug.
        double epsilon = 0.0001;
        if (dim_soln[row_id_idx] < epsilon)
            dim_soln[row_id_idx] = epsilon;
        if (dim_soln[row_id_idx] >= dim_max_pos)
            dim_soln[row_id_idx] = dim_max_pos - epsilon;

        APRowId row_id = APRowId(row_id_idx);
        APBlockId blk_id = row_id_to_blk_id_[row_id];
        block_dim_locs[blk_id] = dim_soln[row_id_idx];
    }
}

void B2BSolver::update_net_weights(const PreClusterTimingManager& pre_cluster_timing_manager) {
    (void)pre_cluster_timing_manager;
    // Currently does not do anything. Eventually should investigate updating the
    // net weights.
    return;
}

void B2BSolver::print_statistics() {
    VTR_LOG("B2B Solver Statistics:\n");
    VTR_LOG("\tTotal number of CG iterations: %u\n", total_num_cg_iters_);
    VTR_LOG("\tTotal time spent building linear system: %g seconds\n",
            total_time_spent_building_linear_system_);
    VTR_LOG("\tTotal time spent solving linear system: %g seconds\n",
            total_time_spent_solving_linear_system_);
}

#pragma once
/**
 * @file
 * @author  Alex Singer
 * @date    September 2024
 * @brief   The declaration of the Cluster Legalizer class.
 *
 * This file declares a class called the ClusterLegalizer which encapsulates all
 * logic for creating legal clusters from prepacked molecules. This class is
 * designed to be self-contained to the point that it is able to be called
 * externally to the Packer in VPR.
 */

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include "atom_netlist_fwd.h"
#include "cluster_legalizer_fwd.h"
#include "cluster_pin_counter.h"
#include "cluster_atom_lookup.h"
#include "cluster_router.h"
#include "lb_type_rr_graph.h"
#include "noc_data_types.h"
#include "partition_region.h"
#include "prepack.h"
#include "relative_macro_packing.h"
#include "vpr_types.h"
#include "vtr_range.h"
#include "vtr_strong_id.h"
#include "vtr_vector.h"
#include "vtr_vector_map.h"
#include "atom_pb_bimap.h"
#include "vpr_utils.h"
#include "packing_signature_tree.h"

// Forward declarations
class Prepacker;
class LogicalModels;
class t_intra_cluster_placement_stats;
class t_pb_graph_node;

/**
 * @brief Holds information to be shared between molecules that represent the
 *        same chained pack pattern, specifically for packing.
 *
 * For example, molecules that are representing a long carry chain that spans
 * multiple logic blocks.
 *
 * This is holding clustering-specific information on the chains. General
 * information on chains is found in the t_chain_info type.
 */
struct t_clustering_chain_info {
    /// @brief An ID into the chain_root_pins vector in the t_pack_patterns of
    ///        the molecule.
    ///
    /// Used to get the starting point of this chain in the cluster. This ID is
    /// useful when we have multiple (architectural) carry chains in a logic
    /// block, for example. It lets us see which of the chains is being used for
    /// this long (netlist) chain, so we continue to use that chain in the
    /// packing of other molecules of this long chain.
    int chain_id = -1;

    /// @brief First molecule to be packed out of the molecules forming this
    ///        chain. This is the molecule setting the value of the chain_id.
    PackMoleculeId first_packed_molecule;
};

/// @brief The different legalization strategies the cluster legalizer can perform.
///
/// Allows the user of the API to select how thorough the legalizer should be
/// when adding molecules into clusters.
enum class ClusterLegalizationStrategy {
    FULL,               // Run the full legalizer (including intra-lb routing)
    SKIP_INTRA_LB_ROUTE // Do all legality checks except intra-lb routing
};

/// @brief The status of the cluster legalization.
enum class e_block_pack_status {
    BLK_PASSED,                // Passed legalization.
    BLK_FAILED_FEASIBLE,       // Block cannot fit in the cluster.
    BLK_FAILED_ROUTE,          // Routing within the cluster failed.
    BLK_FAILED_FLOORPLANNING,  // Conflicts with the cluster's PartitionRegion.
    BLK_FAILED_NOC_GROUP,      // Conflicts with the cluster's NoC group.
    BLK_FAILED_RELATIVE_GROUP, // Conflicts with relative placement group or chain ownership rules.
    BLK_STATUS_UNDEFINED       // No result has been set.
};

/*
 * @brief A struct containing information about the cluster.
 *
 * This contains necessary information for legalizing a cluster.
 */
struct LegalizationCluster {
    /**
     * @brief Default constructor for the LegalizationCluster class.
     *
     * This is needed to use this class within the vtr::vector_map class.
     */
    LegalizationCluster()
        : pb(nullptr)
        , type(nullptr)
        , pr(PartitionRegion())
        , noc_grp_id(NocGroupId::INVALID())
        , cluster_router()
        , placement_stats(nullptr)
        , pin_counter() {}

    /**
     * @brief Constructor for the LegalizationCluster class.
     *
     *  @param cluster_type              The type of this cluster.
     *  @param cluster_mode              The mode of this cluster.
     *  @param lb_type_rr_graphs         The RR-graphs for each cluster type.
     *  @param valid_feedback_pins       Pre-computed feedback-pin set for this type;
     *                                   owned by ClusterLegalizer, must outlive this cluster.
     *  @param lookahead                 Estimate of the remaining cost to the sinks of this type;
     *                                   owned by ClusterLegalizer, must outlive this cluster.
     *  @param enable_router_hot_start   Forwarded to ClusterRouter; enables hot-start
     *                                   routing on each try_intra_lb_route call.
     */
    LegalizationCluster(t_logical_block_type_ptr cluster_type,
                        int cluster_mode,
                        const std::vector<LbTypeRRGraph>& lb_type_rr_graphs,
                        const std::unordered_set<int>& valid_feedback_pins,
                        ClusterRouterLookahead& lookahead,
                        bool enable_router_hot_start = false);

    // This cluster owns pb and placement_stats and frees them on destruction.
    // Copying would share these pointers and free the same resources twice.
    // Move operations transfer ownership instead.
    LegalizationCluster(const LegalizationCluster&) = delete;
    LegalizationCluster& operator=(const LegalizationCluster&) = delete;
    /** @brief Transfer local ownership without moving the pb hierarchy. */
    LegalizationCluster(LegalizationCluster&& other) noexcept;
    /** @brief Transfer ownership, leaving the source empty and destructible. */
    LegalizationCluster& operator=(LegalizationCluster&& other) noexcept;
    /** @brief Swap resources without relocating the owned pb hierarchy. */
    void swap(LegalizationCluster& other) noexcept;
    /** @brief Free local packing resources and pb mappings. */
    ~LegalizationCluster();

    /** @brief Whether an atom is accepted or currently placed for a trial. */
    bool contains_atom(AtomBlockId atom) const { return atoms.count(atom) != 0; }
    /** @brief Whether a molecule has been accepted into this cluster. */
    bool contains_molecule(PackMoleculeId molecule) const { return molecule_ids.count(molecule) != 0; }

    std::unordered_set<AtomBlockId> atoms;                                           ///< Accepted and currently placed trial atoms.
    CandidateClusterId candidate_id;                                                 ///< Unique ID assigned by the ClusterLegalizer when the cluster is started.
    std::unordered_set<PackMoleculeId> molecule_ids;                                 ///< Accepted molecule membership.
    ClusterAtomPBBimap atom_pb_lookup;                                               ///< Sparse local atom to primitive pb mapping.
    std::unordered_map<MoleculeChainId, t_clustering_chain_info> pending_chain_info; ///< Chain info that has not been committed yet
    std::vector<t_pb_graph_node*> primitives_list;                                   ///< Reused molecule placement scratch.
    ClusterLegalizationStrategy strategy = ClusterLegalizationStrategy::FULL;        ///< Strategy for this attempt.
    bool routing_verified = false;                                                   ///< Actual routing verified for the current accepted atoms.
    bool finalized = false;                                                          ///< Final routing has been materialized as pb_route.

    /// @brief A list of the molecules in the cluster. By design, a cluster will
    ///        only contain molecules which have been previously legalized into
    ///        the cluster using a legalization strategy.
    std::vector<PackMoleculeId> molecules;

    /// @brief The logical block of this cluster.
    /// TODO: We should be more careful with how this is allocated. Instead of
    ///       pointers, we really should use IDs and store them in a standard
    ///       container. Currently this is being allocated with the new keyword
    ///       and freed when the cluster is destroyed; however this is used
    ///       externally to the class and it can be dangerous to pass around
    ///       a pointer to this object.
    t_pb* pb;

    /// @brief The logical block type this cluster represents.
    t_logical_block_type_ptr type;

    /// @brief The partition region of legal positions this cluster can be placed.
    ///        Used to detect if a molecule can physically be placed in a cluster.
    ///        It is derived from the partition region constraints on the atoms
    ///        in the cluster (not fundamental but good for performance).
    PartitionRegion pr;

    /// @brief The NoC group that this cluster is a part of. Is used to check if
    ///        a candidate primitive is in the same NoC group as the atom blocks
    ///        that have already been added to the primitive. This can be helpful
    ///        for optimization.
    NocGroupId noc_grp_id;

    /// @brief Relative placement group and long chain ownership of this cluster.
    t_cluster_relative_state rel_macro_state;

    /// @brief The intra lb router used for this cluster.
    ///        Contains information about the atoms in the cluster and how they
    ///        can be routed within.
    ClusterRouter cluster_router;

    /// @brief The stats on where the different atoms in the cluster are currently
    ///        placed in the cluster. This is used when the legalizer decides
    ///        what sites it should try to put a new molecule into.
    t_intra_cluster_placement_stats* placement_stats;

    /// @brief Pin counting state for this cluster's pb hierarchy. Tracks the
    ///        demand of each pin class at each pb level so the legalizer can
    ///        quickly check whether adding a candidate molecule would exceed
    ///        the pin supply of this cluster.
    ClusterPinCounter pin_counter;
};

/**
 * @brief A manager class which manages the legalization of clusters. As clusters
 *        are created, this class will legalize for each molecule added. It also
 *        provides methods which are helpful for clustering.
 *
 * Usage:
 * The user of this class maintains local clusters (LegalizationCluster objects)
 * while adding molecules, since the legalization of a cluster depends on the
 * molecules which have already been inserted into the clusters prior. The
 * ClusterLegalizer stores finalized clusters after the user calls commit_cluster.
 *
 * The class provides different legalization strategies the user may use to
 * legalize:
 *  1) SKIP_INTRA_LB_ROUTE
 *  2) FULL
 *
 * 1) SKIP_INTRA_LB_ROUTE Legalization Strategy Example:
 * This strategy will not fully route the internal connections of the clusters
 * until when the user specifies. An example of how to use this strategy would
 * look something like this. Note, this example is simplified and the result
 * of the packings should be checked and handled.
 *
 * ClusterLegalizer legalizer(...);
 *
 * LegalizationCluster new_cluster;
 * std::tie(status, new_cluster) = legalizer.start_new_cluster(seed_mol,
 *                                                            cluster_type,
 *                                                            mode,
 *                                                            ClusterLegalizationStrategy::SKIP_INTRA_LB_ROUTE);
 * for mol in molecules_to_add:
 *      // Cheaper additions, but may pack a molecule that wouldn't route.
 *      status = legalizer.add_mol_to_cluster(mol, new_cluster);
 *      if (status != e_block_pack_status::BLK_PASSED)
 *          break;
 *
 * // Do the expensive check once all molecules are in.
 * if (!legalizer.check_cluster_legality(new_cluster)) {
 *      // Discard the illegal local cluster; its destructor frees its resources.
 *      // Handle how to try again (maybe use FULL strategy).
 * } else {
 *      legalizer.clean_cluster(new_cluster);
 *      new_cluster_id = legalizer.commit_cluster(std::move(new_cluster));
 * }
 *
 * 2) FULL Legalization Strategy Example:
 * This strategy will fully route the internal connections of the clusters for
 * each molecule added. This is much more expensive to run; however, will ensure
 * that the cluster is fully legalized while it is being created. An example
 * of how to use this strategy would look something like this:
 *
 * ClusterLegalizer legalizer(...);
 *
 * LegalizationCluster new_cluster;
 * std::tie(pack_result, new_cluster) = legalizer.start_new_cluster(seed_mol,
 *                                                                 cluster_type,
 *                                                                 mode,
 *                                                                 ClusterLegalizationStrategy::FULL);
 * for mol in molecules_to_add:
 *      // Do the expensive check for each molecule added.
 *      status = legalizer.add_mol_to_cluster(mol, new_cluster);
 *      if (status != e_block_pack_status::BLK_PASSED)
 *          break;
 *
 * // Ensure routing is present even if memoization skipped routing checks.
 * if (legalizer.ensure_legal_final_routing(new_cluster)) {
 *      legalizer.clean_cluster(new_cluster);
 *      new_cluster_id = legalizer.commit_cluster(std::move(new_cluster));
 * }
 * // new_cluster_id now identifies a fully legalized cluster if committed.
 */
class ClusterLegalizer {
  public:
    // Iterator for the legalization cluster IDs
    typedef typename vtr::vector_map<LegalizationClusterId, LegalizationClusterId>::const_iterator cluster_iterator;

    // Range for the legalization cluster IDs
    typedef typename vtr::Range<cluster_iterator> cluster_range;

  private:
    /*
     * @brief Helper method that tries to pack the given molecule into a cluster.
     *
     * This method runs all the legality checks specified by the legalization
     * strategy. If the molecule can be packed into the cluster, it will insert
     * it into the cluster.
     *
     *  @param molecule                 The molecule to insert into the cluster.
     *  @param cluster                  The cluster to try to insert the molecule into.
     *  @param max_external_pin_util    The max external pin utilization for a
     *                                  cluster of this type.
     *  @param flat_recon_chains       Read-only choices from other local FlatRecon clusters.
     */
    e_block_pack_status try_pack_molecule(PackMoleculeId molecule_id,
                                          LegalizationCluster& cluster,
                                          const t_ext_pin_util& max_external_pin_util,
                                          const std::unordered_map<MoleculeChainId, t_clustering_chain_info>& flat_recon_chains);

    /**
     * @brief This function takes a chain molecule, and the pb_graph_node that is
     *        chosen for packing the molecule's root block. Using the given
     *        root_primitive, this function will identify which chain id this
     *        molecule is being mapped to and will update the chain id value inside
     *        the local cluster's pending chain information.
     */
    void update_clustering_chain_info(LegalizationCluster& cluster,
                                      PackMoleculeId chain_molecule_id,
                                      const t_pb_graph_node* root_primitive);

    /*
     * @brief Reset molecule information created while trying to cluster it.
     *
     * This code only resets information that has to do with long chains.
     */
    void reset_molecule_info(PackMoleculeId mol_id);

  public:
    // Explicitly deleted default constructor. Need to use other constructor to
    // initialize state correctly.
    ClusterLegalizer() = delete;

    /**
     * @brief Initialize the ClusterLegalizer class.
     *
     * Allocates internal state.
     *
     *  @param atom_netlist
     *          The complete atom netlist. Used to allocate internal structures
     *          to the correct size.
     *  @param prepacker
     *          The prepacker object used to prepack the atoms into molecules.
     *          A reference to this object is stored internally to be used to
     *          lookup the molecules of atoms.
     *  @param relative_macros
     *          The user-defined relative placement macros. A reference to this
     *          object is stored internally to check the relative macro rules.
     *  @param target_external_pin_util_str
     *          A string used to initialize the target external pin utilization
     *          of each cluster type.
     *  @param high_fanout_thresholds
     *          An object that stores the thresholds for a net to be considered
     *          high fanout for different block types.
     *  @param enable_pin_feasibility_filter
     *          A flag to turn on/off the check for pin usage feasibility.
     *  @param memoize_cluster_packings
     *          A flag to turn on/off the cluster memoization runtime optimization.
     *  @param enable_cluster_router_hot_start
     *          When true, each call to try_intra_lb_route seeds unchanged nets
     *          from the last successful route before running pathfinder.
     *  @param cluster_router_lookahead
     *          The estimate of the remaining cost to the sink that orders
     *          the cluster router search.
     *  @param models
     *  @param logical_block_types
     *          The logical block types of the architecture.
     *  @param log_verbosity
     *          Controls how verbose the log messages will be within this class.
     */
    ClusterLegalizer(const AtomNetlist& atom_netlist,
                     const Prepacker& prepacker,
                     const UserRelativeMacros& relative_macros,
                     const std::vector<std::string>& target_external_pin_util_str,
                     const t_pack_high_fanout_thresholds& high_fanout_thresholds,
                     bool enable_pin_feasibility_filter,
                     bool memoize_cluster_packings,
                     bool enable_cluster_router_hot_start,
                     e_cluster_router_lookahead cluster_router_lookahead,
                     const LogicalModels& models,
                     const std::vector<t_logical_block_type>& logical_block_types,
                     int log_verbosity);

    // This class allocates and deallocates memory within. This class should not
    // be copied or moved to prevent it from double freeing / losing pointers.
    ClusterLegalizer(const ClusterLegalizer&) = delete;
    ClusterLegalizer& operator=(const ClusterLegalizer&) = delete;

    /**
     * @brief Create a cluster from a seed and return the object
     *
     * @param molecule_id The seed molecule used to start the new cluster.
     * @param cluster_type The type of the cluster to start.
     * @param cluster_mode The mode of the new cluster for the given type.
     * @param strategy The legality checks to perform while creating and growing the cluster.
     * @param flat_recon_chains chain choices used by the FlatRecon packer.
     * @return The packing status and the local cluster. On failure, the status
     *         gives the reason and the returned cluster is empty.
     */
    std::tuple<e_block_pack_status, LegalizationCluster>
    start_new_cluster(PackMoleculeId molecule_id,
                      t_logical_block_type_ptr cluster_type,
                      int cluster_mode,
                      ClusterLegalizationStrategy strategy,
                      const std::unordered_map<MoleculeChainId, t_clustering_chain_info>& flat_recon_chains = {});

    /**
     * @brief Try to add an available molecule to a caller-owned cluster.
     *
     * The cluster's legalization strategy decides which checks are performed.
     * If the addition is unsuccessful (a check fails), the molecule remains
     * unclustered and the previously accepted molecules remain in the cluster.
     *
     * @param molecule_id The molecule to add to the cluster.
     * @param cluster The cluster to add the molecule to.
     * @param flat_recon_chains chain choices used by the FlatRecon packer.
     * @return The packing status, including the reason if the addition fails.
     */
    e_block_pack_status add_mol_to_cluster(PackMoleculeId molecule_id,
                                           LegalizationCluster& cluster,
                                           const std::unordered_map<MoleculeChainId, t_clustering_chain_info>& flat_recon_chains = {});

    /** @brief Publish a routed, cleaned cluster and create its persistent ID. */
    LegalizationClusterId commit_cluster(LegalizationCluster&& cluster);

    /*
     * @brief Destroy the given cluster.
     *
     * This unclusters all molecules in the cluster so they can be re-clustered
     * into different clusters. Should call the compress() method after destroying
     * one or more clusters.
     *
     *  @param cluster_id       The ID of the cluster to destroy.
     */
    void destroy_cluster(LegalizationClusterId cluster_id);

    /*
     * @brief Compress the internal storage of clusters. Should be called
     *        eventually after one or more clusters are destroyed.
     *
     * Similar to the Netlist compress method. Will invalidate all Legalization
     * Cluster IDs.
     *
     * This method can be quite expensive, so it is a good idea to batch many
     * cluster destructions and then compress at the end.
     */
    void compress();

    /*
     * @brief A range of all cluster IDs in the legalizer.
     *
     * If the legalizer has been compressed (or no clusters have been destroyed)
     * then all cluster IDs in this list will be valid and represent a non-empty
     * legalization cluster.
     */
    cluster_range clusters() const {
        return vtr::make_range(legalization_cluster_ids_.begin(), legalization_cluster_ids_.end());
    }

    /*
     * @brief Check that the given cluster is fully legal.
     *
     * This method runs an intra_lb_route on the given cluster. This ignores
     * the cluster legalization strategy set by the user. This method will not
     * correct the problematic molecules, it will only return true if the
     * cluster is legal and false if it is not.
     *
     *  @param cluster          The cluster to check legalization of.
     *
     *  @return                 True if the cluster is legal, false otherwise.
     */
    bool check_cluster_legality(LegalizationCluster& cluster);

    /*
     * @brief Ensure that the cluster has a legal final routing.
     *
     * Checks that the cluster is routable. If it is routable, ensures that
     * an up-to-date routing has been created and stored in the appropriate
     * clustering data structures, creating one if not.
     *
     * For SKIP_INTRA_LB_ROUTE packing, this is the first time routing
     * is run on the cluster and may fail. For detailed routing with the
     * the PackingSignatureTree enabled, this function makes sure the cluster
     * has a routing to pass to later stages since routing steps may have been
     * skipped for cluster patterns where the legality was known from packing
     * a previous cluster.
     *
     *  @param cluster          The cluster to check legalization of.
     *
     *  @return                 True if the cluster is routed and legal, false otherwise.
     * */
    bool ensure_legal_final_routing(LegalizationCluster& cluster);

    /*
     * @brief Cleans the cluster of unnecessary data, reducing the memory footprint.
     *
     * After this function is called, no more molecules can be added to the
     * cluster. This method will ensure that the cluster has enough information
     * to generate a clustered netlist from the legalized clusters.
     *
     * Specifically, this frees the pb stats (which is used by the clusterer
     * to compute the gain) and the router data of the cluster.
     *
     * TODO: The pb stats should really not be calculated or stored in the
     *       cluster legalizer.
     *
     *  @param cluster      The routed cluster to prepare for commit.
     */
    void clean_cluster(LegalizationCluster& cluster);

    /*
     * @brief Verify that all atoms have been clustered into some cluster.
     *
     * This will not verify if all the clusters are fully legal.
     */
    void verify();

    /**
     * @brief Verify that committed clusters have their final pb_route.
     *
     * Clusters must be routed and cleaned before commit; this checks the
     * finalization invariant before generating the clustered netlist.
     */
    void finalize();

    /*
     * @brief Resets the legalizer to its initial state.
     *
     * Destroys all clusters and resets the cluster placement stats. Also frees
     * the data built by the cluster router lookaheads.
     */
    void reset();

    /*
     * @brief Checks if the given molecule is compatible with the given cluster.
     *
     * A molecule is compatible with a cluster if there exists a free primitive
     * (a primitive that is not currently occupied by other atoms) of the correct
     * type to accommodate each type of atom in the molecule.
     *
     * This is a quick check to see if a molecule can go in the given cluster.
     * "This is a necessary but not sufficient test for a molecule to be able to
     * go in a cluster. By calling it you can save runtime for impossible cases
     * vs. calling the full checks.
     */
    bool is_molecule_compatible(PackMoleculeId molecule_id,
                                const LegalizationCluster& cluster) const;

    /// @brief Gets the top-level pb of the given cluster.
    inline t_pb* get_cluster_pb(LegalizationClusterId cluster_id) const {
        VTR_ASSERT_SAFE(cluster_id.is_valid() && (size_t)cluster_id < legalization_clusters_.size());
        const LegalizationCluster& cluster = legalization_clusters_[cluster_id];
        return cluster.pb;
    }

    /// @brief Gets the name of the given cluster.
    inline const std::string& get_cluster_name(LegalizationClusterId cluster_id) const {
        VTR_ASSERT_SAFE(cluster_id.is_valid() && (size_t)cluster_id < legalization_clusters_.size());
        const LegalizationCluster& cluster = legalization_clusters_[cluster_id];
        return cluster.pb->name;
    }

    /// @brief Gets the logical block type of the given cluster.
    inline t_logical_block_type_ptr get_cluster_type(LegalizationClusterId cluster_id) const {
        VTR_ASSERT_SAFE(cluster_id.is_valid() && (size_t)cluster_id < legalization_clusters_.size());
        const LegalizationCluster& cluster = legalization_clusters_[cluster_id];
        return cluster.type;
    }

    /// @brief Gets the current partition region (the intersection of all
    ///        contained atoms) of the given cluster.
    inline const PartitionRegion& get_cluster_pr(LegalizationClusterId cluster_id) const {
        VTR_ASSERT_SAFE(cluster_id.is_valid() && (size_t)cluster_id < legalization_clusters_.size());
        const LegalizationCluster& cluster = legalization_clusters_[cluster_id];
        return cluster.pr;
    }

    /// @brief Gets the molecules currently packed within the given cluster.
    inline const std::vector<PackMoleculeId>& get_cluster_molecules(LegalizationClusterId cluster_id) const {
        VTR_ASSERT_SAFE(cluster_id.is_valid() && (size_t)cluster_id < legalization_clusters_.size());
        const LegalizationCluster& cluster = legalization_clusters_[cluster_id];
        return cluster.molecules;
    }

    /// @brief Gets the current number of molecules in the cluster.
    inline size_t get_num_molecules_in_cluster(LegalizationClusterId cluster_id) const {
        VTR_ASSERT_SAFE(cluster_id.is_valid() && (size_t)cluster_id < legalization_clusters_.size());
        const LegalizationCluster& cluster = legalization_clusters_[cluster_id];
        return cluster.molecules.size();
    }

    /// @brief Gets the total number of cluster inputs available.
    size_t get_num_cluster_inputs_available(const LegalizationCluster& cluster) const;

    /// @brief Gets the ID of the cluster that contains the given atom block.
    inline LegalizationClusterId get_atom_cluster(AtomBlockId blk_id) const {
        VTR_ASSERT_SAFE(blk_id.is_valid() && (size_t)blk_id < atom_cluster_.size());
        return atom_cluster_[blk_id];
    }

    /// @brief Return whether the atom belongs to a committed cluster.
    inline bool is_atom_clustered(AtomBlockId blk_id) const {
        // A valid cluster ID means the atom belongs to a committed cluster.
        return get_atom_cluster(blk_id) != LegalizationClusterId::INVALID();
    }

    /// @brief Return whether the molecule belongs to a committed cluster.
    inline bool is_mol_clustered(PackMoleculeId mol_id) const {
        VTR_ASSERT_SAFE(mol_id.is_valid());
        // A valid cluster ID means the molecule belongs to a committed cluster.
        return molecule_cluster_[mol_id].is_valid();
    }

    /**
     * @brief Return whether the atom belongs to a committed cluster or the
     *        given cluster that has not been committed yet.
     */
    bool is_atom_clustered(AtomBlockId atom, const LegalizationCluster& cluster) const {
        return cluster.contains_atom(atom) || is_atom_clustered(atom);
    }
    /**
     * @brief Return whether the molecule belongs to a committed cluster or the
     *        given cluster that has not been committed yet.
     */
    bool is_mol_clustered(PackMoleculeId molecule, const LegalizationCluster& cluster) const {
        return cluster.contains_molecule(molecule) || is_mol_clustered(molecule);
    }

    /** @brief Get chain info from committed clusters only. */
    const t_clustering_chain_info& get_chain_info(MoleculeChainId chain_id) const {
        VTR_ASSERT(chain_id.is_valid());
        return clustering_chain_info_[chain_id];
    }

    /**
     * @brief Get chain info from the given cluster that has not been committed
     *        yet, falling back to committed clusters if it has no entry.
     */
    const t_clustering_chain_info& get_chain_info(MoleculeChainId chain_id,
                                                  const LegalizationCluster& cluster) const;

    /// @brief Returns a reference to the target_external_pin_util object. This
    ///        allows the user to modify the external pin utilization if needed.
    inline t_ext_pin_util_targets& get_target_external_pin_util() {
        return target_external_pin_util_;
    }

    /**
     * @brief Access relative placement packing support, if the design has macros.
     *
     * The clusterer and seed selector use it to choose and order group molecules.
     */
    inline const std::optional<RelativeMacroPacker>& relative_macro_packer() const {
        return relative_macro_packer_;
    }

    /*
     * @brief Set how verbose the log messages should be for the cluster legalizer.
     *
     * This allows the user to set the verbosity at different points for easier
     * usability.
     *
     * Set the verbosity to 4 to see most of the log messages on how the
     * molecules move through the legalizer.
     * Set the verbosity to 5 to see all the log messages in the legalizer.
     *
     *  @param verbosity    The value to set the verbosity to.
     */
    inline void set_log_verbosity(int verbosity) {
        log_verbosity_ = verbosity;
    }

    inline const AtomPBBimap& atom_pb_lookup() const { return atom_pb_lookup_; }
    inline AtomPBBimap& mutable_atom_pb_lookup() { return atom_pb_lookup_; }

    /// @brief Destructor of the class. Frees allocated data.
    ~ClusterLegalizer();

  private:
    /** @brief Resolve local and committed choices, then fall back to sibling local clusters. */
    const t_clustering_chain_info& get_chain_info(
        MoleculeChainId chain_id,
        const LegalizationCluster& cluster,
        const std::unordered_map<MoleculeChainId, t_clustering_chain_info>& flat_recon_chains) const;

    /** @brief Restore the shared memoization cursor for this local cluster. */
    void load_packing_signature(const LegalizationCluster& cluster);

    /// @brief Build the per-type feedback-pin sets used by the intra-cluster router.
    ///        Called once by the constructor.
    void init_feedback_pin_sets(const std::vector<t_logical_block_type>& logical_block_types);

    /// @brief The routing resource graph of each logical block type, indexed by
    ///        type index. Declared before the clusters since their routers
    ///        reference these graphs.
    const std::vector<LbTypeRRGraph> lb_type_rr_graphs_;

    /// @brief A vector of the legalization cluster IDs. If any of them are
    ///        invalid, then that means that the cluster has been destroyed.
    vtr::vector_map<LegalizationClusterId, LegalizationClusterId> legalization_cluster_ids_;

    /// @brief Lookup table for which cluster each molecule is in.
    vtr::vector_map<PackMoleculeId, LegalizationClusterId> molecule_cluster_;

    /// @brief Clustering chain information for each of the chains in the prepacker.
    vtr::vector_map<MoleculeChainId, t_clustering_chain_info> clustering_chain_info_;

    /// @brief List of all legalization clusters.
    vtr::vector_map<LegalizationClusterId, LegalizationCluster> legalization_clusters_;

    /// @brief A lookup-table for which cluster the given atom is packed into.
    vtr::vector_map<AtomBlockId, LegalizationClusterId> atom_cluster_;

    /// @brief Stores the NoC group ID of each atom block. Atom blocks that
    ///        belong to different NoC groups can't be clustered with each other
    ///        into the same clustered block. Under some optimization settings
    ///        to improve placement locality / NoC usage. Atoms with different
    ///        NoC group IDs belong to logic that is disjoint except through
    ///        NoC traffic.
    vtr::vector<AtomBlockId, NocGroupId> atom_noc_grp_id_;

    /// @brief The maximum fractional utilization of cluster external
    ///        input/output pins during packing (between 0 and 1).
    t_ext_pin_util_targets target_external_pin_util_;

    /// @brief The max size of any molecule. This is used to allocate a dynamic
    ///        array within the legalizer, and in its current form this is a bit
    ///        expensive to calculate from the prepacker.
    size_t max_molecule_size_;

    /// @brief The ID to assign to the next candidate cluster started by
    ///        start_new_cluster. Atomic so that IDs stay unique if clusters
    ///        are started concurrently.
    std::atomic<size_t> next_candidate_cluster_id_{0};

    /// @brief Per-type set of top-level output pin indices with Fc_out > 0.
    ///        Indexed by t_logical_block_type::index.
    std::vector<std::unordered_set<int>> valid_feedback_pins_by_type_;

    /// @brief Per-type estimate of the remaining cost to the sinks of the RR
    ///        graph, used by the cluster router. The kind is set by the cluster
    ///        router lookahead option. Indexed by t_logical_block_type::index.
    std::vector<std::unique_ptr<ClusterRouterLookahead>> lookaheads_by_type_;

    /// @brief Enforces the relative placement macro rules. Only created when
    ///        the design has relative macros.
    std::optional<RelativeMacroPacker> relative_macro_packer_;

    /// @brief Controls whether the pin counting feasibility filter is used
    ///        during clustering. When enabled the clustering engine counts the
    ///        number of available pins in groups/classes of mutually connected
    ///        pins within a cluster. These counts are used to quickly filter
    ///        out candidate primitives/atoms/molecules for which the cluster
    ///        has insufficient pins to route (without performing a full
    ///        routing). This reduces packing run-time. This matches the packer
    ///        option of the same name.
    bool enable_pin_feasibility_filter_;

    /// @brief When true, each ClusterRouter seeds unchanged nets from the last
    ///        successful route before running pathfinder (hot-start). Matches
    ///        the --cluster_router_hot_start packer option.
    bool enable_cluster_router_hot_start_;

    /// @brief Used to set the verbosity of log messages in the legalizer. Used
    ///        for debugging. When log_verbosity > 3, the legalizer will print
    ///        messages when a molecule is successful during legalization. When
    ///        log_verbosity is > 4, the legalizer will print when a molecule
    ///        fails a legality check. This parameter is also passed into the
    ///        intra-lb router.
    int log_verbosity_;

    /// @brief The prepacker object that stores the molecules which will be
    ///        legalized into clusters.
    const Prepacker& prepacker_;

    /// @brief A two way map between AtomBlockIds and pb types. This is a copy
    /// of the AtomPBBimap in the global context's AtomLookup
    AtomPBBimap atom_pb_lookup_;

    /// @brief A structure for tracking and identifying cluster packing
    ///        patterns that have been previously tested for routing
    ///        feasibility. Cluster legality check results are memoized and
    ///        reused to avoid repeating work.
    std::optional<PackingSignatureTree> packing_signature_tree_;
};

/**
 * @brief Check that the two atom blocks blk_id and sibling_blk_id (which should
 *        both be memory slices) are feasible, in the sense that they have
 *        precisely the same net connections (with the exception of nets in data
 *        port classes).
 *
 * Note that this routine does not check pin feasibility against the cur_pb_type, so
 * primitive_type_feasible() should also be called on blk_id before concluding it is feasible.
 *
 * @param blk_id          The atom block being checked for sibling feasibility.
 * @param cur_pb_type     The primitive type to check net connections against.
 * @param sibling_blk_id  The sibling atom to compare net connections with.
 * @return                True if the two blocks are sibling-feasible.
 */
bool primitive_memory_sibling_feasible(const AtomBlockId blk_id, const t_pb_type* cur_pb_type, const AtomBlockId sibling_blk_id);

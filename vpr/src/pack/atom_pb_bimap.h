#pragma once
/**
 * @brief   The declaration of the atom to pb bimap classes.
 *
 * This file declares a class template that contains a two way mapping between
 * AtomBlockIds and pb types, and its global and cluster-local variants.
 */

#include <unordered_map>
#include "atom_netlist_fwd.h"
#include "vpr_types.h"
#include "vtr_bimap.h"
#include "vtr_linear_map.h"

// Forward declaration
class t_pb_graph_node;

/**
 * @brief Class that holds a bimap between atoms and pb types.
 *        This means that you can get a pb from an atom and the
 *        other way around.
 *
 * Use the AtomPBBimap and ClusterAtomPBBimap aliases instead of naming this
 * template directly. The member functions are defined and explicitly
 * instantiated for these aliases in atom_pb_bimap.cpp.
 *
 * @tparam AtomMap The map type used for the atom to pb direction. The pb to
 *                 atom direction is always an unordered_map.
 */
template<template<typename...> class AtomMap>
class AtomPBBimapTemplate {
  public:
    /**
     * @brief Returns the leaf pb associated with the atom blk_id, or nullptr if there is none
     * @note  this is the lowest level pb which corresponds directly to the atom block
     */
    const t_pb* atom_pb(const AtomBlockId blk_id) const;

    /// @brief Returns the atom block id associated with pb, or an invalid id if there is none
    AtomBlockId pb_atom(const t_pb* pb) const;

    /// @brief Convenience wrapper around atom_pb to access the associated graph node
    const t_pb_graph_node* atom_pb_graph_node(const AtomBlockId blk_id) const;

    /**
     * @brief Sets the bidirectional mapping between an atom and pb
     *
     * If either blk_id or pb are not valid, any existing mapping is removed
     */
    void set_atom_pb(const AtomBlockId blk_id, const t_pb* pb);

    /// @brief Sets the pb for all blocks in the netlist to nullptr.
    void reset_bimap();

    /// @brief Returns if the bimap is empty
    bool is_empty() const;

  private:
    /// @brief Two way map between AtomBlockIds and t_pb
    vtr::bimap<AtomBlockId, const t_pb*, AtomMap, std::unordered_map> atom_to_pb_;
};

/// @brief Bimap over all atoms in the netlist. Used in the global AtomLookup
///        context and for the committed clusters in ClusterLegalizer.
using AtomPBBimap = AtomPBBimapTemplate<vtr::linear_map>;

/// @brief Bimap over the atoms of a single cluster. Its storage scales with the
///        number of atoms placed in the cluster instead of the netlist size.
using ClusterAtomPBBimap = AtomPBBimapTemplate<std::unordered_map>;

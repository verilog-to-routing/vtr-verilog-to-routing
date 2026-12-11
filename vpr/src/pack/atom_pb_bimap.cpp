/**
 * @brief   The code for the AtomPBBimapTemplate class.
 *
 * This file implements the member functions of AtomPBBimapTemplate and
 * explicitly instantiates it for AtomPBBimap and ClusterAtomPBBimap.
 */

#include "atom_pb_bimap.h"

template<template<typename...> class AtomMap>
const t_pb* AtomPBBimapTemplate<AtomMap>::atom_pb(const AtomBlockId blk_id) const {
    auto iter = atom_to_pb_.find(blk_id);
    return iter == atom_to_pb_.end() ? nullptr : iter->second;
}

template<template<typename...> class AtomMap>
AtomBlockId AtomPBBimapTemplate<AtomMap>::pb_atom(const t_pb* pb) const {
    auto iter = atom_to_pb_.find(pb);
    return iter == atom_to_pb_.inverse_end() ? AtomBlockId::INVALID() : iter->second;
}

template<template<typename...> class AtomMap>
const t_pb_graph_node* AtomPBBimapTemplate<AtomMap>::atom_pb_graph_node(const AtomBlockId blk_id) const {
    const t_pb* pb = atom_pb(blk_id);
    return pb ? pb->pb_graph_node : nullptr;
}

template<template<typename...> class AtomMap>
void AtomPBBimapTemplate<AtomMap>::set_atom_pb(const AtomBlockId blk_id, const t_pb* pb) {
    if (blk_id && pb) {
        // If both are valid store the mapping
        atom_to_pb_.update(blk_id, pb);
    } else if (blk_id) {
        atom_to_pb_.erase(blk_id);
    } else if (pb) {
        atom_to_pb_.erase(pb);
    }
}

template<template<typename...> class AtomMap>
void AtomPBBimapTemplate<AtomMap>::reset_bimap() {
    atom_to_pb_.clear();
}

template<template<typename...> class AtomMap>
bool AtomPBBimapTemplate<AtomMap>::is_empty() const {
    return atom_to_pb_.empty();
}

template class AtomPBBimapTemplate<vtr::linear_map>;
template class AtomPBBimapTemplate<std::unordered_map>;

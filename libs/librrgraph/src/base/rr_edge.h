#pragma once

#include <vector>

#include "librrgraph_types.h"
#include "rr_graph_fwd.h"
#include "vtr_assert.h"

struct t_rr_edge_info {
    t_rr_edge_info(RRNodeId from, RRNodeId to, short type, bool is_remapped) noexcept
        : from_node(from)
        , to_node(to)
        , switch_type(type)
        , remapped(is_remapped) {}

    RRNodeId from_node = RRNodeId::INVALID();
    RRNodeId to_node = RRNodeId::INVALID();
    short switch_type = LIBRRGRAPH_UNDEFINED_VAL;
    bool remapped = false;

    friend bool operator<(const t_rr_edge_info& lhs, const t_rr_edge_info& rhs) {
        VTR_ASSERT(lhs.remapped == rhs.remapped);
        return lhs.from_node != rhs.from_node ? lhs.from_node < rhs.from_node
               : lhs.to_node != rhs.to_node   ? lhs.to_node < rhs.to_node
                                              : lhs.switch_type < rhs.switch_type;
    }

    friend bool operator==(const t_rr_edge_info& lhs, const t_rr_edge_info& rhs) {
        VTR_ASSERT(lhs.remapped == rhs.remapped);
        return lhs.from_node == rhs.from_node && lhs.to_node == rhs.to_node && lhs.switch_type == rhs.switch_type;
    }
};

typedef std::vector<t_rr_edge_info> t_rr_edge_info_set;

/// @brief Sorts and removes duplicate RR edges in-place.
void uniquify_edges(t_rr_edge_info_set& rr_edges_to_create);

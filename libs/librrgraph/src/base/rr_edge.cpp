#include "rr_edge.h"

#include <algorithm>

void uniquify_edges(t_rr_edge_info_set& rr_edges_to_create) {
    std::stable_sort(rr_edges_to_create.begin(), rr_edges_to_create.end());
    rr_edges_to_create.erase(std::unique(rr_edges_to_create.begin(), rr_edges_to_create.end()), rr_edges_to_create.end());
}

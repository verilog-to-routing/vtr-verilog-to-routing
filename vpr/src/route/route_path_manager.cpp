#include "route_path_manager.h"
#include "vpr_context.h"
#include "routing_context.h"
#include "route_common.h"
#include "route_tree.h"
#include "vtr_assert.h"

PathManager::PathManager() {
    // Only init data structure if required by RCV
    // Is disabled by default
    is_enabled_ = false;
}

PathManager::~PathManager() {
    free_all_memory();
}

bool PathManager::node_exists_in_tree(t_heap_path* path_data,
                                      RRNodeId to_node) {
    // Prevent seg faults for searching path data structures that haven't been created yet
    if (!path_data || !is_enabled_) return false;

    VTR_ASSERT_DEBUG_MSG(route_tree_set_valid_, "RCV route tree set must be built before path search");

    // First check the smaller current path, the ordering of these checks might effect runtime slightly
    for (auto& node : path_data->path_rr) {
        if (node == to_node) {
            return true;
        }
    }

    // Search through route tree set for nodes existence
    auto node_exists_in_route_tree = route_tree_nodes_.find(to_node);

    if (node_exists_in_route_tree != route_tree_nodes_.end()) {
        return true;
    }

    return false;
}

void PathManager::insert_backwards_path_into_traceback(t_heap_path* path_data, float cost, float backward_path_cost, RoutingContext& route_ctx) {
    if (!is_enabled_) return;

    for (unsigned i = 1; i < path_data->edge.size() - 1; i++) {
        RRNodeId node_2 = path_data->path_rr[i];
        RREdgeId edge = path_data->edge[i - 1];
        route_ctx.rr_node_route_inf[node_2].prev_edge = edge;
        route_ctx.rr_node_route_inf[node_2].path_cost = cost;
        route_ctx.rr_node_route_inf[node_2].backward_path_cost = backward_path_cost;
    }
}

bool PathManager::is_enabled() {
    return is_enabled_;
}

void PathManager::set_enabled(bool enable) {
    is_enabled_ = enable;
}

void PathManager::alloc_path_struct(t_heap_path*& tptr) {
    // TODO: Use arena allocation for this part

    // If RCV isn't enabled return a nullptr
    if (!is_enabled_) {
        return;
    }

    // if (tptr == nullptr) {
    // Use a free node list to avoid unnecessary data allocation
    // If there are unused data structures in memory use these
    if (!freed_nodes_.empty()) {
        tptr = freed_nodes_.back();
        freed_nodes_.pop_back();
    } else {
        tptr = new t_heap_path;
        alloc_list_.push_back(tptr);
    }
    // }

    tptr->path_rr.clear();
    tptr->edge.clear();
    tptr->backward_cong = 0.;
    tptr->backward_delay = 0.;
}

void PathManager::free_path_struct(t_heap_path*& tptr) {
    // Put freed structs in a freed array to be used later
    if (tptr != nullptr) {
        freed_nodes_.push_back(tptr);
        tptr = nullptr;
    }
}

void PathManager::free_all_memory() {
    // Only delete freed nodes because doing a partial arena alloc scheme
    // Actually delete in heap_type
    for (t_heap_path* node : alloc_list_) {
        delete node;
    }
}

void PathManager::empty_heap() {
    if (!is_enabled_) return;

    freed_nodes_.resize(alloc_list_.size());

    // Copy alloc_list_ into the freed nodes list
    std::ranges::copy(alloc_list_, freed_nodes_.begin());
}

bool PathManager::route_tree_set_valid() const {
    return route_tree_set_valid_;
}

void PathManager::build_route_tree_set(const RouteTreeNode& rt_root) {
    route_tree_nodes_.clear();
    route_tree_set_valid_ = true;
    add_branch_to_route_tree_set(rt_root);
}

void PathManager::add_branch_to_route_tree_set(const RouteTreeNode& new_branch) {
    if (!route_tree_set_valid_) return;

    // all_nodes() doesn't include the node it is called on
    route_tree_nodes_.insert(new_branch.inode);
    for (const RouteTreeNode& rt_node : new_branch.all_nodes()) {
        route_tree_nodes_.insert(rt_node.inode);
    }
}

void PathManager::clear_route_tree_set() {
    route_tree_nodes_.clear();
    route_tree_set_valid_ = false;
}

void PathManager::move(t_heap_path*& dest, t_heap_path*& src) {
    // Free the current dest structure if it exists
    free_path_struct(dest);

    dest = src;

    // Invalidate the source pointer to ensure it isn't double 'freed'
    src = nullptr;
}

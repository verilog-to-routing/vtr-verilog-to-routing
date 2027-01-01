/**
 * @file sync_netlists_to_routing_flat.cpp
 *
 * @brief Implementation of sync_netlists_to_routing_flat().
 */

#include "clustered_netlist_fwd.h"
#include "logic_types.h"
#include "netlist_fwd.h"
#include "physical_types.h"
#include "physical_types_util.h"
#include "vtr_time.h"
#include "vtr_assert.h"

#include "globals.h"
#include "vpr_utils.h"
#include "route_utils.h"

#include "sync_netlists_to_routing_flat.h"
#include "bus_mux_route_types.h"
#include <algorithm>
#include <deque>
#include <ranges>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/**
 * @brief A CLB input pin connected only to ignored atom sink pins of a routed net.
 *
 * Restore this pin when rebuilding the clustered netlist, and preserve the packer's
 * intra-cluster routing from the pin to the atom sink pins.
 */
struct t_kept_pin {
    ClusterBlockId block;               ///< CLB containing the input pin.
    const t_pb_graph_pin* pb_graph_pin; ///< Top-level CLB input pin.
    AtomNetId atom_net;                 ///< Atom net connected to the CLB input pin.
};

/**
 * @brief The packed driver of a net with kept pins.
 *
 * Flat routing may reach all the routed sinks of the net inside its driver's cluster. The net then
 * needs a CLB output pin only to drive its ignored sinks in other clusters.
 */
struct t_kept_driver {
    ClusterBlockId block;              ///< CLB containing the driver.
    const t_pb_graph_pin* atom_pin;    ///< Primitive pin driving the net.
    const t_pb_graph_pin* packed_opin; ///< CLB output pin used by the packer.
};

/**
 * @brief CLB input pins and intra-cluster routing to preserve during netlist synchronization.
 */
struct t_kept_pins {
    std::vector<t_kept_pin> pins;                                             ///< CLB input pins to restore.
    std::unordered_map<AtomNetId, t_kept_driver> drivers;                     ///< Drivers of the nets in pins, used only if flat routing keeps the net inside a cluster.
    std::unordered_map<ClusterBlockId, std::unordered_set<int>> pb_route_ids; ///< pb_route IDs to preserve per CLB.
};

/* Static function decls (file-scope) */

/**
 * @brief Fail if a bus mux uses multiple input sets in a cluster's rebuilt pb_route.
 *
 * Conflicts make .net.post_routing unconfigurable.
 *
 * @param kept_pb_route_ids IDs of preserved intra-cluster routing entries in pb_route.
 */
static void check_cluster_bus_mux_selects(ClusterBlockId clb_blk_id, const t_pb_routes& pb_route, const std::unordered_set<int>& kept_pb_route_ids);

/**
 * @brief Describe a bus mux pin, its atom net, and whether the pin was routed by the flat router.
 *
 * @param kept_pb_route_ids IDs of pb_route entries that retain the packer's intra-cluster routing.
 */
static std::string describe_bus_mux_pin(const t_pb_graph_pin* pin, AtomNetId net, const std::unordered_set<int>& kept_pb_route_ids);

/**
 * @brief Collect CLB input pins connected only to ignored atom sink pins of routed nets.
 *
 * Must run before rebuilding the clustered netlist or pb_route.
 */
static t_kept_pins collect_kept_pins();

/**
 * @brief Get the pb_route IDs to preserve for a CLB.
 * @return The preserved IDs, or an empty set if there are none.
 */
static const std::unordered_set<int>& get_kept_pb_route_ids(const t_kept_pins& kept_pins, ClusterBlockId block);

/**
 * @brief Check that netlist compression preserved the block IDs stored in kept_pins.
 *
 * These IDs must remain valid throughout the rebuild.
 */
static void check_kept_pin_blocks_unchanged(const t_kept_pins& kept_pins, const ClusteredNetlist::IdRemapper& remapped);

/**
 * @brief Get the CLB port for pb_graph_pin, creating it if needed.
 */
static ClusterPortId get_or_create_port(ClusteredNetlist& clb_netlist, ClusterBlockId clb, const t_pb_graph_pin* pb_graph_pin);

/**
 * @brief Collect intra-cluster connections from a route tree.
 *
 * @param out_connections Vector to append (source, sink) RR node pairs to.
 */
static void get_intra_cluster_connections(const RouteTree& tree, std::vector<std::pair<RRNodeId, RRNodeId>>& out_connections);

/**
 * @brief Expand a flat-routed connection into an intra-cluster path in out_pb's pb_route.
 *
 * The flat router compresses paths in the RRG into nodes. Use a breadth-first search to recover
 * the path.
 *
 * @param out_pb CLB whose intra-cluster routing is updated.
 * @param kept_pb_route_ids pb_route IDs preserved for ignored connections. Using one is an error.
 */
static void route_intra_cluster_conn(const t_pb_graph_pin* source_pin, const t_pb_graph_pin* sink_pin, AtomNetId net_id, t_pb* out_pb, const std::unordered_set<int>& kept_pb_route_ids);

/**
 * @brief Rebuild each CLB's pb_route from flat routing results.
 *
 * Nets without route trees keep their existing intra-cluster routing.
 *
 * @param kept_pins CLB input pins and intra-cluster routing to preserve for ignored connections.
 */
static void sync_pb_routes_to_routing(const t_kept_pins& kept_pins);

/**
 * @brief Route a net from its driver to a free CLB output pin, and add the path to the rebuilt pb_route.
 *
 * The packed output pin is used if it is still free and reachable. Otherwise, flat routing uses it for
 * another net, and any other free output pin is used.
 *
 * @param clb_netlist Clustered netlist with all the pins used by flat routing.
 * @param kept_pb_route_ids pb_route IDs preserved for ignored connections in the driver's CLB.
 * @return The CLB output pin, or nullptr if none can be reached.
 */
static const t_pb_graph_pin* route_kept_driver_to_opin(const t_kept_driver& driver, AtomNetId atom_net, const ClusteredNetlist& clb_netlist, const std::unordered_set<int>& kept_pb_route_ids);

/**
 * @brief Rebuild ClusteredNetlist from flat routing results, since nets can move into or out of a block.
 *
 * Must run after sync_pb_routes_to_routing(), since nets with kept pins may need a new CLB output pin.
 *
 * @param kept_pins CLB input pins to restore for ignored atom sink pins.
 */
static void sync_clustered_netlist_to_routing(const t_kept_pins& kept_pins);

/** Rebuild atom_lookup.atom_pin_pb_graph_pin and pb.atom_pin_bit_index from flat routing results.
 * These contain mappings between the AtomNetlist and the physical pins, which are invalidated after flat routing due to changed pin rotations.
 * (i.e. the primitive has equivalent input pins and flat routing used a different pin) */
static void fixup_atom_pb_graph_pin_mapping(void);

/* Function definitions */

/** Get the ClusterBlockId for a given RRNodeId. */
inline ClusterBlockId get_cluster_block_from_rr_node(RRNodeId inode) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const PlacementContext& place_ctx = g_vpr_ctx.placement();
    const RRGraphView& rr_graph = device_ctx.rr_graph;

    t_physical_tile_loc node_phy_tile_loc(rr_graph.node_xlow(inode),
                                          rr_graph.node_ylow(inode),
                                          rr_graph.node_layer_low(inode));
    t_physical_tile_type_ptr physical_tile = device_ctx.grid.get_physical_type(node_phy_tile_loc);

    int source_pin = rr_graph.node_pin_num(inode);

    // The returned capacity is relative to the sub tile
    auto [sub_tile, rel_cap] = get_sub_tile_from_pin_physical_num(physical_tile, source_pin);
    VTR_ASSERT_SAFE_MSG(sub_tile != nullptr, "Pin is not on any sub tile of the tile");
    VTR_ASSERT_SAFE_MSG(rel_cap >= 0, "Pin's capacity relative to its sub tile is negative");
    int subtile = sub_tile->capacity.low + rel_cap;
    VTR_ASSERT_SAFE_MSG(sub_tile->capacity.is_in_range(subtile), "Pin's sub tile number is outside its sub tile's capacity");

    // The placer will only place Clusters at the root tile location. Need to
    // offset to the root tile location to get the cluster block at this
    // tile.
    int width_offset = device_ctx.grid.get_width_offset(node_phy_tile_loc);
    int height_offset = device_ctx.grid.get_height_offset(node_phy_tile_loc);

    ClusterBlockId clb = place_ctx.grid_blocks().block_at_location({rr_graph.node_xlow(inode) - width_offset,
                                                                    rr_graph.node_ylow(inode) - height_offset,
                                                                    subtile,
                                                                    rr_graph.node_layer_low(inode)});

    return clb;
}

static t_kept_pins collect_kept_pins() {
    const ClusteredNetlist& clb_nlist = g_vpr_ctx.clustering().clb_nlist;
    const AtomNetlist& atom_nlist = g_vpr_ctx.atom().netlist();
    const AtomLookup& atom_lookup = g_vpr_ctx.atom().lookup();

    auto is_ignored = [&atom_nlist](AtomPinId atom_pin) { return atom_nlist.pin_is_ignored(atom_pin); };

    t_kept_pins kept_pins;

    for (ClusterNetId clb_net : clb_nlist.nets()) {
        // Use the atom netlist's ignored flags, since route constraints only update the clustered netlist.
        AtomNetId atom_net = atom_lookup.atom_net(clb_net);
        if (!atom_net || atom_nlist.net_is_ignored(atom_net) || !get_route_tree_from_atom_net_id(atom_net))
            continue;

        if (std::ranges::none_of(atom_nlist.net_sinks(atom_net), is_ignored))
            continue;

        for (ClusterPinId clb_pin : clb_nlist.net_sinks(clb_net)) {
            ClusterBlockId block = clb_nlist.pin_block(clb_pin);
            int logical_pin = clb_nlist.pin_logical_index(clb_pin);

            std::vector<AtomPinId> atom_sinks = find_clb_pin_sink_atom_pins(clb_nlist, block, logical_pin);
            if (std::ranges::none_of(atom_sinks, is_ignored))
                continue;
            VTR_ASSERT_MSG(std::ranges::all_of(atom_sinks, is_ignored), "The atom sinks behind a clustered pin are all ignored or all non-ignored");

            const t_pb_graph_pin* pb_graph_pin = get_pb_graph_node_pin_from_block_pin(block, logical_pin);
            VTR_ASSERT(pb_graph_pin->pin_count_in_cluster == logical_pin);
            kept_pins.pins.push_back({block, pb_graph_pin, atom_net});

            if (!kept_pins.drivers.contains(atom_net)) {
                ClusterPinId driver_pin = clb_nlist.net_driver(clb_net);
                ClusterBlockId driver_block = clb_nlist.pin_block(driver_pin);
                kept_pins.drivers[atom_net] = {driver_block,
                                               atom_lookup.atom_pin_pb_graph_pin(atom_nlist.net_driver(atom_net)),
                                               get_pb_graph_node_pin_from_block_pin(driver_block, clb_nlist.pin_logical_index(driver_pin))};
            }

            // Preserve intra-cluster routing from the CLB input pin to its ignored atom sink pins.
            // The rebuilt intra-cluster routing must not use these pb_route entries.
            const t_pb_routes& pb_routes = clb_nlist.block_pb(block)->pb_route;
            std::unordered_set<int>& kept_pb_route_ids = kept_pins.pb_route_ids[block];
            std::vector<int> ids_to_visit = {logical_pin};
            while (!ids_to_visit.empty()) {
                int pb_route_id = ids_to_visit.back();
                ids_to_visit.pop_back();

                const t_pb_route& pb_route = pb_routes[pb_route_id];
                VTR_ASSERT(pb_route.atom_net_id == atom_net);
                kept_pb_route_ids.insert(pb_route_id);

                for (int sink_pb_route_id : pb_route.sink_pb_pin_ids) {
                    // Each child in the routing tree must be driven by its parent.
                    VTR_ASSERT(pb_routes[sink_pb_route_id].driver_pb_pin_id == pb_route_id);
                    ids_to_visit.push_back(sink_pb_route_id);
                }
            }
        }
    }

    return kept_pins;
}

static const std::unordered_set<int>& get_kept_pb_route_ids(const t_kept_pins& kept_pins, ClusterBlockId block) {
    static const std::unordered_set<int> no_pb_route_ids;

    auto block_ids = kept_pins.pb_route_ids.find(block);
    return block_ids != kept_pins.pb_route_ids.end() ? block_ids->second : no_pb_route_ids;
}

static void get_intra_cluster_connections(const RouteTree& tree, std::vector<std::pair<RRNodeId, RRNodeId>>& out_connections) {
    const RRGraphView& rr_graph = g_vpr_ctx.device().rr_graph;

    for (const RouteTreeNode& node : tree.all_nodes()) {
        const vtr::optional<const RouteTreeNode&> parent = node.parent();
        if (!parent) /* Root */
            continue;

        /* Find the case where both nodes are IPIN/OPINs and on the same block */
        e_rr_type type = rr_graph.node_type(node.inode);
        e_rr_type parent_type = rr_graph.node_type(parent->inode);

        if ((type == e_rr_type::IPIN || type == e_rr_type::OPIN) && (parent_type == e_rr_type::IPIN || parent_type == e_rr_type::OPIN)) {
            ClusterBlockId clb = get_cluster_block_from_rr_node(node.inode);
            ClusterBlockId parent_clb = get_cluster_block_from_rr_node(parent->inode);
            if (clb == parent_clb)
                out_connections.push_back({parent->inode, node.inode});
        }
    }
}

static void route_intra_cluster_conn(const t_pb_graph_pin* source_pin, const t_pb_graph_pin* sink_pin, AtomNetId net_id, t_pb* out_pb, const std::unordered_set<int>& kept_pb_route_ids) {
    std::unordered_set<const t_pb_graph_pin*> visited;
    std::deque<const t_pb_graph_pin*> queue;
    std::unordered_map<const t_pb_graph_pin*, const t_pb_graph_pin*> prev;

    t_pb_routes& out_pb_routes = out_pb->pb_route;

    queue.push_back(source_pin);
    prev[source_pin] = NULL;

    while (!queue.empty()) {
        const t_pb_graph_pin* cur_pin = queue.front();
        queue.pop_front();
        if (visited.count(cur_pin))
            continue;
        visited.insert(cur_pin);

        /* Backtrack and return */
        if (cur_pin == sink_pin) {
            break;
        }

        for (t_pb_graph_edge* edge : cur_pin->output_edges) {
            t_pb_graph_pin* next_pin = edge->output_pin();
            queue.push_back(next_pin);
            prev[next_pin] = cur_pin;
        }
    }

    VTR_ASSERT_MSG(visited.count(sink_pin), "Couldn't find sink pin");

    /* Collect path: we need to build pb_routes from source to sink */
    std::vector<const t_pb_graph_pin*> path;
    const t_pb_graph_pin* cur_pin = sink_pin;
    while (cur_pin != source_pin) {
        path.push_back(cur_pin);
        cur_pin = prev[cur_pin];
    }
    path.push_back(source_pin);

    /* Output the path into out_pb, starting from source. This is where the pb_route is updated */
    int prev_pin_id = -1;
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        cur_pin = *it;
        int cur_pin_id = cur_pin->pin_count_in_cluster;

        // Reject flat routing that uses pb_route entries preserved for ignored connections.
        if (kept_pb_route_ids.contains(cur_pin_id)) {
            const AtomNetlist& atom_nlist = g_vpr_ctx.atom().netlist();
            VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                            "Cluster '%s': the routed path of net '%s' runs through pin %s, "
                            "which is on the packer's path of an ignored connection of net '%s'\n",
                            out_pb->name.c_str(),
                            atom_nlist.net_name(net_id).c_str(),
                            cur_pin->to_string().c_str(),
                            atom_nlist.net_name(out_pb_routes[cur_pin_id].atom_net_id).c_str());
        }

        // insert() leaves the existing entry untouched if cur_pin_id is already in the map.
        t_pb_route& cur_pb_route = out_pb_routes.insert(std::make_pair(cur_pin_id, t_pb_route{net_id, -1, {}, cur_pin})).first->second;

        if (prev_pin_id != -1) {
            t_pb_route& prev_pb_route = out_pb_routes[prev_pin_id];
            prev_pb_route.sink_pb_pin_ids.push_back(cur_pin_id);
            cur_pb_route.driver_pb_pin_id = prev_pb_route.pb_graph_pin->pin_count_in_cluster;
        }

        prev_pin_id = cur_pin_id;
    }
}

static const t_pb_graph_pin* route_kept_driver_to_opin(const t_kept_driver& driver, AtomNetId atom_net, const ClusteredNetlist& clb_netlist, const std::unordered_set<int>& kept_pb_route_ids) {
    t_pb* clb_pb = clb_netlist.block_pb(driver.block);
    t_pb_routes& pb_routes = clb_pb->pb_route;

    // Check that an edge belongs to the mode in which its pb_type is packed.
    auto is_in_packed_mode = [clb_pb](const t_pb_graph_edge* edge) {
        const t_mode* mode = edge->interconnect->parent_mode;
        const t_pb_graph_node* owner = edge->output_pin()->parent_node;
        if (owner->pb_type != mode->parent_pb_type)
            owner = owner->parent_pb_graph_node;
        const t_pb* owner_pb = clb_pb->find_pb(owner);
        return owner_pb != nullptr && !owner_pb->is_primitive() && owner_pb->get_mode() == mode;
    };

    auto is_free_opin = [&](const t_pb_graph_pin* pin) {
        if (!pin->is_root_block_pin() || pin->port->type != OUT_PORT)
            return false;
        ClusterPortId port = clb_netlist.find_port(driver.block, pin->port->name);
        return !port || !clb_netlist.port_pin(port, pin->pin_number);
    };

    // Breadth-first search over the pins already routed for the net and the free pins.
    std::unordered_map<const t_pb_graph_pin*, const t_pb_graph_pin*> prev = {{driver.atom_pin, nullptr}};
    std::deque<const t_pb_graph_pin*> queue = {driver.atom_pin};
    const t_pb_graph_pin* opin = nullptr;
    while (!queue.empty()) {
        const t_pb_graph_pin* cur_pin = queue.front();
        queue.pop_front();

        if (is_free_opin(cur_pin)) {
            if (opin == nullptr || cur_pin == driver.packed_opin)
                opin = cur_pin;
            if (opin == driver.packed_opin)
                break;
        }

        for (const t_pb_graph_edge* edge : cur_pin->output_edges) {
            const t_pb_graph_pin* next_pin = edge->output_pin();
            if (prev.contains(next_pin) || !is_in_packed_mode(edge))
                continue;

            auto next_route = pb_routes.find(next_pin->pin_count_in_cluster);
            if (next_route != pb_routes.end()) {
                // Follow the routed path of this net, but not its preserved ignored connections.
                if (next_route->second.atom_net_id != atom_net
                    || next_route->second.driver_pb_pin_id != cur_pin->pin_count_in_cluster
                    || kept_pb_route_ids.contains(next_pin->pin_count_in_cluster))
                    continue;
            }
            prev[next_pin] = cur_pin;
            queue.push_back(next_pin);
        }
    }

    // Add the part of the path which is not routed yet to pb_route, starting from the driver.
    std::vector<const t_pb_graph_pin*> path;
    for (const t_pb_graph_pin* pin = opin; pin != nullptr; pin = prev[pin]) {
        path.push_back(pin);
    }
    int prev_pin_id = UNDEFINED;
    for (const t_pb_graph_pin* pin : path | std::views::reverse) {
        int pin_id = pin->pin_count_in_cluster;
        bool inserted = pb_routes.insert(std::make_pair(pin_id, t_pb_route{atom_net, prev_pin_id, {}, pin})).second;
        if (inserted && prev_pin_id != UNDEFINED) {
            pb_routes[prev_pin_id].sink_pb_pin_ids.push_back(pin_id);
        }
        prev_pin_id = pin_id;
    }

    return opin;
}

static void sync_pb_routes_to_routing(const t_kept_pins& kept_pins) {
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const AtomContext& atom_ctx = g_vpr_ctx.atom();
    ClusteringContext& cluster_ctx = g_vpr_ctx.mutable_clustering();
    const RRGraphView& rr_graph = device_ctx.rr_graph;

    // Clear pb_route entries that will be rebuilt from the flat routing results.
    for (ClusterBlockId clb_blk_id : cluster_ctx.clb_nlist.blocks()) {
        // Preserve intra-cluster routing for nets without route trees and for ignored atom sink pins.
        std::vector<int> pins_to_erase;
        t_pb_routes& pb_routes = cluster_ctx.clb_nlist.block_pb(clb_blk_id)->pb_route;
        const std::unordered_set<int>& kept_pb_route_ids = get_kept_pb_route_ids(kept_pins, clb_blk_id);
        for (auto& [pin, pb_route] : pb_routes) {
            // Flat routing uses atom net route trees.
            if (!get_route_tree_from_atom_net_id(pb_route.atom_net_id)) {
                continue;
            }
            if (kept_pb_route_ids.contains(pin)) {
                continue;
            }
            pins_to_erase.push_back(pin);
        }

        for (int pin : pins_to_erase) {
            pb_routes.erase(pin);
        }
    }

    /* Go through each route tree and rebuild the pb_routes */
    for (AtomNetId net_id : atom_ctx.netlist().nets()) {
        const vtr::optional<RouteTree>& tree = get_route_tree_from_atom_net_id(net_id);
        if (!tree)
            continue; /* No routing at this AtomNetId */

        /* Get all intrablock connections */
        std::vector<std::pair<RRNodeId, RRNodeId>> conns_to_restore; /* (source, sink) */
        get_intra_cluster_connections(tree.value(), conns_to_restore);

        /* Restore the connections */
        for (auto [source_inode, sink_inode] : conns_to_restore) {
            ClusterBlockId clb = get_cluster_block_from_rr_node(source_inode);
            t_physical_tile_type_ptr physical_tile = device_ctx.grid.get_physical_type({rr_graph.node_xlow(source_inode),
                                                                                        rr_graph.node_ylow(source_inode),
                                                                                        rr_graph.node_layer_low(source_inode)});
            int source_pin = rr_graph.node_pin_num(source_inode);
            int sink_pin = rr_graph.node_pin_num(sink_inode);

            // Look up pb graph pins (tile pin numbers are not block pin numbers on multi-sub-tile tiles)
            t_logical_block_type_ptr logical_block = cluster_ctx.clb_nlist.block_type(clb);
            const t_pb_graph_pin* sink_pb_graph_pin = get_pb_pin_from_pin_physical_num(physical_tile, logical_block, sink_pin);
            const t_pb_graph_pin* source_pb_graph_pin = get_pb_pin_from_pin_physical_num(physical_tile, logical_block, source_pin);

            t_pb* pb = cluster_ctx.clb_nlist.block_pb(clb);

            /* Route between the pins */
            route_intra_cluster_conn(source_pb_graph_pin, sink_pb_graph_pin, net_id, pb, get_kept_pb_route_ids(kept_pins, clb));
        }
    }
}

/** Rebuild the ClusterNetId <-> AtomNetId lookup after compressing the ClusterNetlist.
 * Needs the old ClusterNetIds in atom_ctx.lookup(). Won't work after calling compress() twice,
 * since we won't have access to the old IDs in the IdRemapper anywhere. */
inline void rebuild_atom_nets_lookup(ClusteredNetlist::IdRemapper& remapped) {
    AtomContext& atom_ctx = g_vpr_ctx.mutable_atom();
    AtomLookup& atom_lookup = atom_ctx.mutable_lookup();

    for (AtomNetId atom_net_id : atom_ctx.netlist().nets()) {
        vtr::optional<const std::vector<ClusterNetId>&> old_clb_nets_opt = atom_lookup.clb_nets(atom_net_id);
        if (!old_clb_nets_opt)
            continue;
        std::vector<ClusterNetId> old_clb_nets = old_clb_nets_opt.value();
        atom_lookup.remove_atom_net(atom_net_id);
        for (ClusterNetId old_clb_net : old_clb_nets) {
            ClusterNetId new_clb_net = remapped.new_net_id(old_clb_net);
            atom_lookup.add_atom_clb_net(atom_net_id, new_clb_net);
        }
    }
}

static void check_kept_pin_blocks_unchanged(const t_kept_pins& kept_pins, const ClusteredNetlist::IdRemapper& remapped) {
    for (const t_kept_pin& kept_pin : kept_pins.pins) {
        VTR_ASSERT(remapped.new_block_id(kept_pin.block) == kept_pin.block);
    }
}

static ClusterPortId get_or_create_port(ClusteredNetlist& clb_netlist, ClusterBlockId clb, const t_pb_graph_pin* pb_graph_pin) {
    ClusterPortId port_id = clb_netlist.find_port(clb, pb_graph_pin->port->name);
    if (!port_id) {
        PortType port_type;
        if (pb_graph_pin->port->is_clock)
            port_type = PortType::CLOCK;
        else if (pb_graph_pin->port->type == IN_PORT)
            port_type = PortType::INPUT;
        else if (pb_graph_pin->port->type == OUT_PORT)
            port_type = PortType::OUTPUT;
        else
            VPR_FATAL_ERROR(VPR_ERROR_PACK, "Unsupported port type.");
        port_id = clb_netlist.create_port(clb, pb_graph_pin->port->name, pb_graph_pin->port->num_pins, port_type);
    }
    return port_id;
}

/** Regenerate clustered netlist nets from routing results */
static void sync_clustered_netlist_to_routing(const t_kept_pins& kept_pins) {
    ClusteringContext& cluster_ctx = g_vpr_ctx.mutable_clustering();
    PlacementContext& place_ctx = g_vpr_ctx.mutable_placement();
    ClusteredNetlist& clb_netlist = cluster_ctx.clb_nlist;
    const DeviceContext& device_ctx = g_vpr_ctx.device();
    const RRGraphView& rr_graph = device_ctx.rr_graph;
    AtomContext& atom_ctx = g_vpr_ctx.mutable_atom();
    const AtomLookup& atom_lookup = atom_ctx.lookup();

    /* 1. Remove all nets, pins and ports from the clustered netlist.
     * Do not remove entries for nets without an existing route tree,
     * since we don't have the information to rebuild those parts. */
    std::vector<ClusterNetId> nets_to_remove;
    std::vector<ClusterPinId> pins_to_remove;
    std::vector<ClusterPortId> ports_to_remove;

    for (ClusterNetId net_id : clb_netlist.nets()) {
        AtomNetId atom_net_id = atom_lookup.atom_net(net_id);
        if (!get_route_tree_from_atom_net_id(atom_net_id))
            continue;

        nets_to_remove.push_back(net_id);
    }
    /* Mark ports and pins for removal. Don't remove a port if
     * it has at least one pin remaining */
    for (ClusterPortId port_id : clb_netlist.ports()) {
        size_t skipped_pins = 0;

        for (ClusterPinId pin_id : clb_netlist.port_pins(port_id)) {
            ClusterNetId clb_net_id = clb_netlist.pin_net(pin_id);
            AtomNetId atom_net_id = atom_lookup.atom_net(clb_net_id);
            if (atom_net_id && !get_route_tree_from_atom_net_id(atom_net_id)) {
                skipped_pins++;
            } else {
                pins_to_remove.push_back(pin_id);
            }
        }

        if (!skipped_pins) // All pins have been removed, remove port
            ports_to_remove.push_back(port_id);
    }

    /* ClusteredNetlist's iterators rely on internal lookups, so we mark for removal
     * while iterating, then remove in bulk */
    for (ClusterNetId net_id : nets_to_remove) {
        clb_netlist.remove_net(net_id);
        atom_ctx.mutable_lookup().remove_clb_net(net_id);
    }
    for (ClusterPinId pin_id : pins_to_remove) {
        clb_netlist.remove_pin(pin_id);
    }
    for (ClusterPortId port_id : ports_to_remove) {
        clb_netlist.remove_port(port_id);
    }

    /* 2. Reset all internal lookups for netlist */
    ClusteredNetlist::IdRemapper remapped = clb_netlist.compress();
    rebuild_atom_nets_lookup(remapped);
    check_kept_pin_blocks_unchanged(kept_pins, remapped);

    // Reconnect preserved CLB input pins to the first clustered net created for their atom net.
    // The ID stays invalid if no clustered net is created: the net then gets a CLB output pin below.
    std::unordered_map<AtomNetId, ClusterNetId> kept_pin_clb_nets;
    for (const t_kept_pin& kept_pin : kept_pins.pins) {
        kept_pin_clb_nets[kept_pin.atom_net] = ClusterNetId::INVALID();
    }

    /* 3. Walk each routing in the atom netlist. If a node is on the tile, add a ClusterPinId for it.
     * Add the associated net and port too if they don't exist */
    for (AtomNetId atom_net_id : atom_ctx.netlist().nets()) {
        const vtr::optional<RouteTree>& tree = get_route_tree_from_atom_net_id(atom_net_id);
        if (!tree)
            continue; // No route tree for this atom net.

        ClusterNetId clb_net_id;
        int clb_nets_so_far = 0;
        for (const RouteTreeNode& rt_node : tree->all_nodes()) {
            e_rr_type node_type = rr_graph.node_type(rt_node.inode);
            if (node_type != e_rr_type::IPIN && node_type != e_rr_type::OPIN)
                continue;

            t_physical_tile_type_ptr physical_tile = device_ctx.grid.get_physical_type({rr_graph.node_xlow(rt_node.inode),
                                                                                        rr_graph.node_ylow(rt_node.inode),
                                                                                        rr_graph.node_layer_low(rt_node.inode)});

            int pin_index = rr_graph.node_pin_num(rt_node.inode);

            ClusterBlockId clb = get_cluster_block_from_rr_node(rt_node.inode);

            if (!is_pin_on_tile(physical_tile, pin_index))
                continue;

            const t_pb_graph_pin* pb_graph_pin = get_pb_pin_from_pin_physical_num(physical_tile, clb_netlist.block_type(clb), pin_index);

            ClusterPortId port_id = get_or_create_port(clb_netlist, clb, pb_graph_pin);
            PinType pin_type = node_type == e_rr_type::OPIN ? PinType::DRIVER : PinType::SINK;

            // Pin already exists. This means a global net that was not routed (i.e. 'ideal' mode).
            // Check this before creating a net for an OPIN: otherwise we would create a net whose
            // driver pin is never added (skipped below), leaving it undriven and corrupting the
            // netlist during compress().
            ClusterPinId existing_pin = clb_netlist.port_pin(port_id, pb_graph_pin->pin_number);
            if (existing_pin) {
                VTR_LOG_WARN("Pin %s of block %s has a global or clock net"
                             " connected and it has a routing clash with the flat router."
                             " This may cause inconsistent results.\n",
                             pb_graph_pin->to_string().c_str(),
                             clb_netlist.block_name(clb).c_str());
                // The driver pin (and hence its net) already exists. Reuse that net so any sinks
                // appearing under this OPIN in the route tree connect to it instead of a new,
                // undriven net.
                if (node_type == e_rr_type::OPIN)
                    clb_net_id = clb_netlist.pin_net(existing_pin);
                continue;
            }

            // OPIN on the tile: create a new clb_net_id and add all ports & pins into here
            // Due to how the route tree is traversed, all nodes until the next OPIN on the tile will
            // be under this OPIN, so this is valid (we don't need to get the branch explicitly)
            if (node_type == e_rr_type::OPIN) {
                std::string net_name;
                net_name = atom_ctx.netlist().net_name(atom_net_id) + "_" + std::to_string(clb_nets_so_far);
                clb_net_id = clb_netlist.create_net(net_name);
                atom_ctx.mutable_lookup().add_atom_clb_net(atom_net_id, clb_net_id);
                if (clb_nets_so_far == 0 && kept_pin_clb_nets.contains(atom_net_id)) {
                    kept_pin_clb_nets[atom_net_id] = clb_net_id;
                }
                clb_nets_so_far++;
            }

            ClusterPinId new_pin = clb_netlist.create_pin(port_id, pb_graph_pin->pin_number, clb_net_id, pin_type, pb_graph_pin->pin_count_in_cluster);
            clb_netlist.set_pin_net(new_pin, pin_type, clb_net_id);
        }
    }

    // Restore the CLB input pins after processing all route trees so conflicts do not depend on net order.
    for (const t_kept_pin& kept_pin : kept_pins.pins) {
        const t_pb_graph_pin* pb_graph_pin = kept_pin.pb_graph_pin;

        ClusterNetId& kept_clb_net = kept_pin_clb_nets.at(kept_pin.atom_net);
        if (!kept_clb_net) {
            // The routed part of the net stays inside its driver's cluster: find an output pin for the ignored sinks
            const t_kept_driver& driver = kept_pins.drivers.at(kept_pin.atom_net);
            const std::string& atom_net_name = atom_ctx.netlist().net_name(kept_pin.atom_net);

            const t_pb_graph_pin* opin = route_kept_driver_to_opin(driver, kept_pin.atom_net, clb_netlist, get_kept_pb_route_ids(kept_pins, driver.block));
            if (!opin) {
                VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                                "Cluster '%s': the ignored connections of net '%s' need an output pin of the cluster, "
                                "but flat routing leaves no free path from %s to one (packed output pin: %s)\n",
                                clb_netlist.block_name(driver.block).c_str(),
                                atom_net_name.c_str(),
                                driver.atom_pin->to_string().c_str(),
                                driver.packed_opin->to_string().c_str());
            }

            ClusterPortId driver_port = get_or_create_port(clb_netlist, driver.block, opin);
            kept_clb_net = clb_netlist.create_net(atom_net_name + "_0");
            atom_ctx.mutable_lookup().add_atom_clb_net(kept_pin.atom_net, kept_clb_net);
            clb_netlist.create_pin(driver_port, opin->pin_number, kept_clb_net, PinType::DRIVER, opin->pin_count_in_cluster);
        }

        ClusterPortId port_id = get_or_create_port(clb_netlist, kept_pin.block, pb_graph_pin);
        ClusterPinId existing_pin = clb_netlist.port_pin(port_id, pb_graph_pin->pin_number);
        if (existing_pin) {
            VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                            "Cluster '%s': pin %s has an ignored connection of net '%s', "
                            "but a routed path runs through this pin (clustered net '%s')\n",
                            clb_netlist.block_name(kept_pin.block).c_str(),
                            pb_graph_pin->to_string().c_str(),
                            atom_ctx.netlist().net_name(kept_pin.atom_net).c_str(),
                            clb_netlist.net_name(clb_netlist.pin_net(existing_pin)).c_str());
        }

        // The connection to this CLB input pin is ignored by the router.
        ClusterPinId new_pin = clb_netlist.create_pin(port_id, pb_graph_pin->pin_number, kept_clb_net, PinType::SINK, pb_graph_pin->pin_count_in_cluster);
        clb_netlist.set_pin_is_ignored(new_pin, true);
    }

    // All the routed sinks of a net may be lost to the routing clash above. The net then only has
    // the restored pins, so it is ignored, as when a packing is loaded.
    for (const auto& [atom_net, clb_net] : kept_pin_clb_nets) {
        if (std::ranges::all_of(clb_netlist.net_sinks(clb_net), [&](ClusterPinId sink) { return clb_netlist.pin_is_ignored(sink); })) {
            clb_netlist.set_net_is_ignored(clb_net, true);
            clb_netlist.set_net_is_global(clb_net, true);
        }
    }

    /* 4. Rebuild internal cluster netlist lookups */
    remapped = clb_netlist.compress();
    rebuild_atom_nets_lookup(remapped);
    check_kept_pin_blocks_unchanged(kept_pins, remapped);
    /* 5. Rebuild place_ctx.physical_pins lookup
     * TODO: maybe we don't need this fn and pin_index is enough? */
    BlkLocRegistry& blk_loc_registry = place_ctx.mutable_blk_loc_registry();
    vtr::vector_map<ClusterPinId, int>& physical_pins = place_ctx.mutable_physical_pins();
    physical_pins.clear();
    for (ClusterBlockId clb : clb_netlist.blocks()) {
        blk_loc_registry.place_sync_external_block_connections(clb);
    }
}

static void fixup_atom_pb_graph_pin_mapping(void) {
    const ClusteringContext& cluster_ctx = g_vpr_ctx.clustering();
    AtomContext& atom_ctx = g_vpr_ctx.mutable_atom();

    for (ClusterBlockId clb : cluster_ctx.clb_nlist.blocks()) {
        /* Collect all innermost pb routes */
        std::vector<int> sink_pb_route_ids;
        t_pb* clb_pb = cluster_ctx.clb_nlist.block_pb(clb);
        for (const auto& [pb_route_id, pb_route] : clb_pb->pb_route) {
            if (pb_route.sink_pb_pin_ids.empty())
                sink_pb_route_ids.push_back(pb_route_id);
        }

        for (int sink_pb_route_id : sink_pb_route_ids) {
            t_pb_route& pb_route = clb_pb->pb_route.at(sink_pb_route_id);

            const t_pb_graph_pin* atom_pbg_pin = pb_route.pb_graph_pin;
            t_pb* atom_pb = clb_pb->find_mutable_pb(atom_pbg_pin->parent_node);
            AtomBlockId atb = atom_ctx.lookup().atom_pb_bimap().pb_atom(atom_pb);
            if (!atb)
                continue;

            /* Find atom port from pbg pin's model port */
            AtomPortId atom_port = atom_ctx.netlist().find_atom_port(atb, atom_pbg_pin->port->model_port);

            /* Not an equivalent port, so no need to do fixup */
            if (atom_pbg_pin->port->equivalent != PortEquivalence::FULL) {
                continue;
            }

            for (AtomPinId atom_pin : atom_ctx.netlist().port_pins(atom_port)) {
                /* Match net IDs from pb_route and atom netlist and connect in lookup */
                if (pb_route.atom_net_id == atom_ctx.netlist().pin_net(atom_pin)) {
                    atom_ctx.mutable_lookup().set_atom_pin_pb_graph_pin(atom_pin, atom_pbg_pin);
                    atom_pb->set_atom_pin_bit_index(atom_pbg_pin, atom_ctx.netlist().pin_port_bit(atom_pin));
                }
            }
        }
    }
}

static std::string describe_bus_mux_pin(const t_pb_graph_pin* pin, AtomNetId net, const std::unordered_set<int>& kept_pb_route_ids) {
    const AtomNetlist& atom_nlist = g_vpr_ctx.atom().netlist();

    VTR_ASSERT(net);
    // A routed atom net can have ignored connections that retain their original intra-cluster routing.
    bool is_flat_routed = get_route_tree_from_atom_net_id(net) && !kept_pb_route_ids.contains(pin->pin_count_in_cluster);
    return vtr::string_fmt("%s (net '%s', %s)", pin->to_string(false).c_str(), atom_nlist.net_name(net).c_str(),
                           is_flat_routed ? "flat-routed" : "not routed, packer path kept");
}

static void check_cluster_bus_mux_selects(ClusterBlockId clb_blk_id, const t_pb_routes& pb_route, const std::unordered_set<int>& kept_pb_route_ids) {
    const ClusteredNetlist& clb_nlist = g_vpr_ctx.clustering().clb_nlist;

    /** @brief A bus mux's input set and first pin/net, used to report conflicts. */
    struct t_mux_select {
        t_bus_mux_key key;         ///< Bus mux instance.
        int set;                   ///< Selected input set.
        const t_pb_graph_pin* pin; ///< First pin using this mux.
        AtomNetId net;             ///< Net at that pin.
    };
    // Clusters have few bus muxes, so a linear search suffices.
    std::vector<t_mux_select> selects;

    for (const auto& [pin_id, route] : pb_route) {
        if (route.driver_pb_pin_id == UNDEFINED || route.pb_graph_pin == nullptr) {
            continue;
        }
        const t_pb_graph_pin* pin = route.pb_graph_pin;
        // Match the incoming edge to the recorded driver pin.
        for (int iedge = 0; iedge < pin->num_input_edges; iedge++) {
            const t_pb_graph_edge* edge = pin->input_edges[iedge];
            if (edge->input_pin()->pin_count_in_cluster != route.driver_pb_pin_id) {
                continue;
            }
            if (!edge->is_bus_mux()) {
                break;
            }
            const t_bus_mux_key key{edge->interconnect, edge->bus_mux_owner()};
            auto found = std::ranges::find_if(selects, [&key](const t_mux_select& entry) noexcept {
                return entry.key == key;
            });
            if (found == selects.end()) {
                selects.push_back({key, edge->driver_set, pin, route.atom_net_id});
            } else if (found->set != edge->driver_set) {
                VPR_FATAL_ERROR(VPR_ERROR_ROUTE,
                                "Cluster '%s': bus-based mux '%s' in %s[%d] is driven from more than one input set "
                                "after routing: %s from set %d, but %s from set %d\n",
                                clb_nlist.block_name(clb_blk_id).c_str(),
                                key.interconnect->name.c_str(), key.owner->pb_type->name, key.owner->placement_index,
                                describe_bus_mux_pin(found->pin, found->net, kept_pb_route_ids).c_str(), found->set,
                                describe_bus_mux_pin(pin, route.atom_net_id, kept_pb_route_ids).c_str(), edge->driver_set);
            }
            break;
        }
    }
}

/**
 * Regenerate intra-cluster routing in the packer ctx from flat routing results.
 * This function SHOULD be run ONLY when routing is finished!!!
 */
void sync_netlists_to_routing_flat(void) {
    vtr::ScopedStartFinishTimer timer("Synchronize the packed netlist to routing optimization");

    // Save CLB input pins with ignored atom sink pins and their intra-cluster routing before rebuilding.
    const t_kept_pins kept_pins = collect_kept_pins();

    sync_pb_routes_to_routing(kept_pins);
    sync_clustered_netlist_to_routing(kept_pins);
    fixup_atom_pb_graph_pin_mapping();

    const ClusteringContext& cluster_ctx = g_vpr_ctx.clustering();
    cluster_ctx.clb_nlist.verify();

    // Validate the rebuilt routes used to write .net.post_routing.
    for (ClusterBlockId clb_blk_id : cluster_ctx.clb_nlist.blocks()) {
        if (cluster_ctx.clb_nlist.block_type(clb_blk_id)->has_bus_mux()) {
            check_cluster_bus_mux_selects(clb_blk_id, cluster_ctx.clb_nlist.block_pb(clb_blk_id)->pb_route, get_kept_pb_route_ids(kept_pins, clb_blk_id));
        }
    }
}

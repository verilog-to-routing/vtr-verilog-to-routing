#pragma once

#include <array>

#include "clustered_netlist_utils.h"
#include "net_pin_timing_invalidator_fwd.h"
#include "routing_netlist.h"
#include "tatum/TimingGraph.hpp"
#include "tatum/TimingGraphFwd.hpp"
#include "timing_info.h"
#include "vtr_range.h"

#ifdef VPR_USE_TBB
#include <tbb/concurrent_unordered_set.h>
#else
#include "vtr_vec_id_set.h"
#endif

/** Make NetPinTimingInvalidator a virtual class since it does nothing for the general case of non-incremental
 * timing updates. It should really be templated on the type of timing update to not pay the cost for vtable
 * lookups, but this is the best approach without putting a template on every function which uses this machine.
 *
 * The invalidator is templated on the type of the IDs of the pins it invalidates, so it only accepts pins of
 * the netlist it was built for: placement uses the invalidator of the pins of the clustered netlist
 * (ClusterPinTimingInvalidator) and routing the invalidator of the pins of a routing netlist
 * (RoutingPinTimingInvalidator). */
template<typename PinId>
class NetPinTimingInvalidator {
  public:
    virtual ~NetPinTimingInvalidator() = default;

    /** Invalidates all timing edges associated with the connection driving the specified pin.
     * Is concurrently safe. */
    virtual void invalidate_connection(PinId pin) = 0;

    /** Resets invalidation state for this class
     * Not concurrently safe! */
    virtual void reset() = 0;
};

//Helper class for iterating through the timing edges associated with a particular
//pin of a netlist, and invalidating them.
//
//For efficiency, it pre-calculates and stores the mapping from the pins -> tatum::EdgeIds,
//and tracks whether a particular pin has been already invalidated (to avoid the expense
//of invalidating it multiple times)
template<typename PinId>
class IncrNetPinTimingInvalidator : public NetPinTimingInvalidator<PinId> {
  public:
    /**
     * @brief Builds the invalidator of the pins of a netlist.
     *
     *  @param pins
     *      All the pins of the netlist, in the order of their IDs.
     *  @param pin_atom_pins
     *      A function which returns the atom pins connected to a pin of the netlist.
     *  @param atom_nlist
     *      The atom netlist.
     *  @param atom_lookup
     *      The lookup between the atom pins and the nodes of the timing graph.
     *  @param timing_info
     *      The timing info whose delays are invalidated.
     */
    template<typename PinRange, typename PinAtomPinsFn>
    IncrNetPinTimingInvalidator(PinRange pins,
                                PinAtomPinsFn pin_atom_pins,
                                const AtomNetlist& atom_nlist,
                                const AtomLookup& atom_lookup,
                                std::shared_ptr<TimingInfo> timing_info)
        : timing_info_(std::move(timing_info)) {
        size_t num_pins = pins.size();
        pin_first_edge_.reserve(num_pins + 1); //Exact
        timing_edges_.reserve(num_pins + 1);   //Lower bound
        for (PinId pin : pins) {
            VTR_ASSERT_SAFE(size_t(pin) == pin_first_edge_.size());
            pin_first_edge_.push_back(timing_edges_.size());
            for (const AtomPinId atom_pin : pin_atom_pins(pin)) {
                tatum::EdgeId tedge = atom_pin_to_timing_edge(*timing_info_->timing_graph(), atom_nlist, atom_lookup, atom_pin);

                if (!tedge) {
                    continue;
                }

                timing_edges_.push_back(tedge);
            }
        }

        //Sentinels
        timing_edges_.push_back(tatum::EdgeId::INVALID());
        pin_first_edge_.push_back(timing_edges_.size());

        VTR_ASSERT(pin_first_edge_.size() == num_pins + 1);
    }

    /** Invalidates all timing edges associated with the connection driving the specified pin.
     * Is concurrently safe. */
    void invalidate_connection(PinId pin) override {
        if (invalidated_pins_.count(pin)) return; //Already invalidated

        for (tatum::EdgeId edge : pin_timing_edges_(pin)) {
            timing_info_->invalidate_delay(edge);
        }

        invalidated_pins_.insert(pin);
    }

    /** Resets invalidation state for this class
     * Not concurrently safe! */
    void reset() override {
        invalidated_pins_.clear();
    }

  private:
    typedef vtr::Range<const tatum::EdgeId*> tedge_range;

    /// @brief Returns the set of timing edges associated with the specified pin
    tedge_range pin_timing_edges_(PinId pin) const {
        size_t pin_index = size_t(pin);
        return vtr::make_range(&timing_edges_[pin_first_edge_[pin_index]],
                               &timing_edges_[pin_first_edge_[pin_index + 1]]);
    }

  private:
    tatum::EdgeId atom_pin_to_timing_edge(const tatum::TimingGraph& timing_graph,
                                          const AtomNetlist& atom_nlist,
                                          const AtomLookup& atom_lookup,
                                          const AtomPinId atom_pin) {
        tatum::NodeId pin_tnode = atom_lookup.atom_pin_tnode(atom_pin);
        VTR_ASSERT_SAFE(pin_tnode);

        AtomNetId atom_net = atom_nlist.pin_net(atom_pin);
        VTR_ASSERT_SAFE(atom_net);

        AtomPinId atom_net_driver = atom_nlist.net_driver(atom_net);
        VTR_ASSERT_SAFE(atom_net_driver);

        tatum::NodeId driver_tnode = atom_lookup.atom_pin_tnode(atom_net_driver);
        VTR_ASSERT_SAFE(driver_tnode);

        //Find and invalidate the incoming timing edge corresponding
        //to the connection between the net driver and sink pin
        for (tatum::EdgeId edge : timing_graph.node_in_edges(pin_tnode)) {
            if (timing_graph.edge_src_node(edge) == driver_tnode) {
                //The edge corresponding to this atom pin
                return edge;
            }
        }
        return tatum::EdgeId::INVALID(); //None found
    }

  private:
    std::shared_ptr<TimingInfo> timing_info_;
    std::vector<int> pin_first_edge_; //Indices into timing_edges corresponding
    std::vector<tatum::EdgeId> timing_edges_;

    /** Cache for invalidated pins. Use concurrent set when TBB is turned on, since the
     * invalidator may be shared between threads */
#ifdef VPR_USE_TBB
    tbb::concurrent_unordered_set<PinId> invalidated_pins_;
#else
    vtr::vec_id_set<PinId> invalidated_pins_;
#endif
};

/** NetPinTimingInvalidator is only a rube goldberg machine when incremental timing analysis
 * is disabled, since timing_info->invalidate_delay does nothing. Use this class when incremental
 * STA is disabled. */
template<typename PinId>
class NoopNetPinTimingInvalidator : public NetPinTimingInvalidator<PinId> {
  public:
    void invalidate_connection(PinId /* pin */) override {
    }

    void reset() override {
    }
};

/** Make a ClusterPinTimingInvalidator for the pins of the clustered netlist depending on update_type.
 * Will return a NoopInvalidator if it's not INCREMENTAL. */
inline std::unique_ptr<ClusterPinTimingInvalidator> make_net_pin_timing_invalidator(
    e_timing_update_type update_type,
    const ClusteredNetlist& clb_nlist,
    const ClusteredPinAtomPinsLookup& clb_atom_pin_lookup,
    const AtomNetlist& atom_nlist,
    const AtomLookup& atom_lookup,
    const std::shared_ptr<TimingInfo>& timing_info) {
    if (update_type == e_timing_update_type::FULL || update_type == e_timing_update_type::AUTO) {
        return std::make_unique<NoopNetPinTimingInvalidator<ClusterPinId>>();
    } else {
        VTR_ASSERT(update_type == e_timing_update_type::INCREMENTAL);

        // A pin of the clustered netlist is connected to the atom pins given by the lookup
        auto pin_atom_pins = [&](ClusterPinId pin) {
            return clb_atom_pin_lookup.connected_atom_pins(pin);
        };
        return std::make_unique<IncrNetPinTimingInvalidator<ClusterPinId>>(clb_nlist.pins(), pin_atom_pins,
                                                                           atom_nlist, atom_lookup, timing_info);
    }
}

/** Make a RoutingPinTimingInvalidator for the pins of a routing netlist depending on update_type.
 * Will return a NoopInvalidator if it's not INCREMENTAL. */
inline std::unique_ptr<RoutingPinTimingInvalidator> make_net_pin_timing_invalidator(
    e_timing_update_type update_type,
    const RoutingNetlist& net_list,
    const ClusteredPinAtomPinsLookup& clb_atom_pin_lookup,
    const AtomNetlist& atom_nlist,
    const AtomLookup& atom_lookup,
    const std::shared_ptr<TimingInfo>& timing_info) {
    if (update_type == e_timing_update_type::FULL || update_type == e_timing_update_type::AUTO) {
        return std::make_unique<NoopNetPinTimingInvalidator<RoutingPinId>>();
    } else {
        VTR_ASSERT(update_type == e_timing_update_type::INCREMENTAL);

        if (net_list.is_flat()) {
            // A pin of a flat routing netlist is an atom pin
            auto pin_atom_pins = [&](RoutingPinId pin) {
                return std::array<AtomPinId, 1>{net_list.atom_pin(pin)};
            };
            return std::make_unique<IncrNetPinTimingInvalidator<RoutingPinId>>(net_list.pins(), pin_atom_pins,
                                                                               atom_nlist, atom_lookup, timing_info);
        } else {
            // A pin of a non-flat routing netlist is a pin of the clustered netlist
            auto pin_atom_pins = [&](RoutingPinId pin) {
                return clb_atom_pin_lookup.connected_atom_pins(net_list.cluster_pin(pin));
            };
            return std::make_unique<IncrNetPinTimingInvalidator<RoutingPinId>>(net_list.pins(), pin_atom_pins,
                                                                               atom_nlist, atom_lookup, timing_info);
        }
    }
}

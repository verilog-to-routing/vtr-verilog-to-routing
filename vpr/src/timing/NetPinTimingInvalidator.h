#pragma once

#include <array>

#include "clustered_netlist_utils.h"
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
 * timing updates. It should really be templated to not pay the cost for vtable lookups, but this is the
 * best approach without putting a template on every function which uses this machine.
 *
 * An invalidator is built either for the pins of the clustered netlist (placement) or for the pins of a
 * routing netlist (routing). The pins passed to it must be pins of the netlist it was built for. */
class NetPinTimingInvalidator {
  public:
    typedef vtr::Range<const tatum::EdgeId*> tedge_range;
    virtual ~NetPinTimingInvalidator() = default;

    /** Invalidates all timing edges associated with the connection driving the specified pin of the
     * clustered netlist. Only valid for an invalidator built for the clustered netlist. */
    void invalidate_connection(ClusterPinId pin) { invalidate_pin_connection_(size_t(pin)); }

    /** Invalidates all timing edges associated with the connection driving the specified pin of the
     * routing netlist. Only valid for an invalidator built for that routing netlist. */
    void invalidate_connection(RoutingPinId pin) { invalidate_pin_connection_(size_t(pin)); }

    virtual void reset() = 0;

  protected:
    /** Invalidates all timing edges associated with the connection driving a pin. The pin is given by its
     * index (the value of its ID) in the netlist the invalidator was built for. */
    virtual void invalidate_pin_connection_(size_t pin_index) = 0;
};

//Helper class for iterating through the timing edges associated with a particular
//pin (of the clustered netlist or of a routing netlist), and invalidating them.
//
//For efficiency, it pre-calculates and stores the mapping from the pins -> tatum::EdgeIds,
//and tracks whether a particular pin has been already invalidated (to avoid the expense
//of invalidating it multiple times)
class IncrNetPinTimingInvalidator : public NetPinTimingInvalidator {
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
        for (auto pin : pins) {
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

    /** Resets invalidation state for this class
     * Not concurrently safe! */
    void reset() {
        invalidated_pins_.clear();
    }

  private:
    /// @brief Returns the set of timing edges associated with the specified pin
    tedge_range pin_timing_edges_(size_t pin_index) const {
        return vtr::make_range(&timing_edges_[pin_first_edge_[pin_index]],
                               &timing_edges_[pin_first_edge_[pin_index + 1]]);
    }

    /** Invalidates all timing edges associated with the connection driving the specified pin.
     * Is concurrently safe. */
    void invalidate_pin_connection_(size_t pin_index) override {
        if (invalidated_pins_.count(pin_index)) return; //Already invalidated

        for (tatum::EdgeId edge : pin_timing_edges_(pin_index)) {
            timing_info_->invalidate_delay(edge);
        }

        invalidated_pins_.insert(pin_index);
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
    tbb::concurrent_unordered_set<size_t> invalidated_pins_;
#else
    vtr::vec_id_set<size_t> invalidated_pins_;
#endif
};

/** NetPinTimingInvalidator is only a rube goldberg machine when incremental timing analysis
 * is disabled, since timing_info->invalidate_delay does nothing. Use this class when incremental
 * STA is disabled. */
class NoopNetPinTimingInvalidator : public NetPinTimingInvalidator {
  public:
    void reset() {
    }

  private:
    void invalidate_pin_connection_(size_t /* pin_index */) override {
    }
};

/** Make a NetPinTimingInvalidator for the pins of the clustered netlist depending on update_type.
 * Will return a NoopInvalidator if it's not INCREMENTAL. */
inline std::unique_ptr<NetPinTimingInvalidator> make_net_pin_timing_invalidator(
    e_timing_update_type update_type,
    const ClusteredNetlist& clb_nlist,
    const ClusteredPinAtomPinsLookup& clb_atom_pin_lookup,
    const AtomNetlist& atom_nlist,
    const AtomLookup& atom_lookup,
    const std::shared_ptr<TimingInfo>& timing_info) {
    if (update_type == e_timing_update_type::FULL || update_type == e_timing_update_type::AUTO) {
        return std::make_unique<NoopNetPinTimingInvalidator>();
    } else {
        VTR_ASSERT(update_type == e_timing_update_type::INCREMENTAL);

        // A pin of the clustered netlist is connected to the atom pins given by the lookup
        auto pin_atom_pins = [&](ClusterPinId pin) {
            return clb_atom_pin_lookup.connected_atom_pins(pin);
        };
        return std::make_unique<IncrNetPinTimingInvalidator>(clb_nlist.pins(), pin_atom_pins,
                                                             atom_nlist, atom_lookup, timing_info);
    }
}

/** Make a NetPinTimingInvalidator for the pins of a routing netlist depending on update_type.
 * Will return a NoopInvalidator if it's not INCREMENTAL. */
inline std::unique_ptr<NetPinTimingInvalidator> make_net_pin_timing_invalidator(
    e_timing_update_type update_type,
    const RoutingNetlist& net_list,
    const ClusteredPinAtomPinsLookup& clb_atom_pin_lookup,
    const AtomNetlist& atom_nlist,
    const AtomLookup& atom_lookup,
    const std::shared_ptr<TimingInfo>& timing_info) {
    if (update_type == e_timing_update_type::FULL || update_type == e_timing_update_type::AUTO) {
        return std::make_unique<NoopNetPinTimingInvalidator>();
    } else {
        VTR_ASSERT(update_type == e_timing_update_type::INCREMENTAL);

        if (net_list.is_flat()) {
            // A pin of a flat routing netlist is an atom pin
            auto pin_atom_pins = [&](RoutingPinId pin) {
                return std::array<AtomPinId, 1>{net_list.atom_pin(pin)};
            };
            return std::make_unique<IncrNetPinTimingInvalidator>(net_list.pins(), pin_atom_pins,
                                                                 atom_nlist, atom_lookup, timing_info);
        } else {
            // A pin of a non-flat routing netlist is a pin of the clustered netlist
            auto pin_atom_pins = [&](RoutingPinId pin) {
                return clb_atom_pin_lookup.connected_atom_pins(net_list.cluster_pin(pin));
            };
            return std::make_unique<IncrNetPinTimingInvalidator>(net_list.pins(), pin_atom_pins,
                                                                 atom_nlist, atom_lookup, timing_info);
        }
    }
}

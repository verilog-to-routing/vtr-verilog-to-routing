#pragma once

enum e_base_cost_type {
    DELAY_NORMALIZED,
    DELAY_NORMALIZED_LENGTH,
    DELAY_NORMALIZED_FREQUENCY,
    DELAY_NORMALIZED_LENGTH_FREQUENCY,
    DELAY_NORMALIZED_LENGTH_BOUNDED,
    DEMAND_ONLY,
    DEMAND_ONLY_NORMALIZED_LENGTH
};

///@brief Index of the SOURCE, SINK, OPIN, IPIN, etc. member of device_ctx.rr_indexed_data.
/// Every index below CHANX_COST_INDEX_START belongs to a kind of node that is not a wire;
/// the wire segment types start at CHANX_COST_INDEX_START.
enum e_cost_indices {
    SOURCE_COST_INDEX = 0,
    SINK_COST_INDEX,
    MUX_COST_INDEX, ///< MUX node of a static color
    OPIN_COST_INDEX,
    IPIN_COST_INDEX,
    MP_LINK_COST_INDEX,     ///< Message-passing link nodes: one hop of a message (see rr_graph_mp.h)
    MP_ENDPOINT_COST_INDEX, ///< Message-passing INJ and EJ nodes: half of the fixed cost of a message each
    CHANX_COST_INDEX_START
};

#include "catch2/catch_test_macros.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

#include "router_lookahead_map.h"

#ifdef VTR_ENABLE_CAPNPROTO
#include "capnp/serialize.h"
#include "map_lookahead.capnp.h"
#include "ndmatrix_serdes.h"
#include "serdes_utils.h"
#endif

extern t_wire_cost_map f_wire_cost_map;

namespace {

#ifdef VTR_ENABLE_CAPNPROTO
static constexpr const char kMapLookaheadBin[] = "test_map_lookahead.bin";
static constexpr const char kLegacyMapLookaheadBin[] = "test_map_lookahead_legacy6d.bin";

TEST_CASE("round_trip_map_lookahead", "[vpr]") {
    constexpr size_t num_layers = 2;
    const std::vector<util::t_wire_cost_slice> kSlices = {
        {e_rr_type::CHANX, 0, RRIndexedDataId::INVALID()},
        {e_rr_type::CHANX, 3, RRIndexedDataId::INVALID()},
        {e_rr_type::CHANY, 1, RRIndexedDataId::INVALID()},
        {e_rr_type::CHANY, 4, RRIndexedDataId::INVALID()},
        {e_rr_type::CHANZ, 2, RRIndexedDataId::INVALID()},
    };
    constexpr std::array<size_t, 5> kDim({num_layers, num_layers, 5, 15, 16});

    get_wire_cost_slice_map().build_from_slices(kSlices);
    f_wire_cost_map.resize(kDim);
    for (size_t from_layer = 0; from_layer < kDim[0]; ++from_layer) {
        for (size_t to_layer = 0; to_layer < kDim[1]; ++to_layer) {
            for (size_t s = 0; s < kDim[2]; ++s) {
                for (size_t x = 0; x < kDim[3]; ++x) {
                    for (size_t y = 0; y < kDim[4]; ++y) {
                        const float base = static_cast<float>((from_layer + 1) * (to_layer + 2) * (x + 1) * (y + 1) * (s + 1));
                        f_wire_cost_map[from_layer][to_layer][s][x][y].delay = base;
                        f_wire_cost_map[from_layer][to_layer][s][x][y].congestion = 2.f * base;
                    }
                }
            }
        }
    }

    write_router_lookahead(kMapLookaheadBin);

    get_wire_cost_slice_map().clear();
    f_wire_cost_map.resize({0, 0, 0, 0, 0});

    read_router_lookahead(kMapLookaheadBin);
    std::remove(kMapLookaheadBin);

    for (size_t i = 0; i < kDim.size(); ++i) {
        REQUIRE(f_wire_cost_map.dim_size(i) == kDim[i]);
    }
    REQUIRE(get_wire_cost_slice_map().num_slices() == kSlices.size());
    for (size_t s = 0; s < kSlices.size(); ++s) {
        REQUIRE(get_wire_cost_slice_map().slices()[s].chan_type == kSlices[s].chan_type);
        REQUIRE(get_wire_cost_slice_map().slices()[s].seg_index == kSlices[s].seg_index);
    }

    for (size_t from_layer = 0; from_layer < kDim[0]; ++from_layer) {
        for (size_t to_layer = 0; to_layer < kDim[1]; ++to_layer) {
            for (size_t s = 0; s < kDim[2]; ++s) {
                for (size_t x = 0; x < kDim[3]; ++x) {
                    for (size_t y = 0; y < kDim[4]; ++y) {
                        const float base = static_cast<float>((from_layer + 1) * (to_layer + 2) * (x + 1) * (y + 1) * (s + 1));
                        REQUIRE(f_wire_cost_map[from_layer][to_layer][s][x][y].delay == base);
                        REQUIRE(f_wire_cost_map[from_layer][to_layer][s][x][y].congestion == 2.f * base);

                        const util::Cost_Entry entry = get_wire_cost_entry(kSlices[s].chan_type,
                                                                           kSlices[s].seg_index,
                                                                           static_cast<int>(from_layer),
                                                                           static_cast<int>(x),
                                                                           static_cast<int>(y),
                                                                           static_cast<int>(to_layer));
                        REQUIRE(entry.delay == base);
                        REQUIRE(entry.congestion == 2.f * base);
                    }
                }
            }
        }
    }

    // Inactive (chan_type, seg_index) pairs must not be present.
    REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANX, 1, 0, 0, 0, 0).valid());
    REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANY, 0, 0, 0, 0, 0).valid());
    REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANZ, 0, 0, 0, 0, 0).valid());

    get_wire_cost_slice_map().clear();
    f_wire_cost_map.resize({0, 0, 0, 0, 0});
}

TEST_CASE("read_legacy_6d_map_lookahead_compacts_inactive_slices", "[vpr]") {
    constexpr std::array<size_t, 6> kLegacyDim({1, 1, 2, 3, 4, 5});
    vtr::NdMatrix<util::Cost_Entry, 6> legacy_map(kLegacyDim);

    // Populate only (CHANX, seg=0), (CHANX, seg=2), and (CHANY, seg=1); leave the remaining 3 slices NaN.
    auto populate_slice = [&](size_t chan, size_t seg, float scale) {
        for (size_t x = 0; x < kLegacyDim[4]; ++x) {
            for (size_t y = 0; y < kLegacyDim[5]; ++y) {
                legacy_map[0][0][chan][seg][x][y] = util::Cost_Entry(scale * (x + 1), scale * (y + 2));
            }
        }
    };
    populate_slice(0, 0, 1.5f);
    populate_slice(0, 2, 3.0f);
    populate_slice(1, 1, 4.5f);

    {
        ::capnp::MallocMessageBuilder builder;
        auto map = builder.initRoot<VprMapLookahead>();
        auto cost_map = map.initCostMap();
        FromNdMatrix<6, VprMapCostEntry, util::Cost_Entry>(
            &cost_map,
            legacy_map,
            [](VprMapCostEntry::Builder* out, const util::Cost_Entry& in) {
                out->setDelay(in.delay);
                out->setCongestion(in.congestion);
            });
        writeMessageToFile(kLegacyMapLookaheadBin, &builder);
    }

    get_wire_cost_slice_map().clear();
    f_wire_cost_map.resize({0, 0, 0, 0, 0});
    read_router_lookahead(kLegacyMapLookaheadBin);
    std::remove(kLegacyMapLookaheadBin);

    REQUIRE(f_wire_cost_map.dim_size(0) == 1);
    REQUIRE(f_wire_cost_map.dim_size(1) == 1);
    REQUIRE(f_wire_cost_map.dim_size(2) == 3);
    REQUIRE(f_wire_cost_map.dim_size(3) == 4);
    REQUIRE(f_wire_cost_map.dim_size(4) == 5);
    REQUIRE(get_wire_cost_slice_map().num_slices() == 3);

    for (size_t x = 0; x < 4; ++x) {
        for (size_t y = 0; y < 5; ++y) {
            const util::Cost_Entry c0 = get_wire_cost_entry(e_rr_type::CHANX, 0, 0, (int)x, (int)y, 0);
            const util::Cost_Entry c1 = get_wire_cost_entry(e_rr_type::CHANX, 2, 0, (int)x, (int)y, 0);
            const util::Cost_Entry c2 = get_wire_cost_entry(e_rr_type::CHANY, 1, 0, (int)x, (int)y, 0);
            REQUIRE(c0.delay == 1.5f * (x + 1));
            REQUIRE(c0.congestion == 1.5f * (y + 2));
            REQUIRE(c1.delay == 3.0f * (x + 1));
            REQUIRE(c1.congestion == 3.0f * (y + 2));
            REQUIRE(c2.delay == 4.5f * (x + 1));
            REQUIRE(c2.congestion == 4.5f * (y + 2));
        }
    }
    REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANX, 1, 0, 0, 0, 0).valid());
    REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANY, 0, 0, 0, 0, 0).valid());
    REQUIRE_FALSE(get_wire_cost_entry(e_rr_type::CHANY, 2, 0, 0, 0, 0).valid());

    get_wire_cost_slice_map().clear();
    f_wire_cost_map.resize({0, 0, 0, 0, 0});
}

#endif

} // namespace

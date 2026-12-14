#include "metadata_storage.h"

#include <algorithm>
#include <utility>

#include "vtr_assert.h"

template<typename LookupKey>
MetadataStorage<LookupKey>::MetadataStorage() = default;

template<typename LookupKey>
MetadataStorage<LookupKey>::~MetadataStorage() = default;

template<typename LookupKey>
MetadataStorage<LookupKey>::MetadataStorage(const MetadataStorage&) = default;

template<typename LookupKey>
MetadataStorage<LookupKey>& MetadataStorage<LookupKey>::operator=(const MetadataStorage&) = default;

template<typename LookupKey>
void MetadataStorage<LookupKey>::reserve(size_t s) {
    VTR_ASSERT(map_.empty());
    data_.reserve(s);
}

template<typename LookupKey>
void MetadataStorage<LookupKey>::add_metadata(const LookupKey& lookup_key, vtr::interned_string meta_key, vtr::interned_string meta_value) {
    // Can only add metadata prior to building the map.
    VTR_ASSERT(map_.empty());
    data_.push_back(std::make_tuple(lookup_key, meta_key, meta_value));
}

template<typename LookupKey>
void MetadataStorage<LookupKey>::remap_keys(std::function<LookupKey(LookupKey)> key_map) {
    if (map_.empty()) {
        for (auto& entry : data_) {
            std::get<0>(entry) = key_map(std::get<0>(entry));
        }
    } else {
        VTR_ASSERT(data_.empty());
        for (auto& dict : map_) {
            for (auto& entry : dict.second) {
                for (auto& value : entry.second) {
                    data_.push_back(std::make_tuple(key_map(dict.first), entry.first, value.as_string()));
                }
            }
        }
        map_.clear();
        build_map();
    }
}

template<typename LookupKey>
typename vtr::flat_map<LookupKey, t_metadata_dict>::const_iterator MetadataStorage<LookupKey>::find(const LookupKey& lookup_key) const {
    check_for_map();

    return map_.find(lookup_key);
}

template<typename LookupKey>
void MetadataStorage<LookupKey>::clear() {
    data_.clear();
    map_.clear();
}

template<typename LookupKey>
size_t MetadataStorage<LookupKey>::size() const {
    check_for_map();
    return map_.size();
}

template<typename LookupKey>
typename vtr::flat_map<LookupKey, t_metadata_dict>::const_iterator MetadataStorage<LookupKey>::begin() const {
    check_for_map();
    return map_.begin();
}

template<typename LookupKey>
typename vtr::flat_map<LookupKey, t_metadata_dict>::const_iterator MetadataStorage<LookupKey>::end() const {
    check_for_map();
    return map_.end();
}

template<typename LookupKey>
void MetadataStorage<LookupKey>::check_for_map() const {
    if (map_.empty() && !data_.empty()) {
        build_map();
    }
}

template<typename LookupKey>
void MetadataStorage<LookupKey>::build_map() const {
    VTR_ASSERT(!data_.empty());
    VTR_ASSERT(map_.empty());

    std::sort(data_.begin(), data_.end(), [](const std::tuple<LookupKey, vtr::interned_string, vtr::interned_string>& lhs, const std::tuple<LookupKey, vtr::interned_string, vtr::interned_string>& rhs) {
        return std::get<0>(lhs) < std::get<0>(rhs);
    });

    std::vector<typename vtr::flat_map<LookupKey, t_metadata_dict>::value_type> storage;
    storage.push_back(std::make_pair(std::get<0>(data_[0]), t_metadata_dict()));
    for (const auto& value : data_) {
        if (storage.back().first != std::get<0>(value)) {
            storage.push_back(std::make_pair(std::get<0>(value), t_metadata_dict()));
        }

        storage.back().second.add(std::get<1>(value), std::get<2>(value));
    }

    map_.assign_sorted(std::move(storage));

    data_.clear();
    data_.shrink_to_fit();
}

template class MetadataStorage<int>;
template class MetadataStorage<std::tuple<int, int, short>>;

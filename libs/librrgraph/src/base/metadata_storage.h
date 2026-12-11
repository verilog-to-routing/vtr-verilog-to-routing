#pragma once

#include <functional>
#include <tuple>
#include <vector>

#include "physical_types.h"
#include "vtr_flat_map.h"
#include "vtr_string_interning.h"

/**
 * MetadataStorage is a two phase data structure.  In the first phase,
 * metadata is added cheaply by simply pushing onto a vector.  This is
 * unsuitable for lookup, but is fast, and because strings are interned, not
 * too expensive memory wise.
 *
 * The second phase occurs after all data has been inserted.  When/if a lookup
 * is needed, the vector is sorted and the final metadata lookup is generated.
 * In the event that the lookup is never needed, this saves the time spent
 * building the lookup, and reduces the number of outstanding memory
 * allocations dramatically.
 */
template<typename LookupKey>
class MetadataStorage {
  public:
    MetadataStorage();
    ~MetadataStorage();
    MetadataStorage(const MetadataStorage&);
    MetadataStorage& operator=(const MetadataStorage&);

    void reserve(size_t s);
    void add_metadata(const LookupKey& lookup_key, vtr::interned_string meta_key, vtr::interned_string meta_value);

    // Use the given mapping function to change the keys
    void remap_keys(std::function<LookupKey(LookupKey)> key_map);

    typename vtr::flat_map<LookupKey, t_metadata_dict>::const_iterator find(const LookupKey& lookup_key) const;

    void clear();

    size_t size() const;

    typename vtr::flat_map<LookupKey, t_metadata_dict>::const_iterator begin() const;

    typename vtr::flat_map<LookupKey, t_metadata_dict>::const_iterator end() const;

  private:
    // Check to see if the map has been built yet, builds it if it hasn't been
    // built.
    void check_for_map() const;

    // Constructs the metadata lookup map from the flat data.
    void build_map() const;

    mutable std::vector<std::tuple<LookupKey, vtr::interned_string, vtr::interned_string>> data_;
    mutable vtr::flat_map<LookupKey, t_metadata_dict> map_;
};

// All member functions are defined and explicitly instantiated in metadata_storage.cpp. This keeps the (expensive to
// compile) sorting and container code out of every file which includes the RR graph.
extern template class MetadataStorage<int>;
extern template class MetadataStorage<std::tuple<int, int, short>>;

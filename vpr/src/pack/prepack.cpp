/*
 * Prepacking: Group together technology-mapped netlist blocks before packing.
 * This gives hints to the packer on what groups of blocks to keep together during packing.
 * Primary purpose:
 *    1) "Forced" packs (eg LUT+FF pair)
 *    2) Carry-chains
 * Duties: Find pack patterns in architecture, find pack patterns in netlist.
 *
 * Author: Jason Luu
 * March 12, 2012
 */

#include "prepack.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "atom_netlist.h"
#include "echo_files.h"
#include "logic_types.h"
#include "physical_types.h"
#include "user_relative_macros.h"
#include "vpr_error.h"
#include "vpr_types.h"
#include "vpr_utils.h"
#include "vtr_assert.h"
#include "vtr_range.h"
#include "vtr_time.h"
#include "vtr_util.h"
#include "vtr_vector.h"

/*****************************************/
/*Local Function Declaration			 */
/*****************************************/
static std::vector<t_pack_patterns> alloc_and_load_pack_patterns(const std::vector<t_logical_block_type>& logical_block_types);

static void free_list_of_pack_patterns(std::vector<t_pack_patterns>& list_of_pack_patterns);

static void free_pack_pattern(t_pack_patterns* pack_pattern);

static void discover_pattern_names_in_pb_graph_node(t_pb_graph_node* pb_graph_node,
                                                    std::unordered_map<std::string, int>& pattern_names,
                                                    std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*>& last_added_pattern_block);

static void forward_infer_pattern(t_pb_graph_pin* pb_graph_pin);

static void backward_infer_pattern(t_pb_graph_pin* pb_graph_pin);

static std::vector<t_pack_patterns> alloc_and_init_pattern_list_from_hash(const std::unordered_map<std::string, int>& pattern_names);

static t_pb_graph_edge* find_expansion_edge_of_pattern(const int pattern_index,
                                                       const t_pb_graph_node* pb_graph_node);

static t_pb_graph_edge* find_expansion_edge_of_pattern_in_node(const int pattern_index,
                                                               const t_pb_graph_node* pb_graph_node);

static void forward_expand_pack_pattern_from_edge(const t_pb_graph_edge* expansion_edge,
                                                  t_pack_patterns& packing_pattern,
                                                  int* L_num_blocks,
                                                  const bool make_root_of_chain,
                                                  std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*>& last_added_pattern_block);

static void backward_expand_pack_pattern_from_edge(const t_pb_graph_edge* expansion_edge,
                                                   t_pack_patterns& packing_pattern,
                                                   t_pb_graph_pin* destination_pin,
                                                   t_pack_pattern_block* destination_block,
                                                   int* L_num_blocks,
                                                   std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*>& last_added_pattern_block,
                                                   bool path_allow_multi_fanout);

/**
 * Returns true if this edge's annotation for the given pack pattern is marked
 * allow_multi_fanout in the architecture file.
 */
static bool edge_allows_multi_fanout(const t_pb_graph_edge* edge, int pattern_index);

static int compare_pack_pattern(const t_pack_patterns* pattern_a, const t_pack_patterns* pattern_b);

static void free_pack_pattern_block(t_pack_pattern_block* pattern_block, t_pack_pattern_block** pattern_block_list);

static bool try_expand_molecule(t_pack_molecule& molecule,
                                const AtomBlockId blk_id,
                                const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                const AtomNetlist& atom_nlist,
                                const UserRelativeMacros& relative_macros);

static void print_pack_molecules(const char* fname,
                                 const std::vector<t_pack_patterns>& list_of_pack_patterns,
                                 const int num_pack_patterns,
                                 const vtr::vector_map<PackMoleculeId, t_pack_molecule>& pack_molecules,
                                 const AtomNetlist& atom_nlist);

static t_pb_graph_node* get_expected_lowest_cost_primitive_for_atom_block_in_pb_graph_node(const AtomBlockId blk_id, t_pb_graph_node* curr_pb_graph_node, float* cost);

static AtomBlockId find_new_root_atom_for_chain(const AtomBlockId blk_id,
                                                const t_pack_patterns* list_of_pack_patterns,
                                                const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                                const AtomNetlist& atom_nlist);

static std::vector<t_pb_graph_pin*> find_end_of_path(t_pb_graph_pin* input_pin, int pattern_index);

static void expand_search(const t_pb_graph_pin* input_pin, std::queue<t_pb_graph_pin*>& pins_queue, const int pattern_index);

static void find_all_equivalent_chains(t_pack_patterns* chain_pattern, const t_pb_graph_node* root_block);

static void update_chain_root_pins(t_pack_patterns* chain_pattern,
                                   const std::vector<t_pb_graph_pin*>& chain_input_pins);

/**
 * @brief Get all primitive pins connected to the given cluster input pin
 * 
 * @param cluster_input_pin Cluster input pin to get connected primitive pins from
 * @param pattern_blocks Set of pb_types in the pack pattern. Pins on the blocks in this set will 
 * be added to the connected_primitive_pins vector
 * @param connected_primitive_pins Vector to store connected primitive pins
 */
static void get_all_connected_primitive_pins(const t_pb_graph_pin* cluster_input_pin,
                                             const std::unordered_set<const t_pb_type*>& pattern_blocks,
                                             std::vector<t_pb_graph_pin*>& connected_primitive_pins);

static void init_molecule_chain_info(const AtomBlockId blk_id,
                                     t_pack_molecule& molecule,
                                     const vtr::vector_map<PackMoleculeId, t_pack_molecule>& pack_molecules,
                                     const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                     vtr::vector<MoleculeChainId, t_chain_info>& chain_info,
                                     const AtomNetlist& atom_nlist);

static AtomBlockId get_sink_block(const AtomBlockId block_id,
                                  const t_pack_pattern_connections& connections,
                                  const AtomNetlist& atom_nlist);

static AtomBlockId get_driving_block(const AtomBlockId block_id,
                                     const t_pack_pattern_connections& connections,
                                     const AtomNetlist& atom_nlist);

/**
 * @brief Get an unordered set of all pb_types in the given pack pattern
 *
 * @param pack_pattern Pack pattern to get pb_types from
 * @return std::unordered_set<const t_pb_type*> Set of pb_types in the pack pattern
 */
static std::unordered_set<const t_pb_type*> get_pattern_blocks(const t_pack_patterns& pack_pattern);

/**
 * @brief Verify loaded pack patterns.
 *
 * Checks that the pattern has a valid root block and that all blocks in the
 * pattern form a single connected graph reachable from the root block.
 *
 * @param pack_pattern Pack pattern to verify.
 */
static void verify_pack_pattern(const t_pack_patterns& pack_pattern);

static void print_chain_starting_points(t_pack_patterns* chain_pattern);

/**
 * @brief Primitives and pins used to check whether pack patterns can be combined.
 *
 * A footprint starts with one architecture pattern. Combining two footprints
 * takes the union of their primitives and pins and keeps both lists of members.
 */
struct t_pack_pattern_footprint {
    std::vector<int> members;                    ///< Original pattern indices, sorted to give each combination a consistent name.
    std::set<const t_pb_graph_node*> primitives; ///< Primitives in the pattern instances built by the loader.
    std::set<const t_pb_graph_pin*> pins;        ///< Pins on annotated edges in enabled block types, plus primitive connection endpoints.
};

/**
 * @brief Collects the primitives and pins used by a pack pattern.
 *
 * The primitives come from the first instance built by the pattern loader.
 * The pins include both the endpoints of that instance's connections and the
 * annotated edge pins in every block type with combine_pack_patterns enabled.
 *
 * @param pack_pattern A pack pattern built by alloc_and_load_pack_patterns.
 * @param pattern_edges Edges annotated with this pattern in enabled block types.
 */
static t_pack_pattern_footprint get_pack_pattern_footprint(const t_pack_patterns& pack_pattern,
                                                           const std::vector<t_pb_graph_edge*>& pattern_edges);

/**
 * @brief Returns true if the two sets have an element in common.
 */
template<typename T>
static bool have_common_element(const std::set<T>& set_a, const std::set<T>& set_b);

/**
 * @brief Checks whether two footprints share a primitive without sharing pins
 *        or requiring different modes of the same pb.
 */
static bool can_combine_pack_patterns(const t_pack_pattern_footprint& footprint_a,
                                      const t_pack_pattern_footprint& footprint_b);

/**
 * @brief Appends every valid combination of the input footprints.
 *
 * Newly added combinations are also considered, so the result includes groups
 * of more than two patterns. A combination is skipped if its pin set already
 * belongs to an input footprint or a previously added combination.
 *
 * @param footprints Original pattern footprints on entry; combinations are
 *                   appended without changing the original entries.
 */
static void add_footprint_combinations(std::vector<t_pack_pattern_footprint>& footprints);

/*****************************************/
/*Function Definitions					 */
/*****************************************/

/**
 * Find all packing patterns in architecture
 * [0..num_packing_patterns-1]
 *
 * Limitations: Currently assumes that forced pack nets must be single-fanout
 * as this covers all the reasonable architectures we wanted.
 * More complicated structures should probably be handled either downstream
 * (general packing) or upstream (in tech mapping).
 * If this limitation is too constraining, code is designed so that this limitation can be removed.
 */
static std::vector<t_pack_patterns> alloc_and_load_pack_patterns(const std::vector<t_logical_block_type>& logical_block_types) {
    int L_num_blocks;
    t_pb_graph_edge* expansion_edge;

    // Use this map to keep track of the last primitive from each pb_graph_node
    // that was added to a packing pattern.
    std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*> last_added_pattern_block;

    /* alloc and initialize array of packing patterns based on architecture complex blocks */
    std::unordered_map<std::string, int> pattern_names;
    for (const t_logical_block_type& type : logical_block_types) {
        if (type.pb_graph_head == nullptr)
            continue;
        for (t_pb_graph_node& pb_graph_node : type.pb_graph_head->subtree())
            discover_pattern_names_in_pb_graph_node(&pb_graph_node, pattern_names, last_added_pattern_block);
    }

    std::vector<t_pack_patterns> packing_patterns = alloc_and_init_pattern_list_from_hash(pattern_names);

    /* load packing patterns by traversing the edges to find edges belonging to pattern */
    for (size_t i = 0; i < pattern_names.size(); i++) {
        for (const t_logical_block_type& type : logical_block_types) {
            // find an edge that belongs to this pattern
            expansion_edge = find_expansion_edge_of_pattern(i, type.pb_graph_head);
            if (!expansion_edge) {
                continue;
            }

            L_num_blocks = 0;
            packing_patterns[i].base_cost = 0;
            // use the found expansion edge to build the pack pattern
            backward_expand_pack_pattern_from_edge(expansion_edge,
                                                   packing_patterns[i], nullptr, nullptr, &L_num_blocks,
                                                   last_added_pattern_block,
                                                   false);
            packing_patterns[i].num_blocks = L_num_blocks;

            /* Default settings: A section of a netlist must match all blocks in a pack
             * pattern before it can be made a molecule except for carry-chains.
             * For carry-chains, since carry-chains are typically quite flexible in terms
             * of size, it is optional whether or not an atom in a netlist matches any
             * particular block inside the chain */
            packing_patterns[i].is_block_optional.assign(L_num_blocks, false);
            for (int k = 0; k < L_num_blocks; k++) {
                VTR_ASSERT(packing_patterns[i].root_block != nullptr);
                if (packing_patterns[i].is_chain && packing_patterns[i].root_block->block_id != k) {
                    packing_patterns[i].is_block_optional[k] = true;
                }
            }

            // if this is a chain pattern (extends between complex blocks), check if there
            // are multiple equivalent chains with different starting and ending points
            if (packing_patterns[i].is_chain) {
                find_all_equivalent_chains(&packing_patterns[i], type.pb_graph_head);
            }

            // if pack pattern i is found to belong to current block type, go to next pack pattern
            break;
        }
    }

    for (const t_pack_patterns& pack_pattern : packing_patterns) {
        verify_pack_pattern(pack_pattern);
    }

    return packing_patterns;
}

/**
 * Locate all pattern names
 *				For cases where a pattern inference is "obvious", mark it as obvious.
 */
static void discover_pattern_names_in_pb_graph_node(t_pb_graph_node* pb_graph_node,
                                                    std::unordered_map<std::string, int>& pattern_names,
                                                    std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*>& last_added_pattern_block) {
    /* Iterate over all edges to discover if an edge in current physical block belongs to a pattern
     * If edge does, then record the name of the pattern in a hash table */

    last_added_pattern_block[pb_graph_node] = nullptr;

    for (int i = 0; i < pb_graph_node->num_input_ports; i++) {
        for (int j = 0; j < pb_graph_node->num_input_pins[i]; j++) {
            bool hasPattern = false;
            for (int k = 0; k < pb_graph_node->pins_by_input_port[i][j].num_output_edges; k++) {
                t_pb_graph_edge* output_edge = pb_graph_node->pins_by_input_port[i][j].output_edges[k];
                output_edge->pack_pattern_indices.resize(output_edge->num_pack_patterns);
                for (int m = 0; m < output_edge->num_pack_patterns; m++) {
                    hasPattern = true;
                    // insert the found pattern name to the hash table. If this pattern is inserted
                    // for the first time, then its index is the current size of the hash table
                    // otherwise the insert function will return an iterator of the previously
                    // inserted element with the index given to that pattern
                    const std::string& pattern_name = output_edge->pack_pattern_names[m];
                    int index = (pattern_names.insert({pattern_name, pattern_names.size()}).first)->second;
                    output_edge->pack_pattern_indices[m] = index;
                    // if this output edge belongs to a pack pattern. Expand forward starting from
                    // its output pin to check if you need to infer pattern for direct connections
                    forward_infer_pattern(output_edge->output_pin());
                }
            }
            // if the output edge to this pin is annotated with a pack pattern
            // trace the inputs to this pin and mark them to infer pattern
            // if they are direct connections (num_input_edges == 1)
            if (hasPattern) {
                backward_infer_pattern(&pb_graph_node->pins_by_input_port[i][j]);
            }
        }
    }

    for (int i = 0; i < pb_graph_node->num_output_ports; i++) {
        for (int j = 0; j < pb_graph_node->num_output_pins[i]; j++) {
            bool hasPattern = false;
            for (int k = 0; k < pb_graph_node->pins_by_output_port[i][j].num_output_edges; k++) {
                t_pb_graph_edge* output_edge = pb_graph_node->pins_by_output_port[i][j].output_edges[k];
                output_edge->pack_pattern_indices.resize(output_edge->num_pack_patterns);
                for (int m = 0; m < output_edge->num_pack_patterns; m++) {
                    hasPattern = true;
                    // insert the found pattern name to the hash table. If this pattern is inserted
                    // for the first time, then its index is the current size of the hash table
                    // otherwise the insert function will return an iterator of the previously
                    // inserted element with the index given to that pattern
                    const std::string& pattern_name = output_edge->pack_pattern_names[m];
                    int index = (pattern_names.insert({pattern_name, pattern_names.size()}).first)->second;
                    output_edge->pack_pattern_indices[m] = index;
                    // if this output edge belongs to a pack pattern. Expand forward starting from
                    // its output pin to check if you need to infer pattern for direct connections
                    forward_infer_pattern(output_edge->output_pin());
                }
            }
            // if the output edge to this pin is annotated with a pack pattern
            // trace the inputs to this pin and mark them to infer pattern
            // if they are direct connections (num_input_edges == 1)
            if (hasPattern) {
                backward_infer_pattern(&pb_graph_node->pins_by_output_port[i][j]);
            }
        }
    }

    for (int i = 0; i < pb_graph_node->num_clock_ports; i++) {
        for (int j = 0; j < pb_graph_node->num_clock_pins[i]; j++) {
            bool hasPattern = false;
            for (int k = 0; k < pb_graph_node->pins_by_clock_port[i][j].num_output_edges; k++) {
                t_pb_graph_edge* output_edge = pb_graph_node->pins_by_clock_port[i][j].output_edges[k];
                output_edge->pack_pattern_indices.resize(output_edge->num_pack_patterns);
                for (int m = 0; m < output_edge->num_pack_patterns; m++) {
                    hasPattern = true;
                    // insert the found pattern name to the hash table. If this pattern is inserted
                    // for the first time, then its index is the current size of the hash table
                    // otherwise the insert function will return an iterator of the previously
                    // inserted element with the index given to that pattern
                    const std::string& pattern_name = output_edge->pack_pattern_names[m];
                    int index = (pattern_names.insert({pattern_name, pattern_names.size()}).first)->second;
                    output_edge->pack_pattern_indices[m] = index;
                    // if this output edge belongs to a pack pattern. Expand forward starting from
                    // its output pin to check if you need to infer pattern for direct connections
                    forward_infer_pattern(output_edge->output_pin());
                }
            }
            // if the output edge to this pin is annotated with a pack pattern
            // trace the inputs to this pin and mark them to infer pattern
            // if they are direct connections (num_input_edges == 1)
            if (hasPattern) {
                backward_infer_pattern(&pb_graph_node->pins_by_clock_port[i][j]);
            }
        }
    }
}

/**
 * In obvious cases where a pattern edge has only one path to go, set that path to be inferred
 */
static void forward_infer_pattern(t_pb_graph_pin* pb_graph_pin) {
    if (pb_graph_pin->num_output_edges == 1 && pb_graph_pin->output_edges[0]->num_pack_patterns == 0 && pb_graph_pin->output_edges[0]->infer_pattern == false) {
        pb_graph_pin->output_edges[0]->infer_pattern = true;
        forward_infer_pattern(pb_graph_pin->output_edges[0]->output_pin());
    }
}
static void backward_infer_pattern(t_pb_graph_pin* pb_graph_pin) {
    if (pb_graph_pin->num_input_edges == 1 && pb_graph_pin->input_edges[0]->num_pack_patterns == 0 && pb_graph_pin->input_edges[0]->infer_pattern == false) {
        pb_graph_pin->input_edges[0]->infer_pattern = true;
        backward_infer_pattern(pb_graph_pin->input_edges[0]->input_pin());
    }
}

/**
 * Allocates memory for models and loads the name of the packing pattern
 * so that it can be identified and loaded with more complete information later
 */
static std::vector<t_pack_patterns> alloc_and_init_pattern_list_from_hash(const std::unordered_map<std::string, int>& pattern_names) {
    std::vector<t_pack_patterns> nlist(pattern_names.size());

    for (const std::pair<const std::string, int>& curr_pattern : pattern_names) {
        VTR_ASSERT(nlist[curr_pattern.second].name.empty());
        nlist[curr_pattern.second].name = curr_pattern.first;
        nlist[curr_pattern.second].root_block = nullptr;
        nlist[curr_pattern.second].is_chain = false;
        nlist[curr_pattern.second].index = curr_pattern.second;
    }

    return nlist;
}

static void free_list_of_pack_patterns(std::vector<t_pack_patterns>& list_of_pack_patterns) {
    for (size_t i = 0; i < list_of_pack_patterns.size(); i++) {
        free_pack_pattern(&list_of_pack_patterns[i]);
    }
}

static void free_pack_pattern(t_pack_patterns* pack_pattern) {
    if (pack_pattern) {
        int num_pack_pattern_blocks = pack_pattern->num_blocks;
        t_pack_pattern_block** pattern_block_list = new t_pack_pattern_block*[num_pack_pattern_blocks];
        for (int i = 0; i < num_pack_pattern_blocks; i++)
            pattern_block_list[i] = nullptr;

        free_pack_pattern_block(pack_pattern->root_block, pattern_block_list);
        for (int j = 0; j < num_pack_pattern_blocks; j++) {
            delete pattern_block_list[j];
        }
        delete[] pattern_block_list;
    }
}

/**
 * Locate first edge that belongs to pattern index
 */
static t_pb_graph_edge* find_expansion_edge_of_pattern(const int pattern_index,
                                                       const t_pb_graph_node* pb_graph_node) {
    if (pb_graph_node == nullptr) {
        return nullptr;
    }

    for (const t_pb_graph_node& node : pb_graph_node->subtree()) {
        if (t_pb_graph_edge* edge = find_expansion_edge_of_pattern_in_node(pattern_index, &node)) {
            return edge;
        }
    }
    return nullptr;
}

/**
 * Locate the first edge driven by a pin of pb_graph_node that belongs to pattern index
 */
static t_pb_graph_edge* find_expansion_edge_of_pattern_in_node(const int pattern_index,
                                                               const t_pb_graph_node* pb_graph_node) {
    int i, j, k, m;
    /* Iterate over all edges to discover if an edge in current physical block belongs to a pattern
     * If edge does, then return that edge
     */

    for (i = 0; i < pb_graph_node->num_input_ports; i++) {
        for (j = 0; j < pb_graph_node->num_input_pins[i]; j++) {
            t_pb_graph_pin& input_pin = pb_graph_node->pins_by_input_port[i][j];
            for (k = 0; k < input_pin.num_output_edges; k++) {
                for (m = 0; m < input_pin.output_edges[k]->num_pack_patterns; m++) {
                    if (input_pin.output_edges[k]->pack_pattern_indices[m] == pattern_index) {
                        return input_pin.output_edges[k];
                    }
                }
            }
        }
    }

    for (i = 0; i < pb_graph_node->num_output_ports; i++) {
        for (j = 0; j < pb_graph_node->num_output_pins[i]; j++) {
            t_pb_graph_pin& output_pin = pb_graph_node->pins_by_output_port[i][j];
            for (k = 0; k < output_pin.num_output_edges; k++) {
                for (m = 0; m < output_pin.output_edges[k]->num_pack_patterns; m++) {
                    if (output_pin.output_edges[k]->pack_pattern_indices[m] == pattern_index) {
                        return output_pin.output_edges[k];
                    }
                }
            }
        }
    }

    for (i = 0; i < pb_graph_node->num_clock_ports; i++) {
        for (j = 0; j < pb_graph_node->num_clock_pins[i]; j++) {
            t_pb_graph_pin& clock_pin = pb_graph_node->pins_by_clock_port[i][j];
            for (k = 0; k < clock_pin.num_output_edges; k++) {
                for (m = 0; m < clock_pin.output_edges[k]->num_pack_patterns; m++) {
                    if (clock_pin.output_edges[k]->pack_pattern_indices[m] == pattern_index) {
                        return clock_pin.output_edges[k];
                    }
                }
            }
        }
    }
    return nullptr;
}

/**
 *  This function expands forward from the given expansion_edge. If a primitive is found that
 *  belongs to the pack pattern we are searching for, create a pack pattern block of using
 *  this primitive to be added later to the pack pattern when creating the pack pattern
 *  connections in the backward_expand_pack_pattern_from_edge function.
 *
 *  expansion_edge: starting edge to expand forward from
 *  list_of_packing_patterns: list of packing patterns in the architecture
 *  curr_pattern_index: current packing pattern that we are building
 *  L_num_blocks: number of primitives found to belong to this pattern so far
 *  make_root_of_chain: flag indicating that the given expansion_edge is connected
 *                      to a primitive that is the root of this packing pattern
 *
 *  Convention: Pack pattern block connections are made on backward expansion only (to make
 *              future multi-fanout support easier) so this function will not update connections
 */
static void forward_expand_pack_pattern_from_edge(const t_pb_graph_edge* expansion_edge,
                                                  t_pack_patterns& packing_pattern,
                                                  int* L_num_blocks,
                                                  bool make_root_of_chain,
                                                  std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*>& last_added_pattern_block) {
    int i, j, k;
    int iport, ipin, iedge;
    bool found; /* Error checking, ensure only one fan-out for each pattern net */
    t_pack_pattern_block* destination_block = nullptr;
    t_pb_graph_node* destination_pb_graph_node = nullptr;
    int curr_pattern_index = packing_pattern.index;

    found = expansion_edge->infer_pattern;
    // if the pack pattern shouldn't be inferred check if the expansion
    // edge is annotated with the current pack pattern we are expanding
    for (i = 0; !found && i < expansion_edge->num_pack_patterns; i++) {
        if (expansion_edge->pack_pattern_indices[i] == curr_pattern_index) {
            found = true;
        }
    }
    // if this edge isn't annotated with the current pack pattern
    // no need to explore it
    if (!found) {
        return;
    }

    found = false;
    // expand forward from the pin this edge drives
    t_pb_graph_pin* out_pin = expansion_edge->output_pin();
    // check if expansion_edge parent node is a primitive (i.e num_nodes = 0)
    if (out_pin->is_primitive_pin()) {
        destination_pb_graph_node = out_pin->parent_node;

        // Keep track of the last primitive from this pb_graph_node that was added to a packing pattern.
        const t_pack_pattern_block* destination_pb_temp = last_added_pattern_block[destination_pb_graph_node];
        // if this pb_graph_node (primitive) is not added to the packing pattern already, add it and expand all its edges
        if (destination_pb_temp == nullptr || destination_pb_temp->pattern_index != curr_pattern_index) {
            // a primitive that belongs to this pack pattern is found: 1) create a new pattern block,
            // 2) assign an id to this pattern block, 3) increment the number of found blocks belonging to this
            // pattern and 4) expand all its edges to find the other primitives that belong to this pattern
            destination_block = new t_pack_pattern_block();
            packing_pattern.base_cost += compute_primitive_base_cost(destination_pb_graph_node);
            destination_block->block_id = *L_num_blocks;
            (*L_num_blocks)++;
            last_added_pattern_block[destination_pb_graph_node] = destination_block;
            destination_block->pattern_index = curr_pattern_index;
            destination_block->pb_type = destination_pb_graph_node->pb_type;

            // explore the inputs to this primitive
            for (iport = 0; iport < destination_pb_graph_node->num_input_ports; iport++) {
                for (ipin = 0; ipin < destination_pb_graph_node->num_input_pins[iport]; ipin++) {
                    for (iedge = 0; iedge < destination_pb_graph_node->pins_by_input_port[iport][ipin].num_input_edges; iedge++) {
                        backward_expand_pack_pattern_from_edge(destination_pb_graph_node->pins_by_input_port[iport][ipin].input_edges[iedge],
                                                               packing_pattern,
                                                               &destination_pb_graph_node->pins_by_input_port[iport][ipin],
                                                               destination_block, L_num_blocks,
                                                               last_added_pattern_block,
                                                               false);
                    }
                }
            }

            // explore the outputs of this primitive
            for (iport = 0; iport < destination_pb_graph_node->num_output_ports; iport++) {
                for (ipin = 0; ipin < destination_pb_graph_node->num_output_pins[iport]; ipin++) {
                    for (iedge = 0; iedge < destination_pb_graph_node->pins_by_output_port[iport][ipin].num_output_edges; iedge++) {
                        forward_expand_pack_pattern_from_edge(destination_pb_graph_node->pins_by_output_port[iport][ipin].output_edges[iedge],
                                                              packing_pattern, L_num_blocks, false,
                                                              last_added_pattern_block);
                    }
                }
            }

            // explore the clock pins of this primitive
            for (iport = 0; iport < destination_pb_graph_node->num_clock_ports; iport++) {
                for (ipin = 0; ipin < destination_pb_graph_node->num_clock_pins[iport]; ipin++) {
                    for (iedge = 0; iedge < destination_pb_graph_node->pins_by_clock_port[iport][ipin].num_input_edges; iedge++) {
                        backward_expand_pack_pattern_from_edge(destination_pb_graph_node->pins_by_clock_port[iport][ipin].input_edges[iedge],
                                                               packing_pattern,
                                                               &destination_pb_graph_node->pins_by_clock_port[iport][ipin],
                                                               destination_block, L_num_blocks, last_added_pattern_block,
                                                               false);
                    }
                }
            }
        }

        // if this pb_graph_node (primitive) should be added to the pack pattern blocks
        if (last_added_pattern_block[destination_pb_graph_node]->pattern_index == curr_pattern_index) {
            // if this pb_graph_node is known to be the root of the chain, update the root block and root pin
            if (make_root_of_chain == true) {
                packing_pattern.chain_root_pins = {{out_pin}};
                packing_pattern.root_block = destination_block;
            }
        }

        // the expansion_edge parent node is not a primitive
    } else {
        // continue expanding forward
        for (j = 0; j < out_pin->num_output_edges; j++) {
            if (out_pin->output_edges[j]->infer_pattern == true) {
                forward_expand_pack_pattern_from_edge(out_pin->output_edges[j],
                                                      packing_pattern,
                                                      L_num_blocks,
                                                      make_root_of_chain,
                                                      last_added_pattern_block);
            } else {
                for (k = 0; k < out_pin->output_edges[j]->num_pack_patterns; k++) {
                    if (out_pin->output_edges[j]->pack_pattern_indices[k] == curr_pattern_index) {
                        if (found == true) {
                            // Check assumption that each forced net has only one fan-out
                            VPR_FATAL_ERROR(VPR_ERROR_PACK,
                                            "Invalid packing pattern defined.  Multi-fanout nets not supported when specifying pack patterns.\n"
                                            "Problem on %s[%d].%s[%d] for pattern %s\n",
                                            out_pin->parent_node->pb_type->name,
                                            out_pin->parent_node->placement_index,
                                            out_pin->port->name,
                                            out_pin->pin_number,
                                            packing_pattern.name.c_str());
                        }
                        found = true;
                        forward_expand_pack_pattern_from_edge(out_pin->output_edges[j],
                                                              packing_pattern,
                                                              L_num_blocks,
                                                              make_root_of_chain,
                                                              last_added_pattern_block);
                    }
                } // End for pack patterns of output edge
            }
        } // End for number of output edges
    }
}

static bool edge_allows_multi_fanout(const t_pb_graph_edge* edge, int pattern_index) {
    VTR_ASSERT((int)edge->pack_pattern_allow_multi_fanout.size() == edge->num_pack_patterns);
    for (int i = 0; i < edge->num_pack_patterns; i++) {
        if (edge->pack_pattern_indices[i] == pattern_index
            && edge->pack_pattern_allow_multi_fanout[i]) {
            return true;
        }
    }
    return false;
}

/**
 * Find if driver of edge is in the same pattern, if yes, add to pattern
 *  Convention: Connections are made on backward expansion only (to make future multi-
 *               fanout support easier) so this function must update both source and
 *               destination blocks
 */
static void backward_expand_pack_pattern_from_edge(const t_pb_graph_edge* expansion_edge,
                                                   t_pack_patterns& packing_pattern,
                                                   t_pb_graph_pin* destination_pin,
                                                   t_pack_pattern_block* destination_block,
                                                   int* L_num_blocks,
                                                   std::unordered_map<t_pb_graph_node*, t_pack_pattern_block*>& last_added_pattern_block,
                                                   bool path_allow_multi_fanout) {
    int i, j, k;
    int iport, ipin, iedge;
    bool found; /* Error checking, ensure only one fan-out for each pattern net */
    t_pack_pattern_block* source_block = nullptr;
    t_pb_graph_node* source_pb_graph_node = nullptr;
    int curr_pattern_index = packing_pattern.index;

    found = expansion_edge->infer_pattern;
    // if the pack pattern shouldn't be inferred check if the expansion
    // edge is annotated with the current pack pattern we are expanding
    for (i = 0; !found && i < expansion_edge->num_pack_patterns; i++) {
        if (expansion_edge->pack_pattern_indices[i] == curr_pattern_index) {
            found = true;
        }
    }

    // if this edge isn't annotated with the current pack pattern
    // no need to explore it
    if (!found) {
        return;
    }

    // A connection between two primitives may traverse several pb-graph edges, but the
    // allow_multi_fanout annotation sits only on the explicitly annotated one(s) — inferred
    // edges carry no annotations. Since the connection record is only created once the walk
    // reaches the driving primitive, accumulate the flag along the path: the connection
    // allows multi-fanout if any edge on its path is marked.
    path_allow_multi_fanout |= edge_allows_multi_fanout(expansion_edge, curr_pattern_index);

    found = false;
    // expand backwards from the driver of this edge
    t_pb_graph_pin* in_pin = expansion_edge->input_pin();
    // check if the expansion_edge parent node is a primitive
    if (in_pin->is_primitive_pin()) {
        source_pb_graph_node = in_pin->parent_node;

        // If this pb_graph_node is not part of the current pattern index, put it in and expand all its edges
        source_block = last_added_pattern_block[source_pb_graph_node];
        if (source_block == nullptr || source_block->pattern_index != curr_pattern_index) {
            source_block = new t_pack_pattern_block();
            source_block->block_id = *L_num_blocks;
            (*L_num_blocks)++;
            packing_pattern.base_cost += compute_primitive_base_cost(source_pb_graph_node);
            last_added_pattern_block[source_pb_graph_node] = source_block;
            source_block->pattern_index = curr_pattern_index;
            source_block->pb_type = source_pb_graph_node->pb_type;

            if (packing_pattern.root_block == nullptr) {
                packing_pattern.root_block = source_block;
            }

            // explore the inputs of this primitive
            for (iport = 0; iport < source_pb_graph_node->num_input_ports; iport++) {
                for (ipin = 0; ipin < source_pb_graph_node->num_input_pins[iport]; ipin++) {
                    for (iedge = 0; iedge < source_pb_graph_node->pins_by_input_port[iport][ipin].num_input_edges; iedge++) {
                        backward_expand_pack_pattern_from_edge(source_pb_graph_node->pins_by_input_port[iport][ipin].input_edges[iedge],
                                                               packing_pattern,
                                                               &source_pb_graph_node->pins_by_input_port[iport][ipin],
                                                               source_block,
                                                               L_num_blocks,
                                                               last_added_pattern_block,
                                                               false);
                    }
                }
            }

            // explore the outputs of this primitive
            for (iport = 0; iport < source_pb_graph_node->num_output_ports; iport++) {
                for (ipin = 0; ipin < source_pb_graph_node->num_output_pins[iport]; ipin++) {
                    for (iedge = 0; iedge < source_pb_graph_node->pins_by_output_port[iport][ipin].num_output_edges; iedge++) {
                        forward_expand_pack_pattern_from_edge(source_pb_graph_node->pins_by_output_port[iport][ipin].output_edges[iedge],
                                                              packing_pattern,
                                                              L_num_blocks,
                                                              false,
                                                              last_added_pattern_block);
                    }
                }
            }

            // explore the clock pins of this primitive
            for (iport = 0; iport < source_pb_graph_node->num_clock_ports; iport++) {
                for (ipin = 0; ipin < source_pb_graph_node->num_clock_pins[iport]; ipin++) {
                    for (iedge = 0; iedge < source_pb_graph_node->pins_by_clock_port[iport][ipin].num_input_edges; iedge++) {
                        backward_expand_pack_pattern_from_edge(source_pb_graph_node->pins_by_clock_port[iport][ipin].input_edges[iedge],
                                                               packing_pattern,
                                                               &source_pb_graph_node->pins_by_clock_port[iport][ipin],
                                                               source_block,
                                                               L_num_blocks,
                                                               last_added_pattern_block,
                                                               false);
                    }
                }
            }
        }

        if (destination_pin != nullptr) {
            VTR_ASSERT(last_added_pattern_block[source_pb_graph_node]->pattern_index == curr_pattern_index);
            source_block = last_added_pattern_block[source_pb_graph_node];
            source_block->connections.emplace_back(source_block, in_pin, destination_block, destination_pin, path_allow_multi_fanout);
            destination_block->connections.emplace_back(source_block, in_pin, destination_block, destination_pin, path_allow_multi_fanout);

            if (source_block == destination_block) {
                VPR_FATAL_ERROR(VPR_ERROR_PACK,
                                "Invalid packing pattern defined. Source and destination block are the same (%s).\n",
                                source_block->pb_type->name);
            }
        }

        // expansion edge parent is not a primitive
    } else {
        // check if this input pin of the expansion edge has no driving pin
        if (in_pin->num_input_edges == 0) {
            // check if this input pin of the expansion edge belongs to a root block (i.e doesn't have a parent block)
            if (in_pin->parent_node->pb_type->is_root()) {
                // This pack pattern extends to CLB (root pb block) input pin,
                // thus it extends across multiple logic blocks, treat as a chain
                packing_pattern.is_chain = true;
                // since this input pin has not driving nets, expand in the forward direction instead
                forward_expand_pack_pattern_from_edge(expansion_edge,
                                                      packing_pattern,
                                                      L_num_blocks,
                                                      true,
                                                      last_added_pattern_block);
            }
            // this input pin of the expansion edge has a driving pin
        } else {
            // iterate over all the driving edges of this input pin
            for (j = 0; j < in_pin->num_input_edges; j++) {
                // if pattern should be inferred for this edge continue the expansion backwards
                if (in_pin->input_edges[j]->infer_pattern == true) {
                    backward_expand_pack_pattern_from_edge(in_pin->input_edges[j],
                                                           packing_pattern,
                                                           destination_pin,
                                                           destination_block,
                                                           L_num_blocks,
                                                           last_added_pattern_block,
                                                           path_allow_multi_fanout);
                    // if pattern shouldn't be inferred
                } else {
                    // check if this input pin edge is annotated with the current pattern
                    for (k = 0; k < in_pin->input_edges[j]->num_pack_patterns; k++) {
                        if (in_pin->input_edges[j]->pack_pattern_indices[k] == curr_pattern_index) {
                            VTR_ASSERT(found == false);
                            // Check assumption that each forced net has only one fan-out
                            found = true;
                            backward_expand_pack_pattern_from_edge(in_pin->input_edges[j],
                                                                   packing_pattern,
                                                                   destination_pin,
                                                                   destination_block,
                                                                   L_num_blocks,
                                                                   last_added_pattern_block,
                                                                   path_allow_multi_fanout);
                        }
                    }
                }
            }
        }
    }
}

// A multiplier may have separate pack patterns for its input registers:
//   A: registers on input a + multiplier
//   B: registers on input b + multiplier
//
// Only one of these patterns can form a molecule with a given multiplier atom,
// because an atom can belong to only one molecule.
//
// Add a combined pattern A+B containing the multiplier and both register banks.
// To create it, add the name "A+B" to the edges of both A and B.
// The prepacker tries A+B first because it contains more primitives.
// Keep A and B for netlists where only one input port has registers.
void add_combined_pack_patterns(std::vector<t_logical_block_type>& logical_block_types) {
    // Only block types that opt in receive the generated annotations.
    std::vector<t_pb_graph_edge*> edges;
    for (t_logical_block_type& type : logical_block_types) {
        if (type.pb_type != nullptr && type.pb_type->combine_pack_patterns) {
            for (t_pb_graph_edge& edge : type.pb_graph_edges) {
                edges.push_back(&edge);
            }
        }
    }
    if (edges.empty()) {
        return;
    }
    vtr::ScopedStartFinishTimer timer("Combining pack patterns");

    // Load the original patterns to find their primitives and connections.
    // This also assigns the pattern indices used to group the edges below.
    std::vector<t_pack_patterns> pack_patterns = alloc_and_load_pack_patterns(logical_block_types);

    // Group annotated edges by pattern across all enabled block types. Reused
    // pattern names must receive the combined name in each of these blocks.
    std::vector<std::vector<t_pb_graph_edge*>> pattern_edges(pack_patterns.size());
    for (t_pb_graph_edge* edge : edges) {
        for (int pattern_index : edge->pack_pattern_indices) {
            pattern_edges[pattern_index].push_back(edge);
        }
    }

    // Consider only patterns used in enabled block types. Carry chains have
    // their own matching rules and are excluded from combinations.
    std::vector<t_pack_pattern_footprint> footprints;
    for (const t_pack_patterns& pack_pattern : pack_patterns) {
        if (pack_pattern.is_chain || pattern_edges[pack_pattern.index].empty()) {
            continue;
        }
        t_pack_pattern_footprint footprint = get_pack_pattern_footprint(pack_pattern, pattern_edges[pack_pattern.index]);
        // Patterns without connections between primitives cannot be combined.
        if (!footprint.primitives.empty()) {
            footprints.push_back(std::move(footprint));
        }
    }
    size_t num_architecture_patterns = footprints.size();
    add_footprint_combinations(footprints);

    // Add a name such as A+B to every edge annotated with A or B. The original
    // names stay on the edges, so the prepacker can still match A or B alone.
    std::set<std::string> pattern_names;
    for (const t_pack_patterns& pack_pattern : pack_patterns) {
        pattern_names.insert(pack_pattern.name);
    }
    for (size_t i = num_architecture_patterns; i < footprints.size(); i++) {
        std::vector<std::string> member_names;
        for (int member : footprints[i].members) {
            member_names.push_back(pack_patterns[member].name);
        }
        std::string name = vtr::join(member_names, "+");
        if (!pattern_names.insert(name).second) {
            VPR_FATAL_ERROR(VPR_ERROR_ARCH,
                            "The name of the combined pack pattern '%s' is already used by another pack pattern.\n"
                            "Rename that pack pattern: a combined pack pattern is named by joining the names of its pack patterns with '+'.\n",
                            name.c_str());
        }

        // Members share no pins, so each edge belongs to at most one member.
        // Preserve that member's fanout setting on the edge.
        for (int member : footprints[i].members) {
            for (t_pb_graph_edge* edge : pattern_edges[member]) {
                edge->add_pack_pattern(name, edge_allows_multi_fanout(edge, member));
            }
        }
    }
    VTR_LOG("Combined pack patterns: %zu\n", footprints.size() - num_architecture_patterns);

    free_list_of_pack_patterns(pack_patterns);
}

static void add_footprint_combinations(std::vector<t_pack_pattern_footprint>& footprints) {
    // Use the pin set to identify patterns that are already present. This
    // avoids adding both (A+B)+C and (A+C)+B, or duplicating a combination
    // that the architecture already defines.
    std::set<std::set<const t_pb_graph_pin*>> known_pins;
    for (const t_pack_pattern_footprint& footprint : footprints) {
        known_pins.insert(footprint.pins);
    }

    // Visit appended entries too, so pairs can grow into larger combinations.
    // Pair each entry only with earlier entries to avoid trying both orders.
    for (size_t i = 0; i < footprints.size(); i++) {
        for (size_t j = 0; j < i; j++) {
            if (!can_combine_pack_patterns(footprints[i], footprints[j])) {
                continue;
            }
            t_pack_pattern_footprint combined;
            // Keep member indices sorted so naming is independent of merge order.
            std::ranges::merge(footprints[i].members, footprints[j].members, std::back_inserter(combined.members));
            std::ranges::set_union(footprints[i].primitives, footprints[j].primitives,
                                   std::inserter(combined.primitives, combined.primitives.end()));
            std::ranges::set_union(footprints[i].pins, footprints[j].pins,
                                   std::inserter(combined.pins, combined.pins.end()));
            if (known_pins.insert(combined.pins).second) {
                footprints.push_back(std::move(combined));
            }
        }
    }
}

static t_pack_pattern_footprint get_pack_pattern_footprint(const t_pack_patterns& pack_pattern,
                                                           const std::vector<t_pb_graph_edge*>& pattern_edges) {
    t_pack_pattern_footprint footprint;
    footprint.members = {pack_pattern.index};

    for (const t_pb_graph_edge* edge : pattern_edges) {
        footprint.pins.insert(edge->input_pin());
        footprint.pins.insert(edge->output_pin());
    }

    // Annotated edges may stop at intermediate pb pins. The loaded connections
    // give us the primitive pins at both ends, including those reached through
    // inferred edges. Walk each block once; connections are stored at both ends.
    std::set<const t_pack_pattern_block*> visited_blocks = {pack_pattern.root_block};
    std::queue<const t_pack_pattern_block*> block_queue;
    block_queue.push(pack_pattern.root_block);
    while (!block_queue.empty()) {
        const t_pack_pattern_block* block = block_queue.front();
        block_queue.pop();

        for (const t_pack_pattern_connections& connection : block->connections) {
            for (const t_pb_graph_pin* pin : {connection.from_pin, connection.to_pin}) {
                footprint.pins.insert(pin);
                footprint.primitives.insert(pin->parent_node);
            }
            for (const t_pack_pattern_block* connected_block : {connection.from_block, connection.to_block}) {
                if (visited_blocks.insert(connected_block).second) {
                    block_queue.push(connected_block);
                }
            }
        }
    }

    return footprint;
}

template<typename T>
static bool have_common_element(const std::set<T>& set_a, const std::set<T>& set_b) {
    for (const T& element : set_a) {
        if (set_b.contains(element)) {
            return true;
        }
    }
    return false;
}

static bool can_combine_pack_patterns(const t_pack_pattern_footprint& footprint_a,
                                      const t_pack_pattern_footprint& footprint_b) {
    // A shared primitive joins the two patterns into one molecule. A shared
    // pin means they reuse a connection or compete for the same input or wire,
    // so they are not treated as independent parts of a larger pattern.
    if (!have_common_element(footprint_a.primitives, footprint_b.primitives)
        || have_common_element(footprint_a.pins, footprint_b.pins)) {
        return false;
    }

    // Each child exists in one mode of its parent. Walk to the root and
    // require every use of a parent to select the same mode.
    std::map<const t_pb_graph_node*, const t_mode*> mode_of_pb;
    for (const std::set<const t_pb_graph_node*>* primitives : {&footprint_a.primitives, &footprint_b.primitives}) {
        for (const t_pb_graph_node* primitive : *primitives) {
            for (const t_pb_graph_node* node = primitive; !node->is_root(); node = node->parent_pb_graph_node) {
                const t_mode* mode = node->pb_type->parent_mode;
                auto [mode_iter, is_new_pb] = mode_of_pb.try_emplace(node->parent_pb_graph_node, mode);
                if (!is_new_pb && mode_iter->second != mode) {
                    return false;
                }
            }
        }
    }
    return true;
}

t_pb_graph_node* Prepacker::get_expected_lowest_cost_primitive_for_atom_block(const AtomBlockId blk_id,
                                                                              const std::vector<t_logical_block_type>& logical_block_types) const {
    t_pb_graph_node* best = nullptr;
    float best_cost = std::numeric_limits<float>::infinity();
    for (const t_logical_block_type& type : logical_block_types) {
        t_pb_graph_node* primitive = get_expected_lowest_cost_primitive_for_atom_block(blk_id, type);
        if (primitive == nullptr) {
            continue;
        }

        // An earlier block type wins a tie.
        float cost = compute_primitive_base_cost(primitive);
        if (cost < best_cost) {
            best_cost = cost;
            best = primitive;
        }
    }

    return best;
}

t_pb_graph_node* Prepacker::get_expected_lowest_cost_primitive_for_atom_block(const AtomBlockId blk_id,
                                                                              const t_logical_block_type& logical_block_type) const {
    float cost = UNDEFINED;
    return get_expected_lowest_cost_primitive_for_atom_block_in_pb_graph_node(blk_id, logical_block_type.pb_graph_head, &cost);
}

/**
 * Pre-pack atoms in netlist to molecules
 * 1.  Single atoms are by definition a molecule.
 * 2.  Forced pack molecules are groupings of atoms that matches a t_pack_pattern definition.
 * 3.  Chained molecules are molecules that follow a carry-chain style pattern,
 *     ie. a single linear chain that can be split across multiple complex blocks
 */
void Prepacker::alloc_and_load_pack_molecules(std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules_multimap,
                                              const AtomNetlist& atom_nlist,
                                              const LogicalModels& models,
                                              const std::vector<t_logical_block_type>& logical_block_types,
                                              const UserRelativeMacros& relative_macros) {
    std::vector<bool> is_used(list_of_pack_patterns.size(), false);

    /* Find forced pack patterns
     * Simplifying assumptions: Each atom can map to at most one molecule,
     *                          use first-fit mapping based on priority of pattern
     * TODO: Need to investigate better mapping strategies than first-fit
     */
    size_t num_packing_patterns = list_of_pack_patterns.size();
    for (size_t i = 0; i < num_packing_patterns; i++) {
        size_t best_pattern = 0;
        for (size_t j = 1; j < num_packing_patterns; j++) {
            if (is_used[best_pattern]) {
                best_pattern = j;
            } else if (is_used[j] == false && compare_pack_pattern(&list_of_pack_patterns[j], &list_of_pack_patterns[best_pattern]) == 1) {
                best_pattern = j;
            }
        }
        VTR_ASSERT(is_used[best_pattern] == false);
        is_used[best_pattern] = true;

        /* Skip pack patterns for modes that are disabled for packing,
         * Ensure no resources in unpackable modes will be mapped during pre-packing stage 
         */
        if ((nullptr != list_of_pack_patterns[best_pattern].root_block->pb_type->parent_mode)
            && (true == list_of_pack_patterns[best_pattern].root_block->pb_type->parent_mode->disable_packing)) {
            continue;
        }

        AtomNetlist::block_range blocks = atom_nlist.blocks();
        for (auto blk_iter = blocks.begin(); blk_iter != blocks.end(); ++blk_iter) {
            AtomBlockId blk_id = *blk_iter;

            PackMoleculeId cur_molecule_id = try_create_molecule(best_pattern,
                                                                 blk_id,
                                                                 atom_molecules_multimap,
                                                                 atom_nlist,
                                                                 relative_macros);

            // If the molecule could not be created, move to the next block.
            if (!cur_molecule_id.is_valid())
                continue;

            /* In the event of multiple molecules with the same atom block pattern,
             * bias to use the molecule with less costly physical resources first */
            /* TODO: Need to normalize magical number 100 */
            t_pack_molecule& cur_molecule = pack_molecules_[cur_molecule_id];
            cur_molecule.base_gain = cur_molecule.atom_block_ids.size() - (cur_molecule.pack_pattern->base_cost / 100);

            //Note: atom_molecules is an (ordered) multimap so the last molecule
            //      inserted for a given blk_id will be the last valid element
            //      in the equal_range
            auto rng = atom_molecules_multimap.equal_range(blk_id); //The range of molecules matching this block
            bool range_empty = (rng.first == rng.second);
            bool cur_was_last_inserted = false;
            if (!range_empty) {
                auto last_valid_iter = --rng.second; //Iterator to last element (only valid if range is not empty)
                cur_was_last_inserted = (last_valid_iter->second == cur_molecule_id);
            }
            if (range_empty || !cur_was_last_inserted) {
                /* molecule did not cover current atom (possibly because molecule created is
                 * part of a long chain that extends past multiple logic blocks), try again */
                --blk_iter;
            }
        }
    }

    /* List all atom blocks as a molecule for blocks that do not belong to any molecules.
     * This allows the packer to be consistent as it now packs molecules only instead of atoms and molecules
     *
     * If a block belongs to a molecule, then carrying the single atoms around can make the packing problem
     * more difficult because now it needs to consider splitting molecules.
     */
    for (AtomBlockId blk_id : atom_nlist.blocks()) {
        t_pb_graph_node* best = get_expected_lowest_cost_primitive_for_atom_block(blk_id, logical_block_types);
        if (!best) {
            VPR_FATAL_ERROR(VPR_ERROR_PACK, "Failed to find any location to pack primitive of type '%s' in architecture",
                            models.get_model(atom_nlist.block_model(blk_id)).name.c_str());
        }

        VTR_ASSERT_SAFE(nullptr != best);

        expected_lowest_cost_pb_gnode[blk_id] = best;

        auto rng = atom_molecules_multimap.equal_range(blk_id);
        bool rng_empty = (rng.first == rng.second);
        if (rng_empty) {
            PackMoleculeId new_molecule_id = PackMoleculeId(pack_molecules_.size());
            t_pack_molecule new_molecule;
            new_molecule.type = e_pack_pattern_molecule_type::MOLECULE_SINGLE_ATOM;
            new_molecule.root = 0;
            new_molecule.pack_pattern = nullptr;

            new_molecule.atom_block_ids = {blk_id};

            new_molecule.base_gain = 1;
            new_molecule.chain_id = MoleculeChainId::INVALID();

            atom_molecules_multimap.insert({blk_id, new_molecule_id});
            pack_molecules_.push_back(std::move(new_molecule));
            pack_molecule_ids_.push_back(new_molecule_id);
        }
    }

    if (getEchoEnabled() && isEchoFileEnabled(E_ECHO_PRE_PACKING_MOLECULES_AND_PATTERNS)) {
        print_pack_molecules(getEchoFileName(E_ECHO_PRE_PACKING_MOLECULES_AND_PATTERNS),
                             list_of_pack_patterns, num_packing_patterns,
                             pack_molecules_,
                             atom_nlist);
    }
}

static void free_pack_pattern_block(t_pack_pattern_block* pattern_block, t_pack_pattern_block** pattern_block_list) {
    if (pattern_block == nullptr || pattern_block->block_id == UNDEFINED) {
        /* already traversed, return */
        return;
    }
    pattern_block_list[pattern_block->block_id] = pattern_block;
    pattern_block->block_id = UNDEFINED;
    for (const t_pack_pattern_connections& connection : pattern_block->connections) {
        free_pack_pattern_block(connection.from_block, pattern_block_list);
        free_pack_pattern_block(connection.to_block, pattern_block_list);
    }
}

PackMoleculeId Prepacker::try_create_molecule(const int pack_pattern_index,
                                              AtomBlockId blk_id,
                                              std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules_multimap,
                                              const AtomNetlist& atom_nlist,
                                              const UserRelativeMacros& relative_macros) {
    t_pack_patterns* pack_pattern = &list_of_pack_patterns[pack_pattern_index];

    // Check pack pattern validity
    if (pack_pattern == nullptr || pack_pattern->num_blocks == 0 || pack_pattern->root_block == nullptr) {
        return PackMoleculeId::INVALID();
    }

    // If a chain pattern extends beyond a single logic block, we must find
    // the furthest blk_id up the chain that is not mapped to a molecule yet.
    if (pack_pattern->is_chain) {
        blk_id = find_new_root_atom_for_chain(blk_id, pack_pattern, atom_molecules_multimap, atom_nlist);
        if (!blk_id) return PackMoleculeId::INVALID();
    }

    PackMoleculeId new_molecule_id = PackMoleculeId(pack_molecules_.size());
    t_pack_molecule molecule;
    molecule.base_gain = 0.f;
    molecule.type = e_pack_pattern_molecule_type::MOLECULE_FORCED_PACK;
    molecule.pack_pattern = pack_pattern;
    molecule.atom_block_ids = std::vector<AtomBlockId>(pack_pattern->num_blocks, AtomBlockId::INVALID());
    molecule.root = pack_pattern->root_block->block_id;
    molecule.chain_id = MoleculeChainId::INVALID();

    if (!try_expand_molecule(molecule, blk_id, atom_molecules_multimap, atom_nlist, relative_macros)) {
        // Failed to create molecule
        return PackMoleculeId::INVALID();
    }

    // Success! commit molecule

    // update chain info for chain molecules
    if (molecule.pack_pattern->is_chain) {
        init_molecule_chain_info(blk_id, molecule, pack_molecules_, atom_molecules_multimap, chain_info_, atom_nlist);
    }

    // update the atom_molcules with the atoms that are mapped to this molecule
    for (int i = 0; i < molecule.pack_pattern->num_blocks; i++) {
        AtomBlockId blk_id2 = molecule.atom_block_ids[i];
        if (!blk_id2) {
            VTR_ASSERT(molecule.pack_pattern->is_block_optional[i]);
            continue;
        }

        atom_molecules_multimap.insert({blk_id2, new_molecule_id});
    }

    pack_molecules_.push_back(std::move(molecule));
    pack_molecule_ids_.push_back(new_molecule_id);
    return new_molecule_id;
}

/**
 * @brief Check whether an atom block can fill a position of a pack pattern.
 *
 *  @param block_id                The candidate atom block; may be invalid.
 *  @param pattern_block           The pattern position to fill.
 *  @param molecule_atom_block_id  The atom block already at that position, if any.
 *  @param molecule_atom_block_ids The atom blocks at all positions of the molecule so far.
 *  @param atom_molecules          Atom blocks that are already assigned to a molecule.
 *  @param atom_group              The candidate's relative placement group; invalid if unconstrained.
 *  @param molecule_group          The molecule's relative placement group so far; invalid if none.
 */
static bool can_atom_fill_pattern_block(AtomBlockId block_id,
                                        const t_pack_pattern_block* pattern_block,
                                        AtomBlockId molecule_atom_block_id,
                                        const std::vector<AtomBlockId>& molecule_atom_block_ids,
                                        const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                        UserRelativeGroupId atom_group,
                                        UserRelativeGroupId molecule_group) {
    // this is an invalid atom block (nothing)
    if (!block_id) {
        return false;
    }
    // this atom block cannot fit in this primitive type
    if (!primitive_type_feasible(block_id, pattern_block->pb_type)) {
        return false;
    }
    // this primitive is occupied by another block
    if (molecule_atom_block_id && molecule_atom_block_id != block_id) {
        return false;
    }
    // this atom block already fills another position of this molecule. The
    // pattern can lead back to an atom of the molecule when the netlist has a
    // loop (Ex. a register on the output of a block that feeds its input).
    if (molecule_atom_block_id != block_id
        && std::ranges::find(molecule_atom_block_ids, block_id) != molecule_atom_block_ids.end()) {
        return false;
    }
    // this atom block is already used by another molecule
    if (atom_molecules.find(block_id) != atom_molecules.end()) {
        return false;
    }
    // this atom block belongs to a different relative placement group
    if (atom_group.is_valid() && molecule_group.is_valid() && atom_group != molecule_group) {
        return false;
    }
    return true;
}

/**
 * Determine if an atom block can match with the pattern to from a molecule.
 *
 * This function takes a molecule that represents a packing pattern. It also
 * takes a (netlist) atom block represented by blk_id which matches the
 * root primitive of this packing pattern. Using this atom block and the structure
 * of the packing pattern, this function tries to fill all the available positions
 * in the packing pattern. If all the non-optional primitive positions in the
 * pattern are filled return true, return false otherwise.
 *      molecule       : the molecule we are trying to expand
 *      atom_molecules : map of atom block ids that are assigned a molecule and a pointer to this molecule
 *      blk_id         : chosen to be the root of this molecule and the code is expanding from
 *      relative_macros: user-defined relative placement macros; non-chain molecules may not span groups
 */
static bool try_expand_molecule(t_pack_molecule& molecule,
                                const AtomBlockId blk_id,
                                const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                const AtomNetlist& atom_nlist,
                                const UserRelativeMacros& relative_macros) {
    // root block of the pack pattern, which is the starting point of this pattern
    t_pack_pattern_block* const pattern_root_block = molecule.pack_pattern->root_block;
    // bool array indicating whether a position in a pack pattern is optional or should
    // be filled with an atom for legality
    const std::vector<bool>& is_block_optional = molecule.pack_pattern->is_block_optional;

    // Keep non-chain molecules within one relative placement group.
    // Chains must stay connected through dedicated routing, so their group
    // conflicts are reported after prepacking. Invalid means no group found yet.
    UserRelativeGroupId molecule_group;

    // create a queue of pattern block and atom block id suggested for this block
    std::queue<std::pair<t_pack_pattern_block*, AtomBlockId>> pattern_block_queue;
    // initialize the queue with the pattern root block and the matching atom block
    pattern_block_queue.push(std::make_pair(pattern_root_block, blk_id));

    // do breadth first search by walking through the pack pattern structure along
    // with the atom netlist structure
    while (!pattern_block_queue.empty()) {
        // get the front pattern block, atom block id pair from the queue
        const std::pair<t_pack_pattern_block*, AtomBlockId> pattern_block_atom_pair = pattern_block_queue.front();
        t_pack_pattern_block* const pattern_block = pattern_block_atom_pair.first;
        const AtomBlockId block_id = pattern_block_atom_pair.second;

        // remove the front of the queue
        pattern_block_queue.pop();

        // get the atom block id of the atom occupying this primitive position in this molecule
        AtomBlockId molecule_atom_block_id = molecule.atom_block_ids[pattern_block->block_id];

        // if this primitive position in this molecule is already visited and
        // matches block in the atom netlist go to the next node in the queue
        if (molecule_atom_block_id && molecule_atom_block_id == block_id) {
            continue;
        }

        // Look up the atom's group only for non-chain molecules.
        UserRelativeGroupId atom_group;
        if (!molecule.pack_pattern->is_chain && block_id) {
            atom_group = relative_macros.get_atom_group(block_id);
        }

        if (!can_atom_fill_pattern_block(block_id, pattern_block, molecule_atom_block_id, molecule.atom_block_ids, atom_molecules, atom_group, molecule_group)) {
            // if the molecule cannot be formed without placing an atom
            // at that primitive position, then creating this molecule has failed
            // otherwise go to the next atom block and its corresponding pattern block
            if (!is_block_optional[pattern_block->block_id]) {
                return false;
            }
            continue;
        }

        // set this node in the molecule as visited
        molecule.atom_block_ids[pattern_block->block_id] = block_id;

        // The first constrained atom sets the molecule's group.
        if (!molecule_group.is_valid()) {
            molecule_group = atom_group;
        }

        // add all the connections of this block to the queue
        for (const t_pack_pattern_connections& block_connection : pattern_block->connections) {
            // this block is the driver of this connection
            if (block_connection.from_block == pattern_block) {
                // find the block this connection is driving and add it to the queue
                AtomBlockId sink_blk_id = get_sink_block(block_id, block_connection, atom_nlist);
                // add this sink block id with its corresponding pattern block to the queue
                pattern_block_queue.push(std::make_pair(block_connection.to_block, sink_blk_id));
                // this block is being driven by this connection
            } else if (block_connection.to_block == pattern_block) {
                // find the block that is driving this connection and it to the queue
                AtomBlockId driver_blk_id = get_driving_block(block_id, block_connection, atom_nlist);
                // add this driver block id with its corresponding pattern block to the queue
                pattern_block_queue.push(std::make_pair(block_connection.from_block, driver_blk_id));
            }

            // this block should be either driving or driven by the connection
            VTR_ASSERT(block_connection.from_block == pattern_block || block_connection.to_block == pattern_block);
        }
    }
    // if all non-optional positions in the pack pattern have atoms
    // mapped to them, then this molecule is valid
    return true;
}

/**
 * Find the atom block in the netlist driven by this pin of the input atom block
 * If doesn't exist return AtomBlockId::INVALID()
 *      Limitation: The driven net must have a single sink, unless the pattern
 *                  connection is marked allow_multi_fanout in the architecture
 *      block_id   : id of the atom block that is driving the net connected to the sink block
 *      connections : pack pattern connections from the given block
 */
static AtomBlockId get_sink_block(const AtomBlockId block_id,
                                  const t_pack_pattern_connections& connections,
                                  const AtomNetlist& atom_nlist) {
    const t_model_ports* from_port_model = connections.from_pin->port->model_port;
    const int from_pin_number = connections.from_pin->pin_number;
    AtomPortId from_port_id = atom_nlist.find_atom_port(block_id, from_port_model);

    const t_model_ports* to_port_model = connections.to_pin->port->model_port;
    const int to_pin_number = connections.to_pin->pin_number;
    const t_pb_type* to_pb_type = connections.to_block->pb_type;

    if (!from_port_id.is_valid()) {
        return AtomBlockId::INVALID();
    }

    AtomNetId net_id = atom_nlist.port_net(from_port_id, from_pin_number);
    if (!net_id.is_valid()) {
        return AtomBlockId::INVALID();
    }

    const AtomNetlist::pin_range net_sinks = atom_nlist.net_sinks(net_id);
    // Iterate through all sink blocks and check whether any of them
    // is compatible with the block specified in the pack pattern.
    AtomBlockId pattern_sink_block_id = AtomBlockId::INVALID();
    for (AtomPinId sink_pin_id : net_sinks) {
        AtomBlockId sink_block_id = atom_nlist.pin_block(sink_pin_id);
        if (primitive_type_feasible(sink_block_id, to_pb_type)) {
            AtomPortId to_port_id = atom_nlist.find_atom_port(sink_block_id, to_port_model);
            AtomPinId to_pin_id = atom_nlist.find_pin(to_port_id, BitIndex(to_pin_number));
            if (to_pin_id == sink_pin_id) {
                pattern_sink_block_id = sink_block_id;
            }
        }
    }
    // By default a pattern connection is assumed to be point-to-point: if the net fans out
    // to more than one sink, the sink block is dropped and no molecule is formed over this
    // connection. Architectures that support fanout on this connection
    // must explicitly mark the pack_pattern annotation with allow_multi_fanout.
    if (!connections.allow_multi_fanout && net_sinks.size() > 1) {
        pattern_sink_block_id = AtomBlockId::INVALID();
    }
    return pattern_sink_block_id;
}

/**
 * Find the atom block in the netlist driving this pin of the input atom block
 * If doesn't exist return AtomBlockId::INVALID()
 * Limitation: This driving block should be driving only the input block
 *      block_id   : id of the atom block that is connected to a net driven by the driving block
 *      connections : pack pattern connections from the given block
 */
static AtomBlockId get_driving_block(const AtomBlockId block_id,
                                     const t_pack_pattern_connections& connections,
                                     const AtomNetlist& atom_nlist) {
    const t_model_ports* to_port_model = connections.to_pin->port->model_port;
    int to_pin_number = connections.to_pin->pin_number;
    AtomPortId to_port_id = atom_nlist.find_atom_port(block_id, to_port_model);

    if (!to_port_id.is_valid()) {
        return AtomBlockId::INVALID();
    }

    AtomNetId net_id = atom_nlist.port_net(to_port_id, to_pin_number);
    // The single fanout assumption is lifted for pattern connections whose
    // architecture annotation is marked allow_multi_fanout (e.g., a register
    // output sign-extending into several ALU input pins). The caller still
    // validates the returned driver against the pattern position.
    if (net_id && (atom_nlist.net_sinks(net_id).size() == 1 || connections.allow_multi_fanout)) { /* Single fanout assumption */
        AtomBlockId driver_blk_id = atom_nlist.net_driver_block(net_id);

        if (to_port_model->is_clock) {
            AtomBlockType driver_blk_type = atom_nlist.block_type(driver_blk_id);

            // TODO: support multi-clock primitives.
            //       If the driver block is a .input block, this assertion should not
            //       be triggered as the sink block might have only one input pin, which
            //       would be a clock pin in case the sink block primitive is a clock generator,
            //       resulting in a pin_number == 0.
            VTR_ASSERT(to_pin_number == 1 || (to_pin_number == 0 && driver_blk_type == AtomBlockType::INPAD));
        }

        return driver_blk_id;
    }

    return AtomBlockId::INVALID();
}

static std::unordered_set<const t_pb_type*> get_pattern_blocks(const t_pack_patterns& pack_pattern) {
    VTR_ASSERT(pack_pattern.root_block != nullptr);

    std::unordered_set<const t_pb_type*> pattern_blocks;
    std::unordered_set<const t_pack_pattern_block*> visited;
    std::queue<const t_pack_pattern_block*> queue;

    // BFS over the pattern's blocks in both directions, starting from the root.
    visited.insert(pack_pattern.root_block);
    queue.push(pack_pattern.root_block);

    while (!queue.empty()) {
        const t_pack_pattern_block* current_pattern_block = queue.front();
        queue.pop();

        VTR_ASSERT_SAFE(current_pattern_block != nullptr);

        pattern_blocks.insert(current_pattern_block->pb_type);

        for (const t_pack_pattern_connections& conn : current_pattern_block->connections) {
            // Track visited blocks so we traverse both directions without visiting the same block twice.
            if (visited.insert(conn.from_block).second) {
                queue.push(conn.from_block);
            }
            if (visited.insert(conn.to_block).second) {
                queue.push(conn.to_block);
            }
        }
    }

    return pattern_blocks;
}

static void verify_pack_pattern(const t_pack_patterns& pack_pattern) {
    // every pattern should have a root block.
    if (pack_pattern.root_block == nullptr) {
        VPR_FATAL_ERROR(VPR_ERROR_ARCH,
                        "Failed to find root block for pack pattern %s",
                        pack_pattern.name.c_str());
    }

    // Verify that the pack pattern is a single connected graph: every block
    // in the pattern must be reachable from the root block via its connections.
    std::unordered_set<const t_pack_pattern_block*> visited;
    std::queue<const t_pack_pattern_block*> queue;

    visited.insert(pack_pattern.root_block);
    queue.push(pack_pattern.root_block);

    while (!queue.empty()) {
        const t_pack_pattern_block* current_block = queue.front();
        queue.pop();

        for (const t_pack_pattern_connections& conn : current_block->connections) {
            VTR_ASSERT(conn.from_block != nullptr && conn.to_block != nullptr);
            if (visited.insert(conn.from_block).second) {
                queue.push(conn.from_block);
            }
            if (visited.insert(conn.to_block).second) {
                queue.push(conn.to_block);
            }
        }
    }

    if (static_cast<int>(visited.size()) != pack_pattern.num_blocks) {
        VPR_FATAL_ERROR(VPR_ERROR_ARCH,
                        "Pack pattern '%s' is not a single connected graph: reached %zu of %d blocks from root block '%s'",
                        pack_pattern.name.c_str(),
                        visited.size(),
                        pack_pattern.num_blocks,
                        pack_pattern.root_block->pb_type->name);
    }
}

static void print_pack_molecules(const char* fname,
                                 const std::vector<t_pack_patterns>& list_of_pack_patterns,
                                 const int num_pack_patterns,
                                 const vtr::vector_map<PackMoleculeId, t_pack_molecule>& pack_molecules,
                                 const AtomNetlist& atom_nlist) {
    int i;
    FILE* fp;

    fp = std::fopen(fname, "w");
    fprintf(fp, "# of pack patterns %d\n", num_pack_patterns);

    for (i = 0; i < num_pack_patterns; i++) {
        VTR_ASSERT(list_of_pack_patterns[i].root_block);
        fprintf(fp, "pack pattern index %d block count %d name %s root %s\n",
                list_of_pack_patterns[i].index,
                list_of_pack_patterns[i].num_blocks,
                list_of_pack_patterns[i].name.c_str(),
                list_of_pack_patterns[i].root_block->pb_type->name);
    }

    for (const t_pack_molecule& molecule : pack_molecules) {
        if (molecule.type == e_pack_pattern_molecule_type::MOLECULE_SINGLE_ATOM) {
            fprintf(fp, "\nmolecule type: atom\n");
            fprintf(fp, "\tpattern index %d: atom block %s\n", i,
                    atom_nlist.block_name(molecule.atom_block_ids[0]).c_str());
        } else if (molecule.type == e_pack_pattern_molecule_type::MOLECULE_FORCED_PACK) {
            fprintf(fp, "\nmolecule type: %s\n",
                    molecule.pack_pattern->name.c_str());
            for (i = 0; i < molecule.pack_pattern->num_blocks;
                 i++) {
                if (!molecule.atom_block_ids[i]) {
                    fprintf(fp, "\tpattern index %d: empty \n", i);
                } else {
                    fprintf(fp, "\tpattern index %d: atom block %s",
                            i,
                            atom_nlist.block_name(molecule.atom_block_ids[i]).c_str());
                    if (molecule.pack_pattern->root_block->block_id == i) {
                        fprintf(fp, " root node\n");
                    } else {
                        fprintf(fp, "\n");
                    }
                }
            }
        } else {
            VTR_ASSERT(0);
        }
    }

    fclose(fp);
}

static t_pb_graph_node* get_expected_lowest_cost_primitive_for_atom_block_in_pb_graph_node(const AtomBlockId blk_id, t_pb_graph_node* curr_pb_graph_node, float* cost) {
    t_pb_graph_node *best, *cur;
    float cur_cost, best_cost;
    int i, j;

    best = nullptr;
    best_cost = UNDEFINED;
    if (curr_pb_graph_node == nullptr) {
        return nullptr;
    }

    if (curr_pb_graph_node->pb_type->blif_model != nullptr) {
        if (primitive_type_feasible(blk_id, curr_pb_graph_node->pb_type)) {
            cur_cost = compute_primitive_base_cost(curr_pb_graph_node);
            if (best_cost == UNDEFINED || best_cost > cur_cost) {
                best_cost = cur_cost;
                best = curr_pb_graph_node;
            }
        }
    } else {
        for (i = 0; i < curr_pb_graph_node->pb_type->num_modes; i++) {
            /* Early fail if this primitive for a mode that is disabled for packing */
            if (true == curr_pb_graph_node->pb_type->modes[i].disable_packing) {
                continue;
            }

            for (j = 0; j < curr_pb_graph_node->pb_type->modes[i].num_pb_type_children; j++) {
                *cost = UNDEFINED;
                cur = get_expected_lowest_cost_primitive_for_atom_block_in_pb_graph_node(blk_id, &curr_pb_graph_node->child_pb_graph_nodes[i][j][0], cost);
                if (cur != nullptr) {
                    if (best == nullptr || best_cost > *cost) {
                        best = cur;
                        best_cost = *cost;
                    }
                }
            }
        }
    }

    *cost = best_cost;
    return best;
}

/* Determine which of two pack pattern should take priority */
static int compare_pack_pattern(const t_pack_patterns* pattern_a, const t_pack_patterns* pattern_b) {
    float base_gain_a, base_gain_b, diff;

    /* Bigger patterns should take higher priority than smaller patterns because they are harder to fit */
    if (pattern_a->num_blocks > pattern_b->num_blocks) {
        return 1;
    } else if (pattern_a->num_blocks < pattern_b->num_blocks) {
        return -1;
    }

    base_gain_a = pattern_a->base_cost;
    base_gain_b = pattern_b->base_cost;
    diff = base_gain_a - base_gain_b;

    /* Less costly patterns should be used before more costly patterns */
    if (diff < 0) {
        return 1;
    }
    if (diff > 0) {
        return -1;
    }
    return 0;
}

/* A chain can extend across multiple atom blocks.  Must segment the chain to fit in an atom
 * block by identifying the actual atom that forms the root of the new chain.
 * Returns AtomBlockId::INVALID() if this block_index doesn't match up with any chain
 *
 * Assumes that the root of a chain is the primitive that starts the chain or is driven from outside the logic block
 * block_index: index of current atom
 * list_of_pack_pattern: ptr to current chain pattern
 */
static AtomBlockId find_new_root_atom_for_chain(const AtomBlockId blk_id,
                                                const t_pack_patterns* list_of_pack_patterns,
                                                const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                                const AtomNetlist& atom_nlist) {
    VTR_ASSERT(list_of_pack_patterns->is_chain == true);
    VTR_ASSERT(list_of_pack_patterns->chain_root_pins.size());
    const t_pb_graph_pin* root_ipin = list_of_pack_patterns->chain_root_pins[0][0];
    const t_pb_type* root_pb_type = root_ipin->parent_node->pb_type;

    if (primitive_type_feasible(blk_id, root_pb_type) == false) {
        return AtomBlockId::INVALID();
    }

    /* Assign driver furthest up the chain that matches the root node and is unassigned to a molecule as the root */
    const t_model_ports* model_port = root_ipin->port->model_port;

    // The chain can be a loop in the netlist (Ex. a ring of registers), so the
    // search also stops when it comes back to an atom block that it has visited.
    AtomBlockId root_blk_id = blk_id;
    std::unordered_set<AtomBlockId> visited_blk_ids = {blk_id};
    while (true) {
        // find the block id of the atom block driving the input of this block
        AtomBlockId driver_blk_id = atom_nlist.find_atom_pin_driver(root_blk_id, model_port, root_ipin->pin_number);

        // if there is no driver block for this net, the driver is already
        // packed, or the driver does not match the root node, then the
        // current block is the furthest up the chain
        if (!driver_blk_id
            || atom_molecules.contains(driver_blk_id)
            || primitive_type_feasible(driver_blk_id, root_pb_type) == false
            || !visited_blk_ids.insert(driver_blk_id).second) {
            break;
        }

        root_blk_id = driver_blk_id;
    }

    return root_blk_id;
}

/**
 * This function takes an input pin to a root (has no parent block) pb_graph_node
 * an returns a vector of all the output pins that are reachable from this input
 * pin and have the same packing pattern
 */

static std::vector<t_pb_graph_pin*> find_end_of_path(t_pb_graph_pin* input_pin, int pattern_index) {
    // Enforce some constraints on the function

    // 1) the start of the path should be at the input of the root block
    VTR_ASSERT(input_pin->is_root_block_pin());

    // 2) this pin is an input pin to the root block
    VTR_ASSERT(input_pin->num_input_edges == 0);

    // create a queue of pin pointers for the breadth first search
    std::queue<t_pb_graph_pin*> pins_queue;

    // add the input pin to the queue
    pins_queue.push(input_pin);

    // found reachable output pins
    std::vector<t_pb_graph_pin*> reachable_pins;

    // do breadth first search till all connected
    // pins are explored
    while (!pins_queue.empty()) {
        // get the first pin in the queue
        t_pb_graph_pin* current_pin = pins_queue.front();

        // remove pin from queue
        pins_queue.pop();

        // expand search from current pin
        expand_search(current_pin, pins_queue, pattern_index);

        // if this is an output pin of a root block
        // add to reachable output pins
        if (current_pin->is_root_block_pin()
            && current_pin->num_output_edges == 0) {
            reachable_pins.push_back(current_pin);
        }
    }

    return reachable_pins;
}

static void expand_search(const t_pb_graph_pin* input_pin, std::queue<t_pb_graph_pin*>& pins_queue, const int pattern_index) {
    // If not a primitive input pin (has output edges)
    // -----------------------------------------------

    // iterate over all output edges at this pin
    for (int iedge = 0; iedge < input_pin->num_output_edges; iedge++) {
        const t_pb_graph_edge* pin_edge = input_pin->output_edges[iedge];
        // if this edge is not annotated with this pattern and its pattern cannot be inferred, ignore it.
        if (!pin_edge->annotated_with_pattern(pattern_index) && !pin_edge->infer_pattern) {
            continue;
        }

        // this edge either matched the pack pattern or its pack pattern could be inferred
        // add the pin of that edge to the pins_queue
        pins_queue.push(pin_edge->output_pin());

    } // End for pin edges

    // If a primitive input pin
    // ------------------------

    // if this is an input pin to a primitive, it won't have
    // output edges so the previous for loop won't be entered
    if (input_pin->is_primitive_pin() && input_pin->num_output_edges == 0) {
        // iterate over the output ports of the primitive
        const t_pb_graph_node* pin_pb_graph_node = input_pin->parent_node;
        for (int iport = 0; iport < pin_pb_graph_node->num_output_ports; iport++) {
            // iterate over the pins of each port
            const int port_pins = pin_pb_graph_node->num_output_pins[iport];
            for (int ipin = 0; ipin < port_pins; ipin++) {
                // add primitive output pins to pins_queue to be explored
                pins_queue.push(&pin_pb_graph_node->pins_by_output_port[iport][ipin]);
            }
        }
    }

    // If this is a root block output pin
    // ----------------------------------

    // No expansion will happen in this case
}

/**
 *  This function takes a chain pack pattern and a root pb_block
 *  containing this pattern. Then searches for all the input pins of this
 *  pb_block that are annotated with this pattern. The function then
 *  identifies whether those inputs represent different starting point for
 *  this pattern or are all required for building this pattern.
 *
 *  If this inputs represent different starting point for this pattern, it
 *  means that in this pb_block there exist multiple chains that are exactly
 *  the same. For example an architecture that has two separate adder chains
 *  behaving exactly the same but are totally separate from each other.
 *
 *                        cin[0] cin[1]
 *                       ---|------|---
 *                       | ---    --- |
 *                       | | |    | |<|---- Full Adder
 *                       | ---    --- |
 *   Pb_block ---------> |  |      |<-|---- Second Adder chain
 *                       |  .      .  |
 *                       |  .      .  |
 *                       |  |<-----|--|---- First Adder chain
 *                       | ---    --- |
 *                       | | |    | | |
 *                       | ---    --- |
 *                       ---|------|---
 *                       cout[0] cout[1]
 *
 *  In this case, the chain_root_pin array of the pack pattern is updated
 *  with all the pin that represent a starting point for this pattern.
 */
static void find_all_equivalent_chains(t_pack_patterns* chain_pattern, const t_pb_graph_node* root_block) {
    // this vector will be updated with all root_block input
    // pins that are annotated with this chain pattern
    std::vector<t_pb_graph_pin*> chain_input_pins;

    // iterate over all the input pins of the root_block and populate
    // the chain_input_pins vector
    for (int iports = 0; iports < root_block->num_input_ports; iports++) {
        for (int ipins = 0; ipins < root_block->num_input_pins[iports]; ipins++) {
            t_pb_graph_pin& input_pin = root_block->pins_by_input_port[iports][ipins];
            for (int iedge = 0; iedge < input_pin.num_output_edges; iedge++) {
                if (input_pin.output_edges[iedge]->belongs_to_pattern(chain_pattern->index)) {
                    chain_input_pins.push_back(&input_pin);
                }
            }
        }
    }

    // if this chain has only one cluster input, then
    // there is no need to proceed with the search
    if (chain_input_pins.size() == 1) {
        update_chain_root_pins(chain_pattern, chain_input_pins);
        return;
    }

    // find the root block output pins reachable when starting from the chain_input_pins
    // found before following the edges that are annotated with the given pack_pattern
    std::vector<std::vector<t_pb_graph_pin*>> reachable_pins;

    for (t_pb_graph_pin* pin_ptr : chain_input_pins) {
        std::vector<t_pb_graph_pin*> reachable_output_pins = find_end_of_path(pin_ptr, chain_pattern->index);
        // sort the reachable output pins to compare them later using set_intersection
        std::ranges::stable_sort(reachable_output_pins);
        reachable_pins.push_back(std::move(reachable_output_pins));
    }

    // Search for intersections between reachable pins. Intersection
    // between reachable indicates that found chain_input_pins
    // represent a single chain pattern and not multiple similar
    // chain patterns with multiple starting locations.
    std::vector<t_pb_graph_pin*> intersection;
    for (size_t i = 0; i < reachable_pins.size() - 1; i++) {
        for (size_t j = 1; j < reachable_pins.size(); j++) {
            std::set_intersection(reachable_pins[i].begin(), reachable_pins[i].end(),
                                  reachable_pins[j].begin(), reachable_pins[j].end(),
                                  std::back_inserter(intersection));
            if (intersection.size()) break;
        }
        if (intersection.size()) break;
    }

    // if there are no intersections between the reachable pins,
    // this each input pin represents a separate chain of type
    // chain_pattern. Else, they are all representing the same
    // chain.
    if (intersection.empty()) {
        // update the chain_root_pin array of the chain_pattern
        // with all the possible starting points of the chain.
        update_chain_root_pins(chain_pattern, chain_input_pins);
    }
}

/**
 *  This function takes a chain pack pattern and a vector of pin
 *  pointers that represent the root pb block input pins that can connect
 *  a chain to the previous pb block. The function uses the pin pointers
 *  to find the primitive input pin connected to them and updates
 *  the chain_root_pin array with this those pointers
 *  Side Effect: Updates the chain_root_pins array of the input chain_pattern
 */
static void update_chain_root_pins(t_pack_patterns* chain_pattern,
                                   const std::vector<t_pb_graph_pin*>& chain_input_pins) {
    std::vector<std::vector<t_pb_graph_pin*>> primitive_input_pins;

    std::unordered_set<const t_pb_type*> pattern_blocks = get_pattern_blocks(*chain_pattern);
    for (t_pb_graph_pin* pin_ptr : chain_input_pins) {
        std::vector<t_pb_graph_pin*> connected_primitive_pins;
        get_all_connected_primitive_pins(pin_ptr, pattern_blocks, connected_primitive_pins);

        /**
         * It is required that the chain pins are connected inside a complex
         * block. Although it is allowed to have them disconnected in some
         * modes of the block provided that there is always at least one mode
         * that has them connected inside. The following assert checks for
         * that.
         */
        VTR_ASSERT(connected_primitive_pins.size());

        primitive_input_pins.push_back(std::move(connected_primitive_pins));
    }

    chain_pattern->chain_root_pins = primitive_input_pins;
}

/**
 *  This function takes a pin as an input an does a depth first search on all the output edges
 *  of this pin till it finds all the primitive input pins connected to this pin. For example,
 *  if the input pin given to this function is the Cin pin of the cluster. This pin will return
 *  the Cin pin of all the adder primitives connected to this pin. Which is for typical architectures
 *  will be only one pin connected to the very first adder in the cluster.
 */
static void get_all_connected_primitive_pins(const t_pb_graph_pin* cluster_input_pin,
                                             const std::unordered_set<const t_pb_type*>& pattern_blocks,
                                             std::vector<t_pb_graph_pin*>& connected_primitive_pins) {
    /* Skip pins for modes that are disabled for packing*/
    if ((nullptr != cluster_input_pin->parent_node->pb_type->parent_mode)
        && (true == cluster_input_pin->parent_node->pb_type->parent_mode->disable_packing)) {
        return;
    }

    for (int iedge = 0; iedge < cluster_input_pin->num_output_edges; iedge++) {
        const t_pb_graph_edge* output_edge = cluster_input_pin->output_edges[iedge];
        t_pb_graph_pin* out_pin = output_edge->output_pin();
        if (out_pin->is_primitive_pin()) {
            // Add the output pin to the vector only if it belongs to a pb_type registered in the pattern_blocks set
            if (pattern_blocks.find(out_pin->parent_node->pb_type) != pattern_blocks.end()) {
                connected_primitive_pins.push_back(out_pin);
            }
        } else {
            get_all_connected_primitive_pins(out_pin, pattern_blocks, connected_primitive_pins);
        }
    }
}

/**
 * This function initializes the chain info data structure of the molecule.
 * If this is the furthest molecule up the chain, the chain_info data
 * structure is created. Otherwise, the input pack_molecule is set to
 * point to the same chain_info of the molecule feeding it
 *
 * Limitation: This function assumes that the molecules of a chain are
 * created and fed to this function in order. Meaning the first molecule
 * fed to the function should be the furthest molecule up the chain.
 * The second one should should be the molecule directly after that one
 * and so on.
 */
static void init_molecule_chain_info(const AtomBlockId blk_id,
                                     t_pack_molecule& molecule,
                                     const vtr::vector_map<PackMoleculeId, t_pack_molecule>& pack_molecules,
                                     const std::multimap<AtomBlockId, PackMoleculeId>& atom_molecules,
                                     vtr::vector<MoleculeChainId, t_chain_info>& chain_info,
                                     const AtomNetlist& atom_nlist) {
    // the input molecule to this function should have a pack
    // pattern assigned to it and the input block should be valid
    VTR_ASSERT(molecule.pack_pattern && blk_id);

    t_pb_graph_pin* root_ipin = molecule.pack_pattern->chain_root_pins[0][0];
    const t_model_ports* model_pin = root_ipin->port->model_port;
    int pin_bit = root_ipin->pin_number;

    // find the atom driving the chain input pin of this atom
    AtomBlockId driver_atom_id = atom_nlist.find_atom_pin_driver(blk_id, model_pin, pin_bit);

    // find the molecule this driver atom is mapped to
    auto itr = atom_molecules.find(driver_atom_id);

    // The driver continues a chain only if it is part of a chain molecule. A
    // pack pattern which is tried before this chain pattern can have put the
    // driver into a molecule that is not a chain.
    bool is_driver_in_chain = driver_atom_id && itr != atom_molecules.end()
                              && pack_molecules[itr->second].chain_id.is_valid();

    // if this is the first molecule to be created for this chain
    // initialize the chain info data structure. This is the case
    // if either there is no driver to the block input pin or
    // if the driver is not part of a chain molecule
    if (!is_driver_in_chain) {
        MoleculeChainId new_chain_id = MoleculeChainId(chain_info.size());
        t_chain_info new_chain_info;
        new_chain_info.is_long_chain = false;
        chain_info.push_back(std::move(new_chain_info));
        molecule.chain_id = new_chain_id;
    } else {
        // this is not the first molecule to be created for this chain
        // molecule driving blk_id
        PackMoleculeId prev_molecule_id = itr->second;
        VTR_ASSERT(prev_molecule_id.is_valid());
        const t_pack_molecule& prev_molecule = pack_molecules[prev_molecule_id];
        // molecule should have chain_info associated with it
        VTR_ASSERT(prev_molecule.chain_id.is_valid());
        // this molecule is now known to belong to a long chain
        chain_info[prev_molecule.chain_id].is_long_chain = true;
        // this new molecule should share the same chain
        molecule.chain_id = prev_molecule.chain_id;
    }
}

/**
 * This function prints all the starting points of the carry chains in the architecture
 */
static void print_chain_starting_points(t_pack_patterns* chain_pattern) {
    const std::vector<std::vector<t_pb_graph_pin*>>& chain_root_pins = chain_pattern->chain_root_pins;

    VTR_LOGV(chain_root_pins.size() > 1, "\nThere are %zu independent chains for chain pattern \"%s\":\n",
             chain_pattern->chain_root_pins.size(), chain_pattern->name.c_str());
    VTR_LOGV(chain_root_pins.size() == 1, "\nThere is one chain in this architecture called \"%s\" with the following starting points:\n", chain_pattern->name.c_str());

    size_t chainId = 0;
    for (const std::vector<t_pb_graph_pin*>& chain : chain_root_pins) {
        VTR_LOGV(chain_root_pins.size() > 1 && chain.size() > 1, "\n There are %zu starting points for chain id #%zu:\n", chain.size(), chainId++);
        VTR_LOGV(chain_root_pins.size() > 1 && chain.size() == 1, "\n There is 1 starting point for chain id #%zu:\n", chainId++);
        for (const t_pb_graph_pin* pin_ptr : chain) {
            VTR_LOG("\t%s\n", pin_ptr->to_string().c_str());
        }
    }

    VTR_LOG("\n");
}

Prepacker::Prepacker(const AtomNetlist& atom_nlist,
                     const LogicalModels& models,
                     const std::vector<t_logical_block_type>& logical_block_types,
                     const UserRelativeMacros& relative_macros) {
    vtr::ScopedStartFinishTimer prepacker_timer("Prepacker");

    // Allocate the pack patterns from the logical block types.
    list_of_pack_patterns = alloc_and_load_pack_patterns(logical_block_types);
    for (t_pack_patterns& pack_pattern : list_of_pack_patterns) {
        if (pack_pattern.is_chain) {
            print_chain_starting_points(&pack_pattern);
        }
    }
    // Use the pack patterns to allocate and load the pack molecules.
    std::multimap<AtomBlockId, PackMoleculeId> atom_molecules_multimap;
    expected_lowest_cost_pb_gnode.resize(atom_nlist.blocks().size(), nullptr);
    alloc_and_load_pack_molecules(atom_molecules_multimap,
                                  atom_nlist,
                                  models,
                                  logical_block_types,
                                  relative_macros);

    // The multimap is a legacy thing. Since blocks can be part of multiple pack
    // patterns, during prepacking a block may be contained within multiple
    // molecules. However, by the end of prepacking, molecules should be
    // combined such that each block is contained in one and only one molecule.
    atom_molecule_.resize(atom_nlist.blocks().size(), PackMoleculeId::INVALID());
    for (AtomBlockId blk_id : atom_nlist.blocks()) {
        // Every atom block should be packed into a single molecule (no more
        // or less).
        VTR_ASSERT(atom_molecules_multimap.count(blk_id) == 1);
        atom_molecule_[blk_id] = atom_molecules_multimap.find(blk_id)->second;
    }
}

// TODO: Since this is constant per molecule, it may make sense to precompute
//       this information and store it in the prepacker class. This may be
//       expensive to calculate for large molecules.
t_molecule_stats Prepacker::calc_molecule_stats(PackMoleculeId molecule_id,
                                                const AtomNetlist& atom_nlist,
                                                const LogicalModels& models) const {
    VTR_ASSERT(molecule_id.is_valid());
    t_molecule_stats molecule_stats;

    const t_pack_molecule& molecule = pack_molecules_[molecule_id];

    //Calculate the number of available pins on primitives within the molecule
    for (AtomBlockId blk : molecule.atom_block_ids) {
        if (!blk) continue;

        ++molecule_stats.num_blocks; //Record number of valid blocks in molecule

        LogicalModelId model_id = atom_nlist.block_model(blk);
        const t_model& model = models.get_model(model_id);

        for (const t_model_ports* input_port = model.inputs; input_port != nullptr; input_port = input_port->next) {
            molecule_stats.num_input_pins += input_port->size;
        }

        for (const t_model_ports* output_port = model.outputs; output_port != nullptr; output_port = output_port->next) {
            molecule_stats.num_output_pins += output_port->size;
        }
    }
    molecule_stats.num_pins = molecule_stats.num_input_pins + molecule_stats.num_output_pins;

    //Calculate the number of externally used pins
    std::set<AtomBlockId> molecule_atoms(molecule.atom_block_ids.begin(), molecule.atom_block_ids.end());
    for (AtomBlockId blk : molecule.atom_block_ids) {
        if (!blk) continue;

        for (AtomPinId pin : atom_nlist.block_pins(blk)) {
            AtomNetId net = atom_nlist.pin_net(pin);

            PinType pin_type = atom_nlist.pin_type(pin);
            if (pin_type == PinType::SINK) {
                AtomBlockId driver_blk = atom_nlist.net_driver_block(net);

                if (molecule_atoms.count(driver_blk)) {
                    //Pin driven by a block within the molecule
                    //Does not count as an external connection
                } else {
                    //Pin driven by a block outside the molecule
                    ++molecule_stats.num_used_ext_inputs;
                }

            } else {
                VTR_ASSERT(pin_type == PinType::DRIVER);

                bool net_leaves_molecule = false;
                for (AtomPinId sink_pin : atom_nlist.net_sinks(net)) {
                    AtomBlockId sink_blk = atom_nlist.pin_block(sink_pin);

                    if (!molecule_atoms.count(sink_blk)) {
                        //There is at least one sink outside of the current molecule
                        net_leaves_molecule = true;
                        break;
                    }
                }

                //We assume that any fanout occurs outside of the molecule, hence we only
                //count one used output (even if there are multiple sinks outside the molecule)
                if (net_leaves_molecule) {
                    ++molecule_stats.num_used_ext_outputs;
                }
            }
        }
    }
    molecule_stats.num_used_ext_pins = molecule_stats.num_used_ext_inputs + molecule_stats.num_used_ext_outputs;

    return molecule_stats;
}

t_molecule_external_nets Prepacker::calc_molecule_external_nets(
    PackMoleculeId molecule_id,
    const AtomNetlist& atom_nlist) const {

    VTR_ASSERT(molecule_id.is_valid());

    t_molecule_external_nets external_nets;

    const t_pack_molecule& molecule = pack_molecules_[molecule_id];

    // Set of all atoms in this molecule
    std::unordered_set<AtomBlockId> mol_atoms(
        molecule.atom_block_ids.begin(),
        molecule.atom_block_ids.end());

    // Returns true if the net has at least one sink outside the molecule.
    auto net_leaves_molecule = [&](AtomNetId net) -> bool {
        if (!net)
            return false;
        for (AtomPinId sink_pin : atom_nlist.net_sinks(net)) {
            AtomBlockId sink_block = atom_nlist.pin_block(sink_pin);
            if (!mol_atoms.count(sink_block))
                return true;
        }
        return false;
    };

    for (AtomBlockId atom_blk_id : molecule.atom_block_ids) {
        if (!atom_blk_id)
            continue;

        // Clock pins are sinks; a net is external if its driver is outside the molecule.
        for (AtomPinId pin : atom_nlist.block_clock_pins(atom_blk_id)) {
            AtomNetId net = atom_nlist.pin_net(pin);
            if (!net)
                continue;
            AtomBlockId driver_block = atom_nlist.net_driver_block(net);
            if (!driver_block)
                continue;
            if (!mol_atoms.count(driver_block))
                external_nets.ext_clock_nets.insert(net);
        }

        // Input pins are sinks; a net is external if its driver is outside the molecule.
        for (AtomPinId pin : atom_nlist.block_input_pins(atom_blk_id)) {
            AtomNetId net = atom_nlist.pin_net(pin);
            if (!net)
                continue;
            AtomBlockId driver_block = atom_nlist.net_driver_block(net);
            if (!driver_block)
                continue;
            if (!mol_atoms.count(driver_block))
                external_nets.ext_input_nets.insert(net);
        }

        // Output pins are drivers; a net is external if any of its sinks are outside the molecule.
        for (AtomPinId pin : atom_nlist.block_output_pins(atom_blk_id)) {
            AtomNetId net = atom_nlist.pin_net(pin);
            if (!net)
                continue;
            if (net_leaves_molecule(net))
                external_nets.ext_output_nets.insert(net);
        }
    }

    return external_nets;
}

t_molecule_stats Prepacker::calc_max_molecule_stats(const AtomNetlist& atom_nlist, const LogicalModels& models) const {
    t_molecule_stats max_molecules_stats;
    for (PackMoleculeId molecule_id : molecules()) {
        //Calculate per-molecule statistics
        t_molecule_stats cur_molecule_stats = calc_molecule_stats(molecule_id, atom_nlist, models);

        //Record the maximums (member-wise) over all molecules
        max_molecules_stats.num_blocks = std::max(max_molecules_stats.num_blocks, cur_molecule_stats.num_blocks);

        max_molecules_stats.num_pins = std::max(max_molecules_stats.num_pins, cur_molecule_stats.num_pins);
        max_molecules_stats.num_input_pins = std::max(max_molecules_stats.num_input_pins, cur_molecule_stats.num_input_pins);
        max_molecules_stats.num_output_pins = std::max(max_molecules_stats.num_output_pins, cur_molecule_stats.num_output_pins);

        max_molecules_stats.num_used_ext_pins = std::max(max_molecules_stats.num_used_ext_pins, cur_molecule_stats.num_used_ext_pins);
        max_molecules_stats.num_used_ext_inputs = std::max(max_molecules_stats.num_used_ext_inputs, cur_molecule_stats.num_used_ext_inputs);
        max_molecules_stats.num_used_ext_outputs = std::max(max_molecules_stats.num_used_ext_outputs, cur_molecule_stats.num_used_ext_outputs);
    }

    return max_molecules_stats;
}

Prepacker::~Prepacker() {
    // When the prepacker is reset (or destroyed), clean up the internal data
    // members.
    free_list_of_pack_patterns(list_of_pack_patterns);
}

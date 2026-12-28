/* The XML parser processes an XML file into a tree data structure composed of
 * pugi::xml_nodes.  Each node represents an XML element.  For example
 * <a> <b/> </a> will generate two pugi::xml_nodes.  One called "a" and its
 * child "b".  Each pugi::xml_node can contain various XML data such as attribute
 * information and text content.  The XML parser provides several functions to
 * help the developer build, and traverse tree (this is also sometimes referred to
 * as the Document Object Model or DOM).
 *
 * For convenience, it often makes sense to use some wrapper functions (provided in
 * the pugiutil namespace of libvtrutil) which simplify loading an XML file and
 * error handling.
 *
 * The function pugiutil::load_xml() reads in an xml file.
 *
 * The function pugiutil::get_single_child() returns a child xml_node for a given parent
 * xml_node if there is a child which matches the name provided by the developer.
 *
 * The function pugiutil::get_attribute() is used to extract attributes from an
 * xml_node, returning a pugi::xml_attribute. xml_attribute objects support accessors
 * such as as_float(), as_int() to retrieve semantic values. See pugixml documentation
 * for more details.
 *
 * Architecture file checks already implemented (Daniel Chen):
 *		- Duplicate pb_types, pb_type ports, models, model ports,
 *			interconnects, interconnect annotations.
 *		- Port and pin range checking (port with 4 pins can only be
 *			accessed within [0:3].
 *		- LUT delay matrix size matches # of LUT inputs
 *		- Ensures XML tags are ordered.
 *		- Clocked primitives that have timing annotations must have a clock
 *			name matching the primitive.
 *		- Enforced VPR definition of LUT and FF must have one input port (n pins)
 *			and one output port(1 pin).
 *		- Checks file extension for blif and architecture xml file, avoid crashes if
 *			the two files are swapped on command line.
 *
 */
#include <charconv>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <sstream>
#include <algorithm>
#include <unordered_set>
#include <set>

#include "logic_types.h"
#include "physical_types.h"
#include "parse_switchblocks.h"
#include "physical_types_util.h"

#include "switchblock_types.h"
#include "vtr_assert.h"
#include "vtr_log.h"
#include "vtr_util.h"
#include "vtr_digest.h"
#include "vtr_token.h"
#include "vtr_bimap.h"
#include "vtr_expr_eval.h"

#include "arch_check.h"
#include "arch_error.h"
#include "arch_util.h"
#include "arch_types.h"

#include "read_xml_arch_file.h"
#include "read_xml_util.h"
#include "pugixml.hpp"
#include "pugixml_util.hpp"

#include "read_xml_arch_file_noc_tag.h"
#include "read_xml_arch_file_sg.h"
#include "read_xml_arch_file_interposer.h"
#include "read_xml_arch_file_direct_cut.h"
#include "read_xml_arch_file_vib.h"

#include "interposer_types.h"

using namespace std::string_literals;
using pugiutil::ReqOpt;

struct t_fc_override {
    std::string port_name;
    std::string seg_name;
    e_fc_value_type fc_value_type;
    float fc_value;
};

struct t_pin_counts {
    int input = 0;
    int output = 0;
    int clock = 0;

    int total() const {
        return input + output + clock;
    }
};

struct t_pin_locs {
  private:
    // Distribution must be set once for each physical tile type
    // and must be equal for each sub tile within a physical tile.
    bool distribution_set = false;

  public:
    e_pin_location_distr distribution = e_pin_location_distr::SPREAD;

    // [0..num_sub_tiles-1][0..width-1][0..height-1][0..3][0..num_tokens-1]
    vtr::NdMatrix<std::vector<std::string>, 4> assignments;

    bool is_distribution_set() const {
        return distribution_set;
    }

    void set_distribution() {
        VTR_ASSERT(distribution_set == false);
        distribution_set = true;
    }
};

/* Function prototypes */
/*   Populate data */
static void load_pin_loc(pugi::xml_node Locations,
                         t_physical_tile_type* type,
                         t_pin_locs* pin_locs,
                         const pugiutil::loc_data& loc_data,
                         const int num_of_avail_layer);
template<typename T>
static std::pair<int, int> process_pin_string(pugi::xml_node Locations,
                                              T type,
                                              const char* pin_loc_string,
                                              const pugiutil::loc_data& loc_data);
/**
 * @brief Parse the string to extract instance range, e.g., io[4:7] -> (4, 7)
 * If no instance range is explicitly defined, we assume the range of type capacity, i.e., (0, capacity - 1)
 */
static std::pair<int, int> process_instance_string(pugi::xml_node Locations,
                                                   const t_sub_tile& sub_tile,
                                                   const char* pin_loc_string,
                                                   const pugiutil::loc_data& loc_data);

/* Process XML hierarchy */
static void process_tiles(pugi::xml_node node,
                          std::vector<t_physical_tile_type>& physical_tile_types,
                          std::vector<t_logical_block_type>& logical_block_types,
                          const t_default_fc_spec& arch_def_fc,
                          t_arch& arch,
                          const pugiutil::loc_data& loc_data,
                          int num_of_avail_layer);

// TODO: Remove block_type_contains_blif_model / pb_type_contains_blif_model
// as part of
// https://github.com/verilog-to-routing/vtr-verilog-to-routing/issues/1193
static void mark_IO_types(std::vector<t_physical_tile_type>& physical_tile_types);

static void process_tile_props(pugi::xml_node node,
                               t_physical_tile_type* physical_tile_type,
                               const pugiutil::loc_data& loc_data);

static t_pin_counts process_sub_tile_ports(pugi::xml_node Parent,
                                           t_sub_tile* sub_tile,
                                           const pugiutil::loc_data& loc_data);

static void process_tile_port(pugi::xml_node node,
                              t_physical_tile_port* port,
                              const pugiutil::loc_data& loc_data);

static void process_tile_equivalent_sites(pugi::xml_node Parent,
                                          t_sub_tile* sub_tile,
                                          t_physical_tile_type* physical_tile_type,
                                          std::vector<t_logical_block_type>& logical_block_types,
                                          const pugiutil::loc_data& loc_data);
static void process_equivalent_site_direct_connection(pugi::xml_node Parent,
                                                      t_sub_tile* sub_tile,
                                                      t_physical_tile_type* physical_tile_type,
                                                      const t_logical_block_type* logical_block_type,
                                                      const pugiutil::loc_data& loc_data);
static void process_equivalent_site_custom_connection(pugi::xml_node Parent,
                                                      t_sub_tile* sub_tile,
                                                      t_physical_tile_type* physical_tile_type,
                                                      const t_logical_block_type* logical_block_type,
                                                      const std::string& site_name,
                                                      const pugiutil::loc_data& loc_data);
static void process_pin_locations(pugi::xml_node Locations,
                                  t_physical_tile_type* physical_tile_type,
                                  t_sub_tile* sub_tile,
                                  t_pin_locs* pin_locs,
                                  const pugiutil::loc_data& loc_data,
                                  const int num_of_avail_layer);

static void process_sub_tiles(pugi::xml_node node,
                              t_physical_tile_type* physical_tile_type,
                              std::vector<t_logical_block_type>& logical_block_types,
                              const std::vector<t_segment_inf>& segments,
                              const t_default_fc_spec& arch_def_fc,
                              const pugiutil::loc_data& loc_data,
                              int num_of_avail_layer);

/**
 * @brief Parses a <pb_type> tag and all <mode> and <pb_type> tags under it.
 *
 * @param Parent An XML node pointing to <pb_type> tag to be processed
 * @param pb_type To be filled by this function with parsed information
 * about the given pb_type
 * @param mode The parent mode of the pb_type to be processed. If the given
 * pb_type is the root, nullptr should be passed.
 * @param timing_enabled Determines whether timing-aware optimizations are enabled.
 * @param arch Contains high-level architecture information like models and
 * string interment storage.
 * @param loc_data Points to the location in the architecture file where the parser is reading.
 * @param pb_idx Used to assign unique values to index_in_logical_block field in
 * t_pb_type for all pb_types under a logical block type.
 */
static void process_pb_type(pugi::xml_node Parent,
                            t_pb_type* pb_type,
                            t_mode* mode,
                            bool timing_enabled,
                            const t_arch& arch,
                            const pugiutil::loc_data& loc_data,
                            int& pb_idx,
                            bool device_model_warnings);

static void process_pb_type_port(pugi::xml_node Parent,
                                 t_port* port,
                                 e_power_estimation_method power_method,
                                 const bool is_root_pb_type,
                                 const pugiutil::loc_data& loc_data);
static void process_pin_to_pin_annotations(pugi::xml_node parent,
                                           t_pin_to_pin_annotation* annotation,
                                           t_pb_type* parent_pb_type,
                                           const pugiutil::loc_data& loc_data);

/**
 * @brief Parses <interconnect> tags under a <mode> or <pb_type> tag.
 *
 * @param strings String internment storage used to store strings used
 * as keys and values in <metadata> tags under the given <interconnect> tag.
 * @param Parent An XML node pointing to <interconnect> tag to be processed
 * @param mode To be filled with interconnect-related information.
 * @param loc_data Points to the location in the architecture file where
 * the parser is reading.
 */
static void process_interconnect(vtr::string_internment& strings,
                                 pugi::xml_node Parent,
                                 t_mode* mode,
                                 const pugiutil::loc_data& loc_data);

/**
 * @brief Processes a <mode> tag under <pb_type> tag in the architecture file.
 * If a <pb_type> tag does not have any <mode> tags, a default mode is implied.
 *
 * @param Parent An XML node referring to either <mode> tag or <pb_type> tag.
 * It the XML node refers to <pb_type> tag, the mode is implied.
 * @param mode Mode information to be filled by this function.
 * @param timing_enabled Determines whether timing-aware optimizations are enabled.
 * @param arch Contains high-level architecture information like models and
 * string interment storage.
 * @param loc_data Points to the location in the architecture file where the parser is reading.
 * @param parent_pb_idx Used to assign unique values to index_in_logical_block field in
 * t_pb_type for all pb_types under a logical block type.
 */
static void process_mode(pugi::xml_node Parent,
                         t_mode* mode,
                         bool timing_enabled,
                         const t_arch& arch,
                         const pugiutil::loc_data& loc_data,
                         int& parent_pb_idx,
                         bool device_model_warnings);

static void process_fc_values(pugi::xml_node node, t_default_fc_spec& spec, const pugiutil::loc_data& loc_data);

/**
 * @brief Processes the <fc> XML node for a given sub-tile and initializes
 *        the Fc specifications for its pins.
 *
 * This function parses default Fc values and any <fc_override> tags defined
 * within the XML node, then applies them to all port/segment combinations
 * of the specified sub-tile. If no <fc> node is present, it falls back to
 * the architecture-wide default Fc specification. The resulting Fc settings
 * are stored in the given physical tile type.
 */
static void process_fc(pugi::xml_node node,
                       t_physical_tile_type* physical_tile_type,
                       const t_sub_tile& sub_tile,
                       t_pin_counts pin_counts,
                       const std::vector<t_segment_inf>& segments,
                       const t_default_fc_spec& arch_def_fc,
                       const pugiutil::loc_data& loc_data);

static t_fc_override process_fc_override(pugi::xml_node node, const pugiutil::loc_data& loc_data);

/**
 * @brief Processes optional <switchblock_locations> tag under a <tile> tag//
 *
 * @param switchblock_locations An XML node pointing to <switchblock_locations> tag
 * if it exists.
 * @param type To be filled with information extracted from the given
 * <switchblock_locations> tag. This function fills switchblock_locations and
 * switchblock_switch_overrides fields.
 * @param arch Used to find switchblock by name
 * @param loc_data Points to the location in the xml file where the parser is reading.
 */
static void process_switch_block_locations(pugi::xml_node switchblock_locations,
                                           t_physical_tile_type* type,
                                           const t_arch& arch,
                                           const pugiutil::loc_data& loc_data);

static e_fc_value_type string_to_fc_value_type(std::string_view str, pugi::xml_node node, const pugiutil::loc_data& loc_data);

/// Takes in node pointing to <chan_width_distr> and loads all the child type objects.
static void process_chan_width_distr(pugi::xml_node node,
                                     t_arch& arch,
                                     const pugiutil::loc_data& loc_data);

/// Takes in node within <chan_width_distr> and loads all the child type objects.
static void process_chan_width_distr_dir(pugi::xml_node node,
                                         t_chan* chan,
                                         const pugiutil::loc_data& loc_data);

static void process_models(pugi::xml_node node, t_arch* arch, const pugiutil::loc_data& loc_data, bool device_model_warnings);
static void process_model_ports(pugi::xml_node port_group, t_model& model, std::set<std::string>& port_names, const pugiutil::loc_data& loc_data);

/**
 * @brief Reads the output connections listed in combinational_sink_ports.
 *
 * A port name alone connects all bits. For example, "v[3:1]" connects bits
 * 3, 2, and 1, while "v[3]" connects only bit 3. List each port only once.
 */
static void process_model_port_combinational_sinks(pugi::xml_attribute attr,
                                                   pugi::xml_node port,
                                                   t_model_ports* model_port,
                                                   const pugiutil::loc_data& loc_data);
static void process_layout(pugi::xml_node node, t_arch* arch, const pugiutil::loc_data& loc_data, int& num_of_avail_layer);
static t_grid_def process_grid_layout(vtr::string_internment& strings, pugi::xml_node layout_type_tag, const pugiutil::loc_data& loc_data, t_arch* arch, int& num_of_avail_layer);
static void process_block_type_locs(t_grid_def& grid_def, int die_number, vtr::string_internment& strings, pugi::xml_node layout_block_type_tag, const pugiutil::loc_data& loc_data);

/**
 * @brief Checks the position, repeat and along_* formulas of a <direct_cut> in a fixed-size layout.
 *
 * Reports an architecture error if the (first) cut line is not strictly inside the device
 * (0 <= loc <= W-2 or H-2) or if a repeat period is not positive. Cuts through tiles larger
 * than 1x1 are reported later, when the device grid is built.
 */
static void check_fixed_layout_direct_cut(const t_direct_cut_inf& direct_cut,
                                          const t_grid_def& grid_def,
                                          const pugiutil::loc_data& loc_data);

/// Takes in node pointing to <device> and loads all the child type objects.
static void process_device(pugi::xml_node node,
                           t_arch& arch,
                           t_default_fc_spec& arch_def_fc,
                           const pugiutil::loc_data& loc_data);

/**
 * @brief Parses tags related to tileable rr graph under <device> tag in the architecture file.
 */
static void process_tileable_device_parameters(t_arch* arch, const pugiutil::loc_data& loc_data);

/**
 * @brief Parses <complexblocklist> tag in the architecture file.
 *
 * @param node The xml node referring to <complexblocklist> tag
 * @param logical_block_types This function fills this vector with all available
 * logical block types.
 * @param arch Used to access models and string internment storage.
 * @param timing_enabled Determines whether timing-aware optimizations are enabled.
 * @param loc_data Points to the location in the xml file where the parser is reading.
 */
static void process_complex_blocks(pugi::xml_node node,
                                   std::vector<t_logical_block_type>& logical_block_types,
                                   const t_arch& arch,
                                   bool timing_enabled,
                                   const pugiutil::loc_data& loc_data,
                                   bool device_model_warnings);

static std::vector<t_arch_switch_inf> process_switches(pugi::xml_node node,
                                                       const bool timing_enabled,
                                                       const pugiutil::loc_data& loc_data);

/**
 * @brief Processes the intrinsic delay (Tdel) of a <switch> and stores it in arch_switch.
 *
 * The delay can be given in one of these forms:
 * - A Tdel attribute on the switch: a fixed delay, used as both the min and max delay.
 * - A single <Tdel> child without num_inputs: a fixed delay (see process_switch_tdel_child_delays()).
 * - One or more <Tdel num_inputs="..."> children: a delay that depends on the switch fan-in.
 *
 * It is an error to give both the Tdel attribute and <Tdel> children, to mix a <Tdel>
 * child without num_inputs with any other <Tdel> child, or to give the same num_inputs twice.
 */
static void process_switch_tdel(pugi::xml_node node, const bool timing_enabled, t_arch_switch_inf& arch_switch, const pugiutil::loc_data& loc_data);

/**
 * @brief Reads the min and max delay of one <Tdel> child of a <switch>.
 *
 * Accepted forms:
 * - delay="float": min = max = delay.
 * - min="float" max="float": separate min and max delays.
 *
 * It is an error to give delay together with min or max, to give only one of min and max,
 * to give a negative min, or to give a min larger than max.
 *
 * @return The (min, max) delay pair.
 */
static std::pair<float, float> process_switch_tdel_child_delays(pugi::xml_node tdel_node, const pugiutil::loc_data& loc_data);

static std::vector<t_direct_inf> process_directs(pugi::xml_node Parent,
                                                 const std::vector<t_arch_switch_inf>& switches,
                                                 const pugiutil::loc_data& loc_data);

static void process_clock_metal_layers(pugi::xml_node parent,
                                       std::unordered_map<std::string, t_metal_layer>& metal_layers,
                                       const pugiutil::loc_data& loc_data);
static void process_clock_networks(pugi::xml_node parent,
                                   std::vector<t_clock_network_arch>& clock_networks,
                                   const std::vector<t_arch_switch_inf>& switches,
                                   t_arch* arch,
                                   pugiutil::loc_data& loc_data);
static void process_clock_switch_points(pugi::xml_node parent,
                                        t_clock_network_arch& clock_network,
                                        const std::vector<t_arch_switch_inf>& switches,
                                        pugiutil::loc_data& loc_data);
static void process_clock_switch_grid_points(pugi::xml_node parent,
                                             t_clock_network_arch& clock_network,
                                             const std::vector<t_arch_switch_inf>& switches,
                                             pugiutil::loc_data& loc_data);
static void process_clock_switch_grid_patterns(pugi::xml_node parent,
                                               t_clock_network_arch& clock_network,
                                               e_directionality directionality,
                                               t_arch* arch,
                                               pugiutil::loc_data& loc_data);
static void process_clock_routing(pugi::xml_node parent,
                                  std::vector<t_clock_connection_arch>& clock_connections,
                                  const std::vector<t_arch_switch_inf>& switches,
                                  const pugiutil::loc_data& loc_data);

static std::vector<t_segment_inf> process_segments(pugi::xml_node parent,
                                                   const std::vector<t_arch_switch_inf>& switches,
                                                   int num_layers,
                                                   const bool timing_enabled,
                                                   const bool switchblocklist_required,
                                                   const pugiutil::loc_data& loc_data);

static void process_switch_blocks(pugi::xml_node Parent, t_arch* arch, const pugiutil::loc_data& loc_data);
static void process_cb_sb(pugi::xml_node node, std::vector<bool>& list, const pugiutil::loc_data& loc_data);
static void process_power(pugi::xml_node parent,
                          t_power_arch* power_arch,
                          const pugiutil::loc_data& loc_data);

static void process_clocks(pugi::xml_node Parent, std::vector<t_clock_network>& clocks, const pugiutil::loc_data& loc_data);

static void process_pb_type_power_est_method(pugi::xml_node Parent, t_pb_type* pb_type, const pugiutil::loc_data& loc_data);
static void process_pb_type_port_power(pugi::xml_node Parent, t_port* port, e_power_estimation_method power_method, const pugiutil::loc_data& loc_data);

std::string inst_port_to_port_name(std::string inst_port);

static bool attribute_to_bool(const pugi::xml_node node,
                              const pugi::xml_attribute attr,
                              const pugiutil::loc_data& loc_data);

static e_side string_to_side(const std::string& side_str);

template<typename T>
static T* get_type_by_name(std::string_view type_name, std::vector<T>& types);

static void process_bend(pugi::xml_node node, t_segment_inf& segment, const int len, const pugiutil::loc_data& loc_data);

/*
 *
 *
 * External Function Implementations
 *
 *
 */

void xml_read_arch(std::string_view arch_file,
                   const bool timing_enabled,
                   t_arch* arch,
                   std::vector<t_physical_tile_type>& physical_tile_types,
                   std::vector<t_logical_block_type>& logical_block_types,
                   bool device_model_warnings) {
    if (!vtr::check_file_name_extension(arch_file, ".xml")) {
        VTR_LOG_WARN(
            "Architecture file '%s' may be in incorrect format. "
            "Expecting .xml format for architecture files.\n",
            arch_file.data());
    }

    // Create a unique identifier for this architecture file based on it's contents
    arch->architecture_id = vtr::secure_digest_file(arch_file);

    // Parse the file
    try {
        ReqOpt SWITCHBLOCKLIST_REQD;
        ReqOpt POWER_REQD;
        t_default_fc_spec arch_def_fc;
        pugi::xml_document doc;
        pugi::xml_node next;
        pugiutil::loc_data loc_data = pugiutil::load_xml(doc, arch_file.data());

        set_arch_file_name(arch_file.data());

        // Root node should be architecture
        auto architecture = get_single_child(doc, "architecture", loc_data);

        /* TODO: do version processing properly with string delimiting on the . */
#if 0
        char* prop = get_attribute(architecture, "version", loc_data, ReqOpt::OPTIONAL).as_string(NULL);
        if (prop != NULL) {
            if (atof(prop) > atof(VPR_VERSION)) {
                VTR_LOG_WARN( "This architecture version is for VPR %f while your current VPR version is " VPR_VERSION ", compatibility issues may arise\n",
                        atof(prop));
            }
        }
#endif

        // Process models
        next = get_single_child(architecture, "models", loc_data);
        process_models(next, arch, loc_data, device_model_warnings);

        // Process layout
        int num_of_avail_layers = 0;
        next = get_single_child(architecture, "layout", loc_data);
        process_layout(next, arch, loc_data, num_of_avail_layers);

        // Process vib_layout
        next = get_single_child(architecture, "vib_layout", loc_data, ReqOpt::OPTIONAL);
        if (next) {
            process_vib_layout(next, arch, loc_data);
        }

        // Process device
        next = get_single_child(architecture, "device", loc_data);
        process_device(next, *arch, arch_def_fc, loc_data);

        // Process switches
        next = get_single_child(architecture, "switchlist", loc_data);
        arch->switches = process_switches(next, timing_enabled, loc_data);

        // Process switchblocks. This depends on switches
        bool switchblocklist_required = (arch->sb_type == e_switch_block_type::CUSTOM); // require this section only if custom switchblocks are used
        SWITCHBLOCKLIST_REQD = BoolToReqOpt(switchblocklist_required);

        // Process segments. This depends on switches
        next = get_single_child(architecture, "segmentlist", loc_data);
        arch->Segments = process_segments(next, arch->switches, num_of_avail_layers, timing_enabled, switchblocklist_required, loc_data);

        next = get_single_child(architecture, "switchblocklist", loc_data, SWITCHBLOCKLIST_REQD);
        if (next) {
            process_switch_blocks(next, arch, loc_data);
        }

        // Process logical block types
        next = get_single_child(architecture, "complexblocklist", loc_data);
        process_complex_blocks(next, logical_block_types, *arch, timing_enabled, loc_data, device_model_warnings);

        // Process logical block types
        next = get_single_child(architecture, "tiles", loc_data);
        process_tiles(next, physical_tile_types, logical_block_types, arch_def_fc, *arch, loc_data, num_of_avail_layers);

        // Link Physical Tiles with Logical Blocks
        link_physical_logical_types(physical_tile_types, logical_block_types);

        // Process directs
        next = get_single_child(architecture, "directlist", loc_data, ReqOpt::OPTIONAL);
        if (next) {
            arch->directs = process_directs(next, arch->switches, loc_data);
        }

        // Now that both the <layout> and the <directlist> are read, resolve the direct
        // names listed by <direct_cut> tags to direct indices (and check they all exist)
        resolve_direct_cut_names(arch->grid_layouts, arch->directs, loc_data.filename_c_str());

        // Process vib_arch
        next = get_single_child(architecture, "vib_arch", loc_data, ReqOpt::OPTIONAL);
        if (next) {
            process_vib_arch(next, arch, loc_data);
        }

        // Process Clock Networks
        next = get_single_child(architecture, "clocknetworks", loc_data, ReqOpt::OPTIONAL);
        if (next) {
            std::vector<std::string> expected_children = {"metal_layers", "clock_network", "clock_routing"};
            expect_only_children(next, expected_children, loc_data);

            process_clock_metal_layers(next, arch->clock_arch.clock_metal_layers, loc_data);

            process_clock_networks(next,
                                   arch->clock_arch.clock_networks_arch,
                                   arch->switches,
                                   arch,
                                   loc_data);

            process_clock_routing(next,
                                  arch->clock_arch.clock_connections_arch,
                                  arch->switches,
                                  loc_data);
        }

        // Process architecture power information

        // If arch->power has been initialized, meaning the user has requested power estimation,
        // then the power architecture information is required.
        if (arch->power) {
            POWER_REQD = ReqOpt::REQUIRED;
        } else {
            POWER_REQD = ReqOpt::OPTIONAL;
        }

        next = get_single_child(architecture, "power", loc_data, POWER_REQD);
        if (next) {
            if (arch->power) {
                process_power(next, arch->power, loc_data);
            } else {
                // This information still needs to be read, even if it is just thrown away.
                t_power_arch* power_arch_fake = new t_power_arch();
                process_power(next, power_arch_fake, loc_data);
                delete power_arch_fake;
            }
        }

        // Process Clocks
        next = get_single_child(architecture, "clocks", loc_data, POWER_REQD);
        if (next) {
            if (arch->clocks) {
                process_clocks(next, *arch->clocks, loc_data);
            } else {
                // This information still needs to be read, even if it is just thrown away.
                std::vector<t_clock_network> clocks_fake;
                process_clocks(next, clocks_fake, loc_data);
            }
        }

        // process NoC (optional)
        next = get_single_child(architecture, "noc", loc_data, pugiutil::OPTIONAL);
        if (next) {
            process_noc_tag(next, arch, loc_data);
        }

        // Process scatter-gather patterns (optional)
        next = get_single_child(architecture, "scatter_gather_list", loc_data, pugiutil::OPTIONAL);
        if (next) {
            process_sg_tag(next, arch, loc_data, arch->switches, physical_tile_types);
        }

        SyncModelsPbTypes(arch, logical_block_types);
        check_models(arch);

        mark_IO_types(physical_tile_types);
    } catch (pugiutil::XmlError& e) {
        archfpga_throw(arch_file.data(), e.line(), e.what());
    }
}

/*
 *
 *
 * File-scope function implementations
 *
 *
 */

static void load_pin_loc(pugi::xml_node Locations,
                         t_physical_tile_type* type,
                         t_pin_locs* pin_locs,
                         const pugiutil::loc_data& loc_data,
                         const int num_of_avail_layer) {
    type->pin_width_offset.resize(type->num_pins, 0);
    type->pin_height_offset.resize(type->num_pins, 0);

    std::vector<int> physical_pin_counts(type->num_pins, 0);
    if (pin_locs->distribution == e_pin_location_distr::SPREAD) {
        // Evenly distribute pins starting at bottom left corner

        int num_sides = 4 * (type->width * type->height);
        int side_index = 0;
        int count = 0;
        for (e_side side : TOTAL_2D_SIDES) {
            for (int width = 0; width < type->width; ++width) {
                for (int height = 0; height < type->height; ++height) {
                    for (int pin_offset = 0; pin_offset < (type->num_pins / num_sides) + 1; ++pin_offset) {
                        int pin_num = side_index + pin_offset * num_sides;
                        if (pin_num < type->num_pins) {
                            type->pinloc[width][height][side][pin_num] = true;
                            type->pin_width_offset[pin_num] += width;
                            type->pin_height_offset[pin_num] += height;
                            physical_pin_counts[pin_num] += 1;
                            count++;
                        }
                    }
                    side_index++;
                }
            }
        }
        VTR_ASSERT(side_index == num_sides);
        VTR_ASSERT(count == type->num_pins);
    } else if (pin_locs->distribution == e_pin_location_distr::PERIMETER) {
        // Add one pin at-a-time to perimeter sides in round-robin order
        int ipin = 0;
        while (ipin < type->num_pins) {
            for (int width = 0; width < type->width; ++width) {
                for (int height = 0; height < type->height; ++height) {
                    for (e_side side : TOTAL_2D_SIDES) {
                        if (((width == 0 && side == LEFT)
                             || (height == type->height - 1 && side == TOP)
                             || (width == type->width - 1 && side == RIGHT)
                             || (height == 0 && side == BOTTOM))
                            && ipin < type->num_pins) {
                            //On a side, with pins still to allocate

                            type->pinloc[width][height][side][ipin] = true;
                            type->pin_width_offset[ipin] += width;
                            type->pin_height_offset[ipin] += height;
                            physical_pin_counts[ipin] += 1;
                            ++ipin;
                        }
                    }
                }
            }
        }
        VTR_ASSERT(ipin == type->num_pins);

    } else if (pin_locs->distribution == e_pin_location_distr::SPREAD_INPUTS_PERIMETER_OUTPUTS) {
        // Collect the sets of block input/output pins
        std::vector<int> input_pins;
        std::vector<int> output_pins;
        for (int pin_num = 0; pin_num < type->num_pins; ++pin_num) {
            e_pin_type class_type = get_pin_type_from_pin_physical_num(type, pin_num);

            if (class_type == e_pin_type::RECEIVER) {
                input_pins.push_back(pin_num);
            } else {
                VTR_ASSERT(class_type == e_pin_type::DRIVER);
                output_pins.push_back(pin_num);
            }
        }

        // Allocate the inputs one pin at-a-time in a round-robin order to all sides
        size_t ipin = 0;
        while (ipin < input_pins.size()) {
            for (int width = 0; width < type->width; ++width) {
                for (int height = 0; height < type->height; ++height) {
                    for (e_side side : TOTAL_2D_SIDES) {
                        if (ipin < input_pins.size()) {
                            // Pins still to allocate

                            int pin_num = input_pins[ipin];

                            type->pinloc[width][height][side][pin_num] = true;
                            type->pin_width_offset[pin_num] += width;
                            type->pin_height_offset[pin_num] += height;
                            physical_pin_counts[pin_num] += 1;
                            ++ipin;
                        }
                    }
                }
            }
        }
        VTR_ASSERT(ipin == input_pins.size());

        // Allocate the outputs one pin at-a-time to perimeter sides in round-robin order
        ipin = 0;
        while (ipin < output_pins.size()) {
            for (int width = 0; width < type->width; ++width) {
                for (int height = 0; height < type->height; ++height) {
                    for (e_side side : TOTAL_2D_SIDES) {
                        if (((width == 0 && side == LEFT)
                             || (height == type->height - 1 && side == TOP)
                             || (width == type->width - 1 && side == RIGHT)
                             || (height == 0 && side == BOTTOM))
                            && ipin < output_pins.size()) {
                            //On a perimeter side, with pins still to allocate

                            int pin_num = output_pins[ipin];

                            type->pinloc[width][height][side][pin_num] = true;
                            type->pin_width_offset[pin_num] += width;
                            type->pin_height_offset[pin_num] += height;
                            physical_pin_counts[pin_num] += 1;
                            ++ipin;
                        }
                    }
                }
            }
        }
        VTR_ASSERT(ipin == output_pins.size());

    } else {
        VTR_ASSERT(pin_locs->distribution == e_pin_location_distr::CUSTOM);
        for (auto& sub_tile : type->sub_tiles) {
            int sub_tile_index = sub_tile.index;
            int sub_tile_capacity = sub_tile.capacity.total();

            for (int layer = 0; layer < num_of_avail_layer; ++layer) {
                for (int width = 0; width < type->width; ++width) {
                    for (int height = 0; height < type->height; ++height) {
                        for (e_side side : TOTAL_2D_SIDES) {
                            for (const std::string& token : pin_locs->assignments[sub_tile_index][width][height][side]) {
                                auto pin_range = process_pin_string<t_sub_tile*>(Locations,
                                                                                 &sub_tile,
                                                                                 token.c_str(),
                                                                                 loc_data);
                                // Get the offset in the capacity range
                                auto [capacity_range_low, capacity_range_high] = process_instance_string(Locations,
                                                                                                         sub_tile,
                                                                                                         token.c_str(),
                                                                                                         loc_data);
                                VTR_ASSERT_MSG(capacity_range_low <= capacity_range_high,
                                               vtr::string_fmt("Capacity range is out of bounds: capacity_range_low: %d, "
                                                               "capacity_range_high: %d",
                                                               capacity_range_low,
                                                               capacity_range_high)
                                                   .c_str());
                                VTR_ASSERT_MSG(0 <= capacity_range_low && capacity_range_high < sub_tile_capacity,
                                               vtr::string_fmt("Capacity range is out of bounds: capacity_range_low: %d, "
                                                               "capacity_range_high: %d, sub_tile_capacity: %d",
                                                               capacity_range_low,
                                                               capacity_range_high,
                                                               sub_tile_capacity)
                                                   .c_str());
                                for (int pin_num = pin_range.first; pin_num < pin_range.second; ++pin_num) {
                                    VTR_ASSERT(pin_num < (int)sub_tile.sub_tile_to_tile_pin_indices.size() / sub_tile_capacity);
                                    for (int capacity = capacity_range_low; capacity <= capacity_range_high; ++capacity) {
                                        int sub_tile_pin_index = pin_num + capacity * sub_tile.num_phy_pins / sub_tile_capacity;
                                        int physical_pin_index = sub_tile.sub_tile_to_tile_pin_indices[sub_tile_pin_index];
                                        type->pinloc[width][height][side][physical_pin_index] = true;
                                        type->pin_width_offset[physical_pin_index] += width;
                                        type->pin_height_offset[physical_pin_index] += height;
                                        physical_pin_counts[physical_pin_index] += 1;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    for (int ipin = 0; ipin < type->num_pins; ++ipin) {
        VTR_ASSERT(physical_pin_counts[ipin] >= 1);

        type->pin_width_offset[ipin] /= physical_pin_counts[ipin];
        type->pin_height_offset[ipin] /= physical_pin_counts[ipin];

        VTR_ASSERT(type->pin_width_offset[ipin] >= 0 && type->pin_width_offset[ipin] < type->width);
        VTR_ASSERT(type->pin_height_offset[ipin] >= 0 && type->pin_height_offset[ipin] < type->height);
    }
}

static std::pair<int, int> process_instance_string(pugi::xml_node Locations,
                                                   const t_sub_tile& sub_tile,
                                                   const char* pin_loc_string,
                                                   const pugiutil::loc_data& loc_data) {
    Tokens tokens(pin_loc_string);

    size_t token_index = 0;
    t_token token = tokens[token_index];

    if (token.type != e_token_type::STRING || token.data != sub_tile.name) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("Wrong physical type name of the port: %s\n", pin_loc_string).c_str());
    }

    token_index++;
    token = tokens[token_index];

    int first_inst = 0;
    int last_inst = sub_tile.capacity.total() - 1;

    // If there is a dot, such as io.input[0:3], it indicates the full range of the capacity, the default value should be returned
    if (token.type == e_token_type::DOT) {
        return std::make_pair(first_inst, last_inst);
    }

    // If the string contains index for capacity range, e.g., io[3:3].in[0:5], we skip the capacity range here.
    if (token.type != e_token_type::OPEN_SQUARE_BRACKET) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No open square bracket present: %s\n", pin_loc_string).c_str());
    }

    token_index++;
    token = tokens[token_index];

    if (tokens[token_index].type != e_token_type::INT) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No integer to indicate least significant instance index: %s\n", pin_loc_string).c_str());
    }

    first_inst = vtr::atoi(token.data);

    token_index++;
    token = tokens[token_index];

    // Single pin is specified
    if (token.type != e_token_type::COLON) {
        if (token.type != e_token_type::CLOSE_SQUARE_BRACKET) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                           vtr::string_fmt("No closing bracket: %s\n", pin_loc_string).c_str());
        }

        token_index++;

        if (token_index != tokens.size()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                           vtr::string_fmt("instance of pin location should be completed, but more tokens are present: %s\n", pin_loc_string).c_str());
        }

        return std::make_pair(first_inst, first_inst);
    }

    token_index++;
    token = tokens[token_index];

    if (token.type != e_token_type::INT) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No integer to indicate most significant instance index: %s\n", pin_loc_string).c_str());
    }

    last_inst = vtr::atoi(token.data);

    token_index++;
    token = tokens[token_index];

    if (token.type != e_token_type::CLOSE_SQUARE_BRACKET) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No closed square bracket: %s\n", pin_loc_string).c_str());
    }

    if (first_inst > last_inst) {
        std::swap(first_inst, last_inst);
    }

    return std::make_pair(first_inst, last_inst);
}

template<typename T>
static std::pair<int, int> process_pin_string(pugi::xml_node Locations,
                                              T type,
                                              const char* pin_loc_string,
                                              const pugiutil::loc_data& loc_data) {
    Tokens tokens(pin_loc_string);

    size_t token_index = 0;

    if (tokens[token_index].type != e_token_type::STRING || tokens[token_index].data != type->name) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("Wrong physical type name of the port: %s\n", pin_loc_string).c_str());
    }

    token_index++;
    t_token token = tokens[token_index];

    // If the string contains index for capacity range, e.g., io[3:3].in[0:5], we skip the capacity range here.
    if (token.type == e_token_type::OPEN_SQUARE_BRACKET) {
        while (token.type != e_token_type::CLOSE_SQUARE_BRACKET) {
            token_index++;
            token = tokens[token_index];
            if (token_index == tokens.size()) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                               vtr::string_fmt("Found an open '[' but miss close ']' of the port: %s\n", pin_loc_string).c_str());
            }
        }
        token_index++;
        token = tokens[token_index];
    }

    if (token.type != e_token_type::DOT) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No dot is present to separate type name and port name: %s\n", pin_loc_string).c_str());
    }

    token_index++;
    token = tokens[token_index];

    if (token.type != e_token_type::STRING) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No port name is present: %s\n", pin_loc_string).c_str());
    }

    auto port = type->get_port(token.data);
    if (port == nullptr) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("Port %s for %s could not be found: %s\n",
                                       type->name.c_str(), token.data.c_str(),
                                       pin_loc_string)
                           .c_str());
    }
    int abs_first_pin_idx = port->absolute_first_pin_index;

    token_index++;

    // All the pins of the port are taken or the port has a single pin
    if (token_index == tokens.size()) {
        return std::make_pair(abs_first_pin_idx, abs_first_pin_idx + port->num_pins);
    }

    token = tokens[token_index];

    if (token.type != e_token_type::OPEN_SQUARE_BRACKET) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No open square bracket present: %s\n", pin_loc_string).c_str());
    }

    token_index++;
    token = tokens[token_index];

    if (token.type != e_token_type::INT) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No integer to indicate least significant pin index: %s\n", pin_loc_string).c_str());
    }

    int first_pin = vtr::atoi(tokens[token_index].data);

    token_index++;

    // Single pin is specified
    if (tokens[token_index].type != e_token_type::COLON) {
        if (tokens[token_index].type != e_token_type::CLOSE_SQUARE_BRACKET) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                           vtr::string_fmt("No closing bracket: %s\n", pin_loc_string).c_str());
        }

        token_index++;

        if (token_index != tokens.size()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                           vtr::string_fmt("pin location should be completed, but more tokens are present: %s\n", pin_loc_string).c_str());
        }

        return std::make_pair(abs_first_pin_idx + first_pin, abs_first_pin_idx + first_pin + 1);
    }

    token_index++;

    if (tokens[token_index].type != e_token_type::INT) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No integer to indicate most significant pin index: %s\n", pin_loc_string).c_str());
    }

    int last_pin = vtr::atoi(tokens[token_index].data);

    token_index++;

    if (tokens[token_index].type != e_token_type::CLOSE_SQUARE_BRACKET) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("No closed square bracket: %s\n", pin_loc_string).c_str());
    }

    token_index++;

    if (token_index != tokens.size()) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                       vtr::string_fmt("pin location should be completed, but more tokens are present: %s\n", pin_loc_string).c_str());
    }

    if (first_pin > last_pin) {
        std::swap(first_pin, last_pin);
    }

    return std::make_pair(abs_first_pin_idx + first_pin, abs_first_pin_idx + last_pin + 1);
}

static void process_pin_to_pin_annotations(pugi::xml_node Parent,
                                           t_pin_to_pin_annotation* annotation,
                                           t_pb_type* parent_pb_type,
                                           const pugiutil::loc_data& loc_data) {
    int i = 0;
    const char* prop;

    if (get_attribute(Parent, "max", loc_data, ReqOpt::OPTIONAL).as_string(nullptr)) {
        i++;
    }
    if (get_attribute(Parent, "min", loc_data, ReqOpt::OPTIONAL).as_string(nullptr)) {
        i++;
    }
    if (get_attribute(Parent, "type", loc_data, ReqOpt::OPTIONAL).as_string(nullptr)) {
        i++;
    }
    if (get_attribute(Parent, "value", loc_data, ReqOpt::OPTIONAL).as_string(nullptr)) {
        i++;
    }
    if (0 == strcmp(Parent.name(), "C_constant")
        || 0 == strcmp(Parent.name(), "C_matrix")
        || 0 == strcmp(Parent.name(), "pack_pattern")) {
        i = 1;
    }

    annotation->annotation_entries.resize(i);
    annotation->line_num = loc_data.line(Parent);
    /* Todo: This is slow, I should use a case lookup */
    i = 0;
    if (0 == strcmp(Parent.name(), "delay_constant")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_DELAY;
        annotation->format = E_ANNOT_PIN_TO_PIN_CONSTANT;
        prop = get_attribute(Parent, "max", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_DELAY_MAX, prop};
            i++;
        }
        prop = get_attribute(Parent, "min", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_DELAY_MIN, prop};
            i++;
        }
        prop = get_attribute(Parent, "in_port", loc_data).value();
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "out_port", loc_data).value();
        annotation->output_pins = prop;

    } else if (0 == strcmp(Parent.name(), "delay_matrix")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_DELAY;
        annotation->format = E_ANNOT_PIN_TO_PIN_MATRIX;
        prop = get_attribute(Parent, "type", loc_data).value();
        annotation->annotation_entries[i].second = Parent.child_value();

        if (0 == strcmp(prop, "max")) {
            annotation->annotation_entries[i].first = E_ANNOT_PIN_TO_PIN_DELAY_MAX;
        } else {
            VTR_ASSERT(0 == strcmp(prop, "min"));
            annotation->annotation_entries[i].first = E_ANNOT_PIN_TO_PIN_DELAY_MIN;
        }

        i++;
        prop = get_attribute(Parent, "in_port", loc_data).value();
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "out_port", loc_data).value();
        annotation->output_pins = prop;

    } else if (0 == strcmp(Parent.name(), "C_constant")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_CAPACITANCE;
        annotation->format = E_ANNOT_PIN_TO_PIN_CONSTANT;
        prop = get_attribute(Parent, "C", loc_data).value();
        annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_CAPACITANCE_C, prop};
        i++;

        prop = get_attribute(Parent, "in_port", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "out_port", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        annotation->output_pins = prop;
        VTR_ASSERT(!annotation->output_pins.empty() || !annotation->input_pins.empty());

    } else if (0 == strcmp(Parent.name(), "C_matrix")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_CAPACITANCE;
        annotation->format = E_ANNOT_PIN_TO_PIN_MATRIX;
        annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_CAPACITANCE_C, Parent.child_value()};
        i++;

        prop = get_attribute(Parent, "in_port", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "out_port", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        annotation->output_pins = prop;
        VTR_ASSERT(!annotation->output_pins.empty() || !annotation->input_pins.empty());

    } else if (0 == strcmp(Parent.name(), "T_setup")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_DELAY;
        annotation->format = E_ANNOT_PIN_TO_PIN_CONSTANT;
        prop = get_attribute(Parent, "value", loc_data).value();
        annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_DELAY_TSETUP, prop};
        i++;
        prop = get_attribute(Parent, "port", loc_data).value();
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "clock", loc_data).value();
        annotation->clock = prop;

        primitives_annotation_clock_match(annotation, parent_pb_type);

    } else if (0 == strcmp(Parent.name(), "T_clock_to_Q")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_DELAY;
        annotation->format = E_ANNOT_PIN_TO_PIN_CONSTANT;
        prop = get_attribute(Parent, "max", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);

        bool found_min_max_attrib = false;
        if (prop) {
            annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_DELAY_CLOCK_TO_Q_MAX, prop};
            i++;
            found_min_max_attrib = true;
        }
        prop = get_attribute(Parent, "min", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_DELAY_CLOCK_TO_Q_MIN, prop};
            i++;
            found_min_max_attrib = true;
        }

        if (!found_min_max_attrib) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                           vtr::string_fmt("Failed to find either 'max' or 'min' attribute required for <%s> in <%s>",
                                           Parent.name(), Parent.parent().name())
                               .c_str());
        }

        prop = get_attribute(Parent, "port", loc_data).value();
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "clock", loc_data).value();
        annotation->clock = prop;

        primitives_annotation_clock_match(annotation, parent_pb_type);

    } else if (0 == strcmp(Parent.name(), "T_hold")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_DELAY;
        annotation->format = E_ANNOT_PIN_TO_PIN_CONSTANT;
        prop = get_attribute(Parent, "value", loc_data).value();
        annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_DELAY_THOLD, prop};
        i++;

        prop = get_attribute(Parent, "port", loc_data).value();
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "clock", loc_data).value();
        annotation->clock = prop;

        primitives_annotation_clock_match(annotation, parent_pb_type);

    } else if (0 == strcmp(Parent.name(), "pack_pattern")) {
        annotation->type = E_ANNOT_PIN_TO_PIN_PACK_PATTERN;
        annotation->format = E_ANNOT_PIN_TO_PIN_CONSTANT;
        prop = get_attribute(Parent, "name", loc_data).value();
        annotation->annotation_entries[i] = {E_ANNOT_PIN_TO_PIN_PACK_PATTERN_NAME, prop};
        i++;

        prop = get_attribute(Parent, "in_port", loc_data).value();
        annotation->input_pins = prop;

        prop = get_attribute(Parent, "out_port", loc_data).value();
        annotation->output_pins = prop;

        annotation->pack_pattern_allow_multi_fanout = get_attribute(Parent, "allow_multi_fanout", loc_data, ReqOpt::OPTIONAL).as_bool(false);

    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                       vtr::string_fmt("Unknown port type %s in %s in %s",
                                       Parent.name(),
                                       Parent.parent().name(),
                                       Parent.parent().parent().name())
                           .c_str());
    }
    VTR_ASSERT(i == static_cast<int>(annotation->annotation_entries.size()));
}

static void ProcessPb_TypePowerPinToggle(pugi::xml_node parent, t_pb_type* pb_type, const pugiutil::loc_data& loc_data) {
    int high, low;

    pugi::xml_node cur = get_first_child(parent, "port", loc_data, ReqOpt::OPTIONAL);
    while (cur) {
        const char* prop = get_attribute(cur, "name", loc_data).value();

        t_port* port = findPortByName(prop, pb_type, &high, &low);
        if (!port) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                           vtr::string_fmt("Could not find port '%s' needed for energy per toggle.",
                                           prop)
                               .c_str());
        }
        if (high != port->num_pins - 1 || low != 0) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                           vtr::string_fmt("Pin-toggle does not support pin indices (%s)",
                                           prop)
                               .c_str());
        }

        if (port->port_power->pin_toggle_initialized) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                           vtr::string_fmt("Duplicate pin-toggle energy for port '%s'",
                                           port->name)
                               .c_str());
        }
        port->port_power->pin_toggle_initialized = true;

        /* Get energy per toggle */
        port->port_power->energy_per_toggle = get_attribute(cur,
                                                            "energy_per_toggle", loc_data)
                                                  .as_float(0.);

        /* Get scaled by factor */
        bool reverse_scaled = false;
        prop = get_attribute(cur, "scaled_by_static_prob", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (!prop) {
            prop = get_attribute(cur, "scaled_by_static_prob_n", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
            if (prop) {
                reverse_scaled = true;
            }
        }

        if (prop) {
            port->port_power->scaled_by_port = findPortByName(prop, pb_type,
                                                              &high, &low);
            if (high != low) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Pin-toggle 'scaled_by_static_prob' must be a single pin (%s)",
                                               prop)
                                   .c_str());
            }
            port->port_power->scaled_by_port_pin_idx = high;
            port->port_power->reverse_scaled = reverse_scaled;
        }

        cur = cur.next_sibling(cur.name());
    }
}

static void ProcessPb_TypePower(pugi::xml_node Parent, t_pb_type* pb_type, const pugiutil::loc_data& loc_data) {
    pugi::xml_node child;
    bool require_dynamic_absolute = false;
    bool require_static_absolute = false;
    bool require_dynamic_C_internal = false;

    pugi::xml_node cur = get_first_child(Parent, "power", loc_data, ReqOpt::OPTIONAL);
    if (!cur) {
        return;
    }

    switch (pb_type->pb_type_power->estimation_method) {
        case POWER_METHOD_TOGGLE_PINS:
            ProcessPb_TypePowerPinToggle(cur, pb_type, loc_data);
            require_static_absolute = true;
            break;
        case POWER_METHOD_C_INTERNAL:
            require_dynamic_C_internal = true;
            require_static_absolute = true;
            break;
        case POWER_METHOD_ABSOLUTE:
            require_dynamic_absolute = true;
            require_static_absolute = true;
            break;
        default:
            break;
    }

    if (require_static_absolute) {
        child = get_single_child(cur, "static_power", loc_data);
        pb_type->pb_type_power->absolute_power_per_instance.leakage = get_attribute(child, "power_per_instance", loc_data).as_float(0.);
    }

    if (require_dynamic_absolute) {
        child = get_single_child(cur, "dynamic_power", loc_data);
        pb_type->pb_type_power->absolute_power_per_instance.dynamic = get_attribute(child, "power_per_instance", loc_data).as_float(0.);
    }

    if (require_dynamic_C_internal) {
        child = get_single_child(cur, "dynamic_power", loc_data);
        pb_type->pb_type_power->C_internal = get_attribute(child,
                                                           "C_internal", loc_data)
                                                 .as_float(0.);
    }
}

static void process_pb_type_power_est_method(pugi::xml_node Parent, t_pb_type* pb_type, const pugiutil::loc_data& loc_data) {
    e_power_estimation_method parent_power_method;
    const char* prop = nullptr;

    pugi::xml_node cur = get_first_child(Parent, "power", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        prop = get_attribute(cur, "method", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
    }

    if (pb_type->parent_mode && pb_type->parent_mode->parent_pb_type) {
        parent_power_method = pb_type->parent_mode->parent_pb_type->pb_type_power->estimation_method;
    } else {
        parent_power_method = POWER_METHOD_AUTO_SIZES;
    }

    if (!prop) {
        /* default method is auto-size */
        pb_type->pb_type_power->estimation_method = power_method_inherited(parent_power_method);
    } else if (strcmp(prop, "auto-size") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_AUTO_SIZES;
    } else if (strcmp(prop, "specify-size") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_SPECIFY_SIZES;
    } else if (strcmp(prop, "pin-toggle") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_TOGGLE_PINS;
    } else if (strcmp(prop, "c-internal") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_C_INTERNAL;
    } else if (strcmp(prop, "absolute") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_ABSOLUTE;
    } else if (strcmp(prop, "ignore") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_IGNORE;
    } else if (strcmp(prop, "sum-of-children") == 0) {
        pb_type->pb_type_power->estimation_method = POWER_METHOD_SUM_OF_CHILDREN;
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                       vtr::string_fmt("Invalid power estimation method for pb_type '%s'",
                                       pb_type->name)
                           .c_str());
    }
}

/* Takes in a pb_type, allocates and loads data for it and recurses downwards */
static void process_pb_type(pugi::xml_node Parent,
                            t_pb_type* pb_type,
                            t_mode* mode,
                            const bool timing_enabled,
                            const t_arch& arch,
                            const pugiutil::loc_data& loc_data,
                            int& pb_idx,
                            bool device_model_warnings) {
    const char* prop;
    pugi::xml_node cur;

    bool is_root_pb_type = (mode == nullptr || mode->parent_pb_type == nullptr);
    bool is_leaf_pb_type = bool(get_attribute(Parent, "blif_model", loc_data, ReqOpt::OPTIONAL));

    std::vector<std::string> children_to_expect = {"input", "output", "clock", "mode", "power", "metadata"};
    if (!is_leaf_pb_type) {
        //Non-leafs may have a model/pb_type children
        children_to_expect.emplace_back("model");
        children_to_expect.emplace_back("pb_type");
        children_to_expect.emplace_back("interconnect");

        if (is_root_pb_type) {
            VTR_ASSERT(!is_leaf_pb_type);
            //Top level pb_type's may also have the following tag types
            children_to_expect.emplace_back("fc");
            children_to_expect.emplace_back("pinlocations");
            children_to_expect.emplace_back("switchblock_locations");
        }
    } else {
        VTR_ASSERT(is_leaf_pb_type);
        VTR_ASSERT(!is_root_pb_type);

        //Leaf pb_type's may also have the following tag types
        children_to_expect.emplace_back("T_setup");
        children_to_expect.emplace_back("T_hold");
        children_to_expect.emplace_back("T_clock_to_Q");
        children_to_expect.emplace_back("delay_constant");
        children_to_expect.emplace_back("delay_matrix");
    }

    //Sanity check contained tags
    expect_only_children(Parent, children_to_expect, loc_data);

    pb_type->parent_mode = mode;
    pb_type->index_in_logical_block = pb_idx;
    if (mode != nullptr && mode->parent_pb_type != nullptr) {
        pb_type->depth = mode->parent_pb_type->depth + 1;
        prop = get_attribute(Parent, "name", loc_data).value();
        pb_type->name = vtr::strdup(prop);
    } else {
        pb_type->depth = 0;
        /* same name as type */
    }

    prop = get_attribute(Parent, "blif_model", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
    pb_type->blif_model = vtr::strdup(prop);

    pb_type->class_type = UNKNOWN_CLASS;
    prop = get_attribute(Parent, "class", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
    char* class_name = vtr::strdup(prop);

    if (class_name) {
        if (0 == strcmp(class_name, PB_TYPE_CLASS_STRING[LUT_CLASS])) {
            pb_type->class_type = LUT_CLASS;
        } else if (0 == strcmp(class_name, PB_TYPE_CLASS_STRING[LATCH_CLASS])) {
            pb_type->class_type = LATCH_CLASS;
        } else if (0 == strcmp(class_name, PB_TYPE_CLASS_STRING[MEMORY_CLASS])) {
            pb_type->class_type = MEMORY_CLASS;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                           vtr::string_fmt("Unknown class '%s' in pb_type '%s'\n",
                                           class_name, pb_type->name)
                               .c_str());
        }
        free(class_name);
    }

    if (mode == nullptr) {
        pb_type->num_pb = 1;
    } else {
        pb_type->num_pb = get_attribute(Parent, "num_pb", loc_data).as_int(0);
    }

    VTR_ASSERT(pb_type->num_pb > 0);

    const int num_in_ports = count_children(Parent, "input", loc_data, ReqOpt::OPTIONAL);
    const int num_out_ports = count_children(Parent, "output", loc_data, ReqOpt::OPTIONAL);
    const int num_clock_ports = count_children(Parent, "clock", loc_data, ReqOpt::OPTIONAL);
    const int num_ports = num_in_ports + num_out_ports + num_clock_ports;
    pb_type->ports = new t_port[num_ports]();
    pb_type->num_ports = num_ports;

    /* Enforce VPR's definition of LUT/FF by checking number of ports */
    if (pb_type->class_type == LUT_CLASS || pb_type->class_type == LATCH_CLASS) {
        if (num_in_ports != 1 || num_out_ports != 1) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                           vtr::string_fmt("%s primitives must contain exactly one input port and one output port."
                                           "Found '%d' input port(s) and '%d' output port(s) for '%s'",
                                           (pb_type->class_type == LUT_CLASS) ? "LUT" : "Latch",
                                           num_in_ports, num_out_ports, pb_type->name)
                               .c_str());
        }
    }

    /* Initialize Power Structure */
    pb_type->pb_type_power = new t_pb_type_power();
    process_pb_type_power_est_method(Parent, pb_type, loc_data);

    /* process ports */
    int absolute_port_first_pin_index = 0;
    int port_idx = 0;

    // STL sets for checking duplicate port names
    std::set<std::string> pb_port_names;

    for (const char* child_name : {"input", "output", "clock"}) {
        cur = get_first_child(Parent, child_name, loc_data, ReqOpt::OPTIONAL);
        int port_index_by_type = 0;

        while (cur) {
            pb_type->ports[port_idx].parent_pb_type = pb_type;
            pb_type->ports[port_idx].index = port_idx;
            pb_type->ports[port_idx].port_index_by_type = port_index_by_type;
            process_pb_type_port(cur, &pb_type->ports[port_idx],
                                 pb_type->pb_type_power->estimation_method, is_root_pb_type, loc_data);

            pb_type->ports[port_idx].absolute_first_pin_index = absolute_port_first_pin_index;
            absolute_port_first_pin_index += pb_type->ports[port_idx].num_pins;

            //Check port name duplicates
            auto [_, success] = pb_port_names.insert(pb_type->ports[port_idx].name);
            if (!success) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Duplicate port names in pb_type '%s': port '%s'\n",
                                               pb_type->name, pb_type->ports[port_idx].name)
                                   .c_str());
            }

            /* get next iteration */
            port_idx++;
            port_index_by_type++;
            cur = cur.next_sibling(cur.name());
        }
    }

    VTR_ASSERT(port_idx == num_ports);

    /* Count stats on the number of each type of pin */
    pb_type->num_clock_pins = pb_type->num_input_pins = pb_type->num_output_pins = 0;
    for (int port_i = 0; port_i < pb_type->num_ports; port_i++) {
        if (pb_type->ports[port_i].type == IN_PORT && !pb_type->ports[port_i].is_clock) {
            pb_type->num_input_pins += pb_type->ports[port_i].num_pins;
        } else if (pb_type->ports[port_i].type == OUT_PORT) {
            pb_type->num_output_pins += pb_type->ports[port_i].num_pins;
        } else {
            VTR_ASSERT(pb_type->ports[port_i].is_clock && pb_type->ports[port_i].type == IN_PORT);
            pb_type->num_clock_pins += pb_type->ports[port_i].num_pins;
        }
    }

    pb_type->num_pins = pb_type->num_input_pins + pb_type->num_output_pins + pb_type->num_clock_pins;

    //Warn that max_internal_delay is no longer supported
    //TODO: eventually remove
    try {
        expect_child_node_count(Parent, "max_internal_delay", 0, loc_data);
    } catch (pugiutil::XmlError& e) {
        std::string msg = e.what();
        msg += ". <max_internal_delay> has been replaced with <delay_constant>/<delay_matrix> between sequential primitive ports.";
        msg += " Please upgrade your architecture file.";
        archfpga_throw(e.filename().c_str(), e.line(), msg.c_str());
    }

    pb_type->annotations.clear();
    /* Determine if this is a leaf or container pb_type */
    if (pb_type->blif_model != nullptr) {
        /* Process delay and capacitance annotations */
        int num_annotations = 0;
        for (auto child_name : {"delay_constant", "delay_matrix", "C_constant", "C_matrix", "T_setup", "T_clock_to_Q", "T_hold"}) {
            num_annotations += count_children(Parent, child_name, loc_data, ReqOpt::OPTIONAL);
        }

        pb_type->annotations.resize(num_annotations);

        int annotation_idx = 0;
        for (auto child_name : {"delay_constant", "delay_matrix", "C_constant", "C_matrix", "T_setup", "T_clock_to_Q", "T_hold"}) {
            cur = get_first_child(Parent, child_name, loc_data, ReqOpt::OPTIONAL);

            while (cur) {
                process_pin_to_pin_annotations(cur, &pb_type->annotations[annotation_idx], pb_type, loc_data);

                /* get next iteration */
                annotation_idx++;
                cur = cur.next_sibling(cur.name());
            }
        }
        VTR_ASSERT(annotation_idx == num_annotations);

        if (timing_enabled) {
            check_leaf_pb_model_timing_consistency(pb_type, arch, device_model_warnings);
        }

        /* leaf pb_type, if special known class, then read class lib otherwise treat as primitive */
        if (pb_type->class_type == LUT_CLASS) {
            ProcessLutClass(pb_type);
        } else if (pb_type->class_type == MEMORY_CLASS) {
            ProcessMemoryClass(pb_type);
        } else {
            /* other leaf pb_type do not have modes */
            pb_type->num_modes = 0;
            VTR_ASSERT(count_children(Parent, "mode", loc_data, ReqOpt::OPTIONAL) == 0);
        }
    } else {
        /* container pb_type, process modes */
        VTR_ASSERT(pb_type->class_type == UNKNOWN_CLASS);
        pb_type->num_modes = count_children(Parent, "mode", loc_data, ReqOpt::OPTIONAL);
        pb_type->pb_type_power->leakage_default_mode = 0;
        int mode_idx = 0;

        if (pb_type->is_primitive()) {
            /* The pb_type operates in an implied one mode */
            pb_type->num_modes = 1;
            pb_type->modes = new t_mode[pb_type->num_modes];
            pb_type->modes[mode_idx].parent_pb_type = pb_type;
            pb_type->modes[mode_idx].index = mode_idx;
            process_mode(Parent, &pb_type->modes[mode_idx], timing_enabled, arch, loc_data, pb_idx, device_model_warnings);
            mode_idx++;
        } else {
            pb_type->modes = new t_mode[pb_type->num_modes];

            // STL set for checking duplicate mode names
            std::set<std::string> mode_names;

            cur = get_first_child(Parent, "mode", loc_data);
            while (cur != nullptr) {
                if (0 == strcmp(cur.name(), "mode")) {
                    pb_type->modes[mode_idx].parent_pb_type = pb_type;
                    pb_type->modes[mode_idx].index = mode_idx;
                    process_mode(cur, &pb_type->modes[mode_idx], timing_enabled, arch, loc_data, pb_idx, device_model_warnings);

                    auto [_, success] = mode_names.insert(pb_type->modes[mode_idx].name);
                    if (!success) {
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                                       vtr::string_fmt("Duplicate mode name: '%s' in pb_type '%s'.\n",
                                                       pb_type->modes[mode_idx].name, pb_type->name)
                                           .c_str());
                    }

                    /* get next iteration */
                    mode_idx++;
                    cur = cur.next_sibling(cur.name());
                }
            }
        }
        VTR_ASSERT(mode_idx == pb_type->num_modes);
    }

    pb_type->meta = process_meta_data(arch.strings, Parent, loc_data);
    ProcessPb_TypePower(Parent, pb_type, loc_data);
}

static void process_pb_type_port_power(pugi::xml_node Parent, t_port* port, e_power_estimation_method power_method, const pugiutil::loc_data& loc_data) {
    port->port_power = new t_port_power();

    //Defaults
    if (power_method == POWER_METHOD_AUTO_SIZES) {
        port->port_power->wire_type = POWER_WIRE_TYPE_AUTO;
        port->port_power->buffer_type = POWER_BUFFER_TYPE_AUTO;
    } else if (power_method == POWER_METHOD_SPECIFY_SIZES) {
        port->port_power->wire_type = POWER_WIRE_TYPE_IGNORED;
        port->port_power->buffer_type = POWER_BUFFER_TYPE_NONE;
    }

    pugi::xml_node cur = get_single_child(Parent, "power", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        bool wire_defined = false;
        // Wire capacitance

        // Absolute C provided
        const char* prop = get_attribute(cur, "wire_capacitance", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            if (!(power_method == POWER_METHOD_AUTO_SIZES
                  || power_method == POWER_METHOD_SPECIFY_SIZES)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Wire capacitance defined for port '%s'.  This is an invalid option for the parent pb_type '%s' power estimation method.",
                                               port->name, port->parent_pb_type->name)
                                   .c_str());
            } else {
                wire_defined = true;
                port->port_power->wire_type = POWER_WIRE_TYPE_C;
                port->port_power->wire.C = (float)atof(prop);
            }
        }

        /* Wire absolute length provided */
        prop = get_attribute(cur, "wire_length", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            if (!(power_method == POWER_METHOD_AUTO_SIZES
                  || power_method == POWER_METHOD_SPECIFY_SIZES)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Wire length defined for port '%s'.  This is an invalid option for the parent pb_type '%s' power estimation method.",
                                               port->name, port->parent_pb_type->name)
                                   .c_str());
            } else if (wire_defined) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Multiple wire properties defined for port '%s', pb_type '%s'.",
                                               port->name, port->parent_pb_type->name)
                                   .c_str());
            } else if (strcmp(prop, "auto") == 0) {
                wire_defined = true;
                port->port_power->wire_type = POWER_WIRE_TYPE_AUTO;
            } else {
                wire_defined = true;
                port->port_power->wire_type = POWER_WIRE_TYPE_ABSOLUTE_LENGTH;
                port->port_power->wire.absolute_length = (float)atof(prop);
            }
        }

        /* Wire relative length provided */
        prop = get_attribute(cur, "wire_relative_length", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            if (!(power_method == POWER_METHOD_AUTO_SIZES
                  || power_method == POWER_METHOD_SPECIFY_SIZES)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Wire relative length defined for port '%s'.  This is an invalid option for the parent pb_type '%s' power estimation method.",
                                               port->name, port->parent_pb_type->name)
                                   .c_str());
            } else if (wire_defined) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Multiple wire properties defined for port '%s', pb_type '%s'.",
                                               port->name, port->parent_pb_type->name)
                                   .c_str());
            } else {
                wire_defined = true;
                port->port_power->wire_type = POWER_WIRE_TYPE_RELATIVE_LENGTH;
                port->port_power->wire.relative_length = (float)atof(prop);
            }
        }

        /* Buffer Size */
        prop = get_attribute(cur, "buffer_size", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (prop) {
            if (!(power_method == POWER_METHOD_AUTO_SIZES
                  || power_method == POWER_METHOD_SPECIFY_SIZES)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Buffer size defined for port '%s'.  This is an invalid option for the parent pb_type '%s' power estimation method.",
                                               port->name, port->parent_pb_type->name)
                                   .c_str());
            } else if (strcmp(prop, "auto") == 0) {
                port->port_power->buffer_type = POWER_BUFFER_TYPE_AUTO;
            } else {
                port->port_power->buffer_type = POWER_BUFFER_TYPE_ABSOLUTE_SIZE;
                port->port_power->buffer_size = (float)atof(prop);
            }
        }
    }
}

static void process_pb_type_port(pugi::xml_node Parent, t_port* port, e_power_estimation_method power_method, const bool is_root_pb_type, const pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_attributes = {"name", "num_pins", "port_class"};
    if (is_root_pb_type) {
        expected_attributes.emplace_back("equivalent");

        if (Parent.name() == "input"s || Parent.name() == "clock"s) {
            expected_attributes.emplace_back("is_non_clock_global");
        }
    }

    expect_only_attributes(Parent, expected_attributes, loc_data);

    const char* prop = get_attribute(Parent, "name", loc_data).value();
    port->name = vtr::strdup(prop);

    prop = get_attribute(Parent, "port_class", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
    port->port_class = vtr::strdup(prop);

    prop = get_attribute(Parent, "equivalent", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
    if (prop) {
        if (prop == "none"s) {
            port->equivalent = PortEquivalence::NONE;
        } else if (prop == "full"s) {
            port->equivalent = PortEquivalence::FULL;
        } else if (prop == "instance"s) {
            if (Parent.name() == "output"s) {
                port->equivalent = PortEquivalence::INSTANCE;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Invalid pin equivalence '%s' for %s port.", prop, Parent.name()).c_str());
            }
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                           vtr::string_fmt("Invalid pin equivalence '%s'.", prop).c_str());
        }
    }
    port->num_pins = get_attribute(Parent, "num_pins", loc_data).as_int(0);
    port->is_non_clock_global = get_attribute(Parent,
                                              "is_non_clock_global", loc_data, ReqOpt::OPTIONAL)
                                    .as_bool(false);

    if (port->num_pins <= 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                       vtr::string_fmt("Invalid number of pins %d for %s port.", port->num_pins, Parent.name()).c_str());
    }

    if (0 == strcmp(Parent.name(), "input")) {
        port->type = IN_PORT;
        port->is_clock = false;

        /* Check if LUT/FF port class is lut_in/D */
        if (port->parent_pb_type->class_type == LUT_CLASS) {
            if ((!port->port_class) || (strcmp("lut_in", port->port_class) != 0)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Inputs to LUT primitives must have a port class named "
                                               "as \"lut_in\".")
                                   .c_str());
            }
        } else if (port->parent_pb_type->class_type == LATCH_CLASS) {
            if ((!port->port_class) || (strcmp("D", port->port_class) != 0)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Input to flipflop primitives must have a port class named "
                                               "as \"D\".")
                                   .c_str());
            }
            /* Only allow one input pin for FF's */
            if (port->num_pins != 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Input port of flipflop primitives must have exactly one pin. "
                                               "Found %d.",
                                               port->num_pins)
                                   .c_str());
            }
        }

    } else if (0 == strcmp(Parent.name(), "output")) {
        port->type = OUT_PORT;
        port->is_clock = false;

        /* Check if LUT/FF port class is lut_out/Q */
        if (port->parent_pb_type->class_type == LUT_CLASS) {
            if ((!port->port_class) || (strcmp("lut_out", port->port_class) != 0)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Output to LUT primitives must have a port class named "
                                               "as \"lut_in\".")
                                   .c_str());
            }
            /* Only allow one output pin for LUT's */
            if (port->num_pins != 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Output port of LUT primitives must have exactly one pin. "
                                               "Found %d.",
                                               port->num_pins)
                                   .c_str());
            }
        } else if (port->parent_pb_type->class_type == LATCH_CLASS) {
            if ((!port->port_class) || (strcmp("Q", port->port_class) != 0)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Output to flipflop primitives must have a port class named "
                                               "as \"D\".")
                                   .c_str());
            }
            /* Only allow one output pin for FF's */
            if (port->num_pins != 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Output port of flipflop primitives must have exactly one pin. "
                                               "Found %d.",
                                               port->num_pins)
                                   .c_str());
            }
        }
    } else if (0 == strcmp(Parent.name(), "clock")) {
        port->type = IN_PORT;
        port->is_clock = true;
        if (port->is_non_clock_global == true) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                           vtr::string_fmt("Port %s cannot be both a clock and a non-clock simultaneously\n",
                                           Parent.name())
                               .c_str());
        }

        if (port->parent_pb_type->class_type == LATCH_CLASS) {
            if ((!port->port_class) || (strcmp("clock", port->port_class) != 0)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Clock to flipflop primitives must have a port class named "
                                               "as \"clock\".")
                                   .c_str());
            }
            /* Only allow one output pin for FF's */
            if (port->num_pins != 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Clock port of flipflop primitives must have exactly one pin. "
                                               "Found %d.",
                                               port->num_pins)
                                   .c_str());
            }
        }
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                       vtr::string_fmt("Unknown port type %s", Parent.name()).c_str());
    }

    process_pb_type_port_power(Parent, port, power_method, loc_data);
}

static void process_interconnect(vtr::string_internment& strings,
                                 pugi::xml_node Parent,
                                 t_mode* mode,
                                 const pugiutil::loc_data& loc_data) {
    // used to find duplicate names
    std::set<std::string> interconnect_names;

    int num_interconnect = 0;
    // count the total number of interconnect tags
    for (auto child_name : {"complete", "direct", "mux"}) {
        num_interconnect += count_children(Parent, child_name, loc_data, ReqOpt::OPTIONAL);
    }

    mode->num_interconnect = num_interconnect;
    mode->interconnect = new t_interconnect[num_interconnect];

    int interconnect_idx = 0;
    for (auto child_name : {"complete", "direct", "mux"}) {
        pugi::xml_node cur = get_first_child(Parent, child_name, loc_data, ReqOpt::OPTIONAL);

        const bool is_mux = (std::string_view(child_name) == "mux");

        // The optional 'bus' attribute is only valid on <mux> tags
        std::vector<std::string> expected_attributes = {"name", "input", "output"};
        if (is_mux) {
            expected_attributes.emplace_back("bus");
        }

        while (cur != nullptr) {
            expect_only_attributes(cur, expected_attributes, loc_data);
            expect_only_children(cur, {"delay_constant", "delay_matrix", "C_constant", "C_matrix", "pack_pattern", "metadata"}, loc_data);

            if (0 == strcmp(cur.name(), "complete")) {
                mode->interconnect[interconnect_idx].type = COMPLETE_INTERC;
            } else if (0 == strcmp(cur.name(), "direct")) {
                mode->interconnect[interconnect_idx].type = DIRECT_INTERC;
            } else {
                VTR_ASSERT(is_mux);
                mode->interconnect[interconnect_idx].type = MUX_INTERC;
                mode->interconnect[interconnect_idx].bus = get_attribute(cur, "bus", loc_data, ReqOpt::OPTIONAL).as_bool(false);
            }

            mode->interconnect[interconnect_idx].line_num = loc_data.line(cur);

            mode->interconnect[interconnect_idx].parent_mode_index = mode->index;
            mode->interconnect[interconnect_idx].parent_mode = mode;

            const char* prop = get_attribute(cur, "input", loc_data).value();
            mode->interconnect[interconnect_idx].input_string = prop;

            prop = get_attribute(cur, "output", loc_data).value();
            mode->interconnect[interconnect_idx].output_string = prop;

            prop = get_attribute(cur, "name", loc_data).value();
            mode->interconnect[interconnect_idx].name = prop;
            mode->interconnect[interconnect_idx].meta = process_meta_data(strings, cur, loc_data);

            auto [_, success] = interconnect_names.insert(mode->interconnect[interconnect_idx].name);
            if (!success) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Duplicate interconnect name: '%s' in mode: '%s'.\n",
                                               mode->interconnect[interconnect_idx].name.c_str(), mode->name)
                                   .c_str());
            }

            /* Process delay and capacitance annotations */
            int num_annotations = 0;
            for (auto annot_child_name : {"delay_constant", "delay_matrix", "C_constant", "C_matrix", "pack_pattern"}) {
                num_annotations += count_children(cur, annot_child_name, loc_data, ReqOpt::OPTIONAL);
            }

            mode->interconnect[interconnect_idx].annotations.resize(num_annotations);

            int annotation_idx = 0;
            for (auto annot_child_name : {"delay_constant", "delay_matrix", "C_constant", "C_matrix", "pack_pattern"}) {
                pugi::xml_node cur2 = get_first_child(cur, annot_child_name, loc_data, ReqOpt::OPTIONAL);

                while (cur2 != nullptr) {
                    process_pin_to_pin_annotations(cur2,
                                                   &(mode->interconnect[interconnect_idx].annotations[annotation_idx]), nullptr, loc_data);

                    /* get next iteration */
                    annotation_idx++;
                    cur2 = cur2.next_sibling(cur2.name());
                }
            }
            VTR_ASSERT(annotation_idx == num_annotations);

            /* Power */
            mode->interconnect[interconnect_idx].interconnect_power = new t_interconnect_power();
            mode->interconnect[interconnect_idx].interconnect_power->port_info_initialized = false;

            /* get next iteration */
            cur = cur.next_sibling(cur.name());
            interconnect_idx++;
        }
    }

    VTR_ASSERT(interconnect_idx == num_interconnect);
}

static void process_mode(pugi::xml_node Parent,
                         t_mode* mode,
                         const bool timing_enabled,
                         const t_arch& arch,
                         const pugiutil::loc_data& loc_data,
                         int& parent_pb_idx,
                         bool device_model_warnings) {
    pugi::xml_node cur;

    bool implied_mode = (0 == strcmp(Parent.name(), "pb_type"));
    if (implied_mode) {
        mode->name = vtr::strdup("default");
    } else {
        expect_only_attributes(Parent, {"name", "disable_packing"}, loc_data);
        const char* prop = get_attribute(Parent, "name", loc_data).value();
        mode->name = vtr::strdup(prop);
    }

    /* Parse XML about if this mode is disabled for packing or not
     * By default, all the mode will be visible to packer 
     */
    mode->disable_packing = false;

    /* If the parent mode is disabled for packing,
     * all the child mode should be disabled for packing as well
     */
    if (nullptr != mode->parent_pb_type->parent_mode) {
        mode->disable_packing = mode->parent_pb_type->parent_mode->disable_packing;
    }

    /* Override if user specify */
    mode->disable_packing = get_attribute(Parent, "disable_packing", loc_data, ReqOpt::OPTIONAL).as_bool(mode->disable_packing);
    if (mode->disable_packing) {
        VTR_LOG("mode '%s[%s]' is defined by user to be disabled in packing\n",
                mode->parent_pb_type->name,
                mode->name);
    }

    mode->num_pb_type_children = count_children(Parent, "pb_type", loc_data, ReqOpt::OPTIONAL);
    if (mode->num_pb_type_children > 0) {
        mode->pb_type_children = new t_pb_type[mode->num_pb_type_children];

        // used to find duplicate pb_type names
        std::set<std::string> pb_type_names;

        int pb_type_child_idx = 0;
        cur = get_first_child(Parent, "pb_type", loc_data);
        while (cur != nullptr) {
            if (0 == strcmp(cur.name(), "pb_type")) {
                parent_pb_idx++;
                process_pb_type(cur, &mode->pb_type_children[pb_type_child_idx], mode, timing_enabled, arch, loc_data, parent_pb_idx, device_model_warnings);

                auto [_, success] = pb_type_names.insert(mode->pb_type_children[pb_type_child_idx].name);
                if (!success) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                                   vtr::string_fmt("Duplicate pb_type name: '%s' in mode: '%s'.\n",
                                                   mode->pb_type_children[pb_type_child_idx].name, mode->name)
                                       .c_str());
                }

                /* get next iteration */
                pb_type_child_idx++;
                cur = cur.next_sibling(cur.name());
            }
        }
    } else {
        mode->pb_type_children = nullptr;
    }

    /* Allocate power structure */
    mode->mode_power = new t_mode_power();

    if (!implied_mode) {
        // Implied mode metadata is attached to the pb_type, rather than
        // the t_mode object.
        mode->meta = process_meta_data(arch.strings, Parent, loc_data);
    }

    cur = get_single_child(Parent, "interconnect", loc_data);
    process_interconnect(arch.strings, cur, mode, loc_data);
}

static void process_fc_values(pugi::xml_node node, t_default_fc_spec& spec, const pugiutil::loc_data& loc_data) {
    spec.specified = true;

    // Load the default fc_in
    auto default_fc_in_attrib = get_attribute(node, "in_type", loc_data);
    spec.in_value_type = string_to_fc_value_type(default_fc_in_attrib.value(), node, loc_data);

    auto in_val_attrib = get_attribute(node, "in_val", loc_data);
    spec.in_value = vtr::atof(in_val_attrib.value());

    // Load the default fc_out
    auto default_fc_out_attrib = get_attribute(node, "out_type", loc_data);
    spec.out_value_type = string_to_fc_value_type(default_fc_out_attrib.value(), node, loc_data);

    auto out_val_attrib = get_attribute(node, "out_val", loc_data);
    spec.out_value = vtr::atof(out_val_attrib.value());
}

static void process_fc(pugi::xml_node node,
                       t_physical_tile_type* physical_tile_type,
                       const t_sub_tile& sub_tile,
                       t_pin_counts pin_counts,
                       const std::vector<t_segment_inf>& segments,
                       const t_default_fc_spec& arch_def_fc,
                       const pugiutil::loc_data& loc_data) {
    std::vector<t_fc_override> fc_overrides;
    t_default_fc_spec def_fc_spec;

    if (node) {
        // Load the default Fc values from the node
        process_fc_values(node, def_fc_spec, loc_data);
        // Load any <fc_override/> tags
        for (auto child_node : node.children()) {
            t_fc_override fc_override = process_fc_override(child_node, loc_data);
            fc_overrides.push_back(fc_override);
        }
    } else {
        // Use the default value, if available
        if (!arch_def_fc.specified) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("<sub_tile> is missing child <fc>, and no <default_fc> specified in architecture\n").c_str());
        }
        def_fc_spec = arch_def_fc;
    }

    // Go through all the port/segment combinations and create the (potentially
    // overridden) pin/seg Fc specifications
    for (size_t iseg = 0; iseg < segments.size(); ++iseg) {
        for (int icapacity = 0; icapacity < sub_tile.capacity.total(); ++icapacity) {
            // If capacity > 0, we need t offset the block index by the number of pins per instance
            // this ensures that all pins have an Fc specification
            int iblk_pin = icapacity * pin_counts.total();

            for (const t_physical_tile_port& port : sub_tile.ports) {
                t_fc_specification fc_spec;
                fc_spec.seg_index = iseg;

                // Apply type and defaults
                if (port.type == IN_PORT) {
                    fc_spec.fc_type = e_fc_type::IN;
                    fc_spec.fc_value_type = def_fc_spec.in_value_type;
                    fc_spec.fc_value = def_fc_spec.in_value;
                } else {
                    VTR_ASSERT(port.type == OUT_PORT);
                    fc_spec.fc_type = e_fc_type::OUT;
                    fc_spec.fc_value_type = def_fc_spec.out_value_type;
                    fc_spec.fc_value = def_fc_spec.out_value;
                }

                // Apply any matching overrides
                bool default_overriden = false;
                for (const t_fc_override& fc_override : fc_overrides) {
                    bool apply_override = false;
                    if (!fc_override.port_name.empty() && !fc_override.seg_name.empty()) {
                        // Both port and seg names are specified require exact match on both
                        if (fc_override.port_name == port.name && fc_override.seg_name == segments[iseg].name) {
                            apply_override = true;
                        }

                    } else if (!fc_override.port_name.empty()) {
                        VTR_ASSERT(fc_override.seg_name.empty());
                        // Only the port name specified, require it to match
                        if (fc_override.port_name == port.name) {
                            apply_override = true;
                        }
                    } else {
                        VTR_ASSERT(!fc_override.seg_name.empty());
                        VTR_ASSERT(fc_override.port_name.empty());
                        // Only the seg name specified, require it to match
                        if (fc_override.seg_name == segments[iseg].name) {
                            apply_override = true;
                        }
                    }

                    if (apply_override) {
                        // Exact match, or partial match to either port or seg name
                        // Note that we continue searching, this ensures that the last matching override (in file order)
                        // is applied last

                        if (default_overriden) {
                            //Warn if multiple overrides match
                            VTR_LOGF_WARN(loc_data.filename_c_str(), loc_data.line(node), "Multiple matching Fc overrides found; the last will be applied\n");
                        }

                        fc_spec.fc_value_type = fc_override.fc_value_type;
                        fc_spec.fc_value = fc_override.fc_value;

                        default_overriden = true;
                    }
                }

                // Add all the pins from this port
                for (int iport_pin = 0; iport_pin < port.num_pins; ++iport_pin) {
                    //XXX: this assumes that iterating through the tile ports
                    //     in order yields the block pin order
                    int true_physical_blk_pin = sub_tile.sub_tile_to_tile_pin_indices[iblk_pin];
                    fc_spec.pins.push_back(true_physical_blk_pin);
                    ++iblk_pin;
                }

                physical_tile_type->fc_specs.push_back(fc_spec);
            }
        }
    }
}

static t_fc_override process_fc_override(pugi::xml_node node, const pugiutil::loc_data& loc_data) {
    if (node.name() != std::string("fc_override")) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Unexpected node of type '%s' (expected optional 'fc_override')",
                                       node.name())
                           .c_str());
    }

    t_fc_override fc_override;

    expect_child_node_count(node, 0, loc_data);

    bool seen_fc_type = false;
    bool seen_fc_value = false;
    bool seen_port_or_seg = false;
    for (auto attrib : node.attributes()) {
        std::string_view attribute_name = attrib.name();
        if (attribute_name == "port_name") {
            fc_override.port_name = attrib.value();
            seen_port_or_seg |= true;
        } else if (attribute_name == "segment_name") {
            fc_override.seg_name = attrib.value();
            seen_port_or_seg |= true;
        } else if (attribute_name == "fc_type") {
            fc_override.fc_value_type = string_to_fc_value_type(attrib.value(), node, loc_data);
            seen_fc_type = true;
        } else if (attribute_name == "fc_val") {
            fc_override.fc_value = vtr::atof(attrib.value());
            seen_fc_value = true;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Unexpected attribute '%s'", attribute_name).c_str());
        }
    }

    if (!seen_fc_type) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Missing expected attribute 'fc_type'").c_str());
    }

    if (!seen_fc_value) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Missing expected attribute 'fc_value'").c_str());
    }

    if (!seen_port_or_seg) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Missing expected attribute(s) 'port_name' and/or 'segment_name'").c_str());
    }

    return fc_override;
}

static e_fc_value_type string_to_fc_value_type(std::string_view str, pugi::xml_node node, const pugiutil::loc_data& loc_data) {
    e_fc_value_type fc_value_type = e_fc_value_type::FRACTIONAL;

    if (str == "frac") {
        fc_value_type = e_fc_value_type::FRACTIONAL;
    } else if (str == "abs") {
        fc_value_type = e_fc_value_type::ABSOLUTE;
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Invalid fc_type '%s'. Must be 'abs' or 'frac'.\n", str).c_str());
    }

    return fc_value_type;
}

static void process_switch_block_locations(pugi::xml_node switchblock_locations,
                                           t_physical_tile_type* type,
                                           const t_arch& arch,
                                           const pugiutil::loc_data& loc_data) {
    VTR_ASSERT(type != nullptr);

    expect_only_attributes(switchblock_locations, {"pattern", "internal_switch"}, loc_data);

    std::string pattern = get_attribute(switchblock_locations, "pattern", loc_data, ReqOpt::OPTIONAL).as_string("external_full_internal_straight");

    //Initialize the location specs
    size_t width = type->width;
    size_t height = type->height;
    type->switchblock_locations = vtr::Matrix<e_sb_type>({{width, height}}, e_sb_type::NONE);
    type->switchblock_switch_overrides = vtr::Matrix<int>({{width, height}}, DEFAULT_SWITCH);

    if (pattern == "custom") {
        expect_only_attributes(switchblock_locations, {"pattern"}, loc_data);

        // Load a custom pattern specified with <sb_loc> tags
        expect_only_children(switchblock_locations, {"sb_loc"}, loc_data); // Only sb_loc child tags

        // Default to no SBs unless specified
        type->switchblock_locations.fill(e_sb_type::NONE);

        // Track which locations have been assigned to detect overlaps
        auto assigned_locs = vtr::Matrix<bool>({{width, height}}, false);

        for (pugi::xml_node sb_loc : switchblock_locations.children("sb_loc")) {
            expect_only_attributes(sb_loc, {"type", "xoffset", "yoffset", "switch_override"}, loc_data);

            // Determine the type
            std::string sb_type_str = get_attribute(sb_loc, "type", loc_data, ReqOpt::OPTIONAL).as_string("full");
            e_sb_type sb_type = e_sb_type::FULL;
            if (sb_type_str == "none") {
                sb_type = e_sb_type::NONE;
            } else if (sb_type_str == "horizontal") {
                sb_type = e_sb_type::HORIZONTAL;
            } else if (sb_type_str == "vertical") {
                sb_type = e_sb_type::VERTICAL;
            } else if (sb_type_str == "turns") {
                sb_type = e_sb_type::TURNS;
            } else if (sb_type_str == "straight") {
                sb_type = e_sb_type::STRAIGHT;
            } else if (sb_type_str == "horizontal_short") {
                sb_type = e_sb_type::HORIZONTAL_SHORT;
            } else if (sb_type_str == "vertical_short") {
                sb_type = e_sb_type::VERTICAL_SHORT;
            } else if (sb_type_str == "straight_short") {
                sb_type = e_sb_type::STRAIGHT_SHORT;
            } else if (sb_type_str == "full") {
                sb_type = e_sb_type::FULL;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sb_loc),
                               vtr::string_fmt("Invalid <sb_loc> 'type' attribute '%s'\n",
                                               sb_type_str.c_str())
                                   .c_str());
            }

            // Determine the switch type
            int sb_switch_override = DEFAULT_SWITCH;

            auto sb_switch_override_attr = get_attribute(sb_loc, "switch_override", loc_data, ReqOpt::OPTIONAL);
            if (sb_switch_override_attr) {
                std::string sb_switch_override_str = sb_switch_override_attr.as_string();
                // Use the specified switch
                sb_switch_override = find_switch_by_name(arch.switches, sb_switch_override_str);

                if (sb_switch_override == ARCH_FPGA_UNDEFINED_VAL) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(switchblock_locations),
                                   vtr::string_fmt("Invalid <sb_loc> 'switch_override' attribute '%s' (no matching switch named '%s' found)\n",
                                                   sb_switch_override_str.c_str(), sb_switch_override_str.c_str())
                                       .c_str());
                }
            }

            // Get the horizontal offset
            size_t xoffset = get_attribute(sb_loc, "xoffset", loc_data, ReqOpt::OPTIONAL).as_uint(0);
            if (xoffset > width - 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sb_loc),
                               vtr::string_fmt("Invalid <sb_loc> 'xoffset' attribute '%zu' (must be in range [%d,%d])\n",
                                               xoffset, 0, width - 1)
                                   .c_str());
            }

            // Get the vertical offset
            size_t yoffset = get_attribute(sb_loc, "yoffset", loc_data, ReqOpt::OPTIONAL).as_uint(0);
            if (yoffset > height - 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sb_loc),
                               vtr::string_fmt("Invalid <sb_loc> 'yoffset' attribute '%zu' (must be in range [%d,%d])\n",
                                               yoffset, 0, height - 1)
                                   .c_str());
            }

            // Check if this location has already been set
            if (assigned_locs[xoffset][yoffset]) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sb_loc),
                               vtr::string_fmt("Duplicate <sb_loc> specifications at xoffset=%zu yoffset=%zu\n",
                                               xoffset, yoffset)
                                   .c_str());
            }

            //Set the custom sb location and type
            type->switchblock_locations[xoffset][yoffset] = sb_type;
            type->switchblock_switch_overrides[xoffset][yoffset] = sb_switch_override;
            assigned_locs[xoffset][yoffset] = true; //Mark the location as set for error detection
        }
    } else { // Non-custom patterns
        // Initialize defaults
        int internal_switch = DEFAULT_SWITCH;
        int external_switch = DEFAULT_SWITCH;
        e_sb_type internal_type = e_sb_type::FULL;
        e_sb_type external_type = e_sb_type::FULL;

        // Determine any internal switch override
        auto internal_switch_attr = get_attribute(switchblock_locations, "internal_switch", loc_data, ReqOpt::OPTIONAL);
        if (internal_switch_attr) {
            std::string internal_switch_name = internal_switch_attr.as_string();
            // Use the specified switch
            internal_switch = find_switch_by_name(arch.switches, internal_switch_name);

            if (internal_switch == ARCH_FPGA_UNDEFINED_VAL) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(switchblock_locations),
                               vtr::string_fmt("Invalid <switchblock_locations> 'internal_switch' attribute '%s' (no matching switch named '%s' found)\n",
                                               internal_switch_name.c_str(), internal_switch_name.c_str())
                                   .c_str());
            }
        }

        // Identify switch block types
        if (pattern == "all") {
            internal_type = e_sb_type::FULL;
            external_type = e_sb_type::FULL;
        } else if (pattern == "external") {
            internal_type = e_sb_type::NONE;
            external_type = e_sb_type::FULL;
        } else if (pattern == "internal") {
            internal_type = e_sb_type::FULL;
            external_type = e_sb_type::NONE;
        } else if (pattern == "external_full_internal_straight") {
            internal_type = e_sb_type::STRAIGHT;
            external_type = e_sb_type::FULL;
        } else if (pattern == "none") {
            internal_type = e_sb_type::NONE;
            external_type = e_sb_type::NONE;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(switchblock_locations),
                           vtr::string_fmt("Invalid <switchblock_locations> 'pattern' attribute '%s'\n",
                                           pattern.c_str())
                               .c_str());
        }

        // Fill in all locations (sets internal)
        type->switchblock_locations.fill(internal_type);
        type->switchblock_switch_overrides.fill(internal_switch);

        // Fill in top edge external
        size_t yoffset = height - 1;
        for (size_t xoffset = 0; xoffset < width; ++xoffset) {
            type->switchblock_locations[xoffset][yoffset] = external_type;
            type->switchblock_switch_overrides[xoffset][yoffset] = external_switch;
        }

        // Fill in right edge external
        size_t xoffset = width - 1;
        for (yoffset = 0; yoffset < height; ++yoffset) {
            type->switchblock_locations[xoffset][yoffset] = external_type;
            type->switchblock_switch_overrides[xoffset][yoffset] = external_switch;
        }
    }
}

/* Takes in node pointing to <models> and loads all the
 * child type objects.  */
static void process_models(pugi::xml_node node, t_arch* arch, const pugiutil::loc_data& loc_data, bool device_model_warnings) {
    // std::maps for checking duplicates
    std::map<std::string, int> model_name_map;

    for (pugi::xml_node model : node.children()) {
        //Process each model
        if (model.name() != std::string("model")) {
            bad_tag(model, loc_data, node, {"model"});
        }

        try {
            //Process the <model> tag attributes
            bool new_model_never_prune = false;
            std::string new_model_name;
            for (pugi::xml_attribute attr : model.attributes()) {
                if (attr.name() == std::string("never_prune")) {
                    auto model_type_str = vtr::strdup(attr.value());

                    if (std::strcmp(model_type_str, "true") == 0) {
                        new_model_never_prune = true;
                    } else if (std::strcmp(model_type_str, "false") == 0) {
                        new_model_never_prune = false;
                    } else {
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(model),
                                       vtr::string_fmt("Unsupported never prune attribute value.").c_str());
                    }
                } else if (attr.name() == std::string("name")) {
                    if (new_model_name.empty()) {
                        //First name attr. seen
                        new_model_name = attr.value();
                    } else {
                        //Duplicate name
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(model),
                                       vtr::string_fmt("Duplicate 'name' attribute on <model> tag.").c_str());
                    }
                } else {
                    bad_attribute(attr, model, loc_data);
                }
            }

            /* Try insert new model, check if already exist at the same time */
            auto ret_map_name = model_name_map.insert(std::pair<std::string, int>(new_model_name, 0));
            if (!ret_map_name.second) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(model),
                               vtr::string_fmt("Duplicate model name: '%s'.\n", new_model_name.c_str()).c_str());
            }

            // Create the model in the model storage class
            LogicalModelId new_model_id = arch->models.create_logical_model(new_model_name);
            t_model& new_model = arch->models.get_model(new_model_id);
            new_model.never_prune = new_model_never_prune;

            //Process the ports
            std::set<std::string> port_names;
            for (pugi::xml_node port_group : model.children()) {
                if (port_group.name() == std::string("input_ports")) {
                    process_model_ports(port_group, new_model, port_names, loc_data);
                } else if (port_group.name() == std::string("output_ports")) {
                    process_model_ports(port_group, new_model, port_names, loc_data);
                } else {
                    bad_tag(port_group, loc_data, model, {"input_ports", "output_ports"});
                }
            }

            //Sanity check the model
            check_model_clocks(new_model, loc_data.filename_c_str(), loc_data.line(model));
            check_model_combinational_sinks(new_model, loc_data.filename_c_str(), loc_data.line(model));
            warn_model_missing_timing(new_model, loc_data.filename_c_str(), loc_data.line(model), device_model_warnings);
        } catch (ArchFpgaError& e) {
            throw;
        }
    }
    return;
}

static void process_model_port_combinational_sinks(pugi::xml_attribute attr,
                                                   pugi::xml_node port,
                                                   t_model_ports* model_port,
                                                   const pugiutil::loc_data& loc_data) {
    for (const std::string& sink : vtr::StringToken(attr.value()).split(" \t\n")) {
        const size_t open_bracket = sink.find('[');
        const std::string sink_port_name = sink.substr(0, open_bracket);

        if (sink_port_name.empty() || sink_port_name.find_first_of(".]:") != std::string::npos) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                           "Combinational sink '%s' must be a port name, optionally followed by a bit range",
                           sink.c_str());
        }

        if (std::find(model_port->combinational_sink_ports.begin(), model_port->combinational_sink_ports.end(), sink_port_name)
            != model_port->combinational_sink_ports.end()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                           "Combinational sink port '%s' is listed more than once",
                           sink_port_name.c_str());
        }

        if (open_bracket != std::string::npos) {
            if (sink.back() != ']') {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                               "Invalid bit range in combinational sink '%s', expected '%s[msb:lsb]' or '%s[bit]' with non-negative bits",
                               sink.c_str(), sink_port_name.c_str(), sink_port_name.c_str());
            }

            // Read the whole bit number. Reject extra text and numbers too large for int.
            const auto parse_bit = [&](std::string_view text) {
                int bit = -1;
                const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), bit);
                if (error != std::errc{} || end != text.data() + text.size() || bit < 0) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                                   "Invalid bit range in combinational sink '%s', expected non-negative integer bit indices",
                                   sink.c_str());
                }
                return bit;
            };

            const std::string_view range(sink.data() + open_bracket + 1, sink.size() - open_bracket - 2);
            const size_t colon = range.find(':');
            const int first_bit = parse_bit(range.substr(0, colon));
            const int last_bit = colon == std::string_view::npos ? first_bit : parse_bit(range.substr(colon + 1));
            model_port->combinational_sink_port_bits.emplace(sink_port_name,
                                                             t_model_port_bit_range{std::min(first_bit, last_bit), std::max(first_bit, last_bit)});
        }

        model_port->combinational_sink_ports.push_back(sink_port_name);
    }
}

static void process_model_ports(pugi::xml_node port_group, t_model& model, std::set<std::string>& port_names, const pugiutil::loc_data& loc_data) {
    for (pugi::xml_attribute attr : port_group.attributes()) {
        bad_attribute(attr, port_group, loc_data);
    }

    enum PORTS dir = ERR_PORT;
    if (port_group.name() == std::string("input_ports")) {
        dir = IN_PORT;
    } else {
        VTR_ASSERT(port_group.name() == std::string("output_ports"));
        dir = OUT_PORT;
    }

    //Process each port
    for (pugi::xml_node port : port_group.children()) {
        //Should only be ports
        if (port.name() != std::string("port")) {
            bad_tag(port, loc_data, port_group, {"port"});
        }

        //Ports should have no children
        for (pugi::xml_node port_child : port.children()) {
            bad_tag(port_child, loc_data, port);
        }

        t_model_ports* model_port = new t_model_ports;

        model_port->dir = dir;

        //Process the attributes of each port
        for (pugi::xml_attribute attr : port.attributes()) {
            if (attr.name() == std::string("name")) {
                model_port->name = vtr::strdup(attr.value());

            } else if (attr.name() == std::string("is_clock")) {
                model_port->is_clock = attribute_to_bool(port, attr, loc_data);

            } else if (attr.name() == std::string("is_non_clock_global")) {
                model_port->is_non_clock_global = attribute_to_bool(port, attr, loc_data);

            } else if (attr.name() == std::string("clock")) {
                model_port->clock = std::string(attr.value());

            } else if (attr.name() == std::string("combinational_sink_ports")) {
                process_model_port_combinational_sinks(attr, port, model_port, loc_data);

            } else {
                bad_attribute(attr, port, loc_data);
            }
        }

        //Sanity checks
        if (model_port->is_clock == true && model_port->is_non_clock_global == true) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                           vtr::string_fmt("Model port '%s' cannot be both a clock and a non-clock signal simultaneously", model_port->name).c_str());
        }

        if (model_port->name == nullptr) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                           vtr::string_fmt("Model port is missing a name").c_str());
        }

        if (port_names.contains(model_port->name)) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                           vtr::string_fmt("Duplicate model port named '%s'", model_port->name).c_str());
        }

        if (dir == OUT_PORT && !model_port->combinational_sink_ports.empty()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(port),
                           vtr::string_fmt("Model output ports can not have combinational sink ports").c_str());
        }

        //Add the port
        if (dir == IN_PORT) {
            model_port->next = model.inputs;
            model.inputs = model_port;

        } else {
            VTR_ASSERT(dir == OUT_PORT);

            model_port->next = model.outputs;
            model.outputs = model_port;
        }
    }
}

static void process_layout(pugi::xml_node layout_tag, t_arch* arch, const pugiutil::loc_data& loc_data, int& num_of_avail_layer) {
    VTR_ASSERT(layout_tag.name() == std::string("layout"));

    arch->tileable = get_attribute(layout_tag, "tileable", loc_data, ReqOpt::OPTIONAL).as_bool(false);
    arch->perimeter_cb = get_attribute(layout_tag, "perimeter_cb", loc_data, ReqOpt::OPTIONAL).as_bool(false);
    arch->shrink_boundary = get_attribute(layout_tag, "shrink_boundary", loc_data, ReqOpt::OPTIONAL).as_bool(false);
    arch->through_channel = get_attribute(layout_tag, "through_channel", loc_data, ReqOpt::OPTIONAL).as_bool(false);
    arch->opin2all_sides = get_attribute(layout_tag, "opin2all_sides", loc_data, ReqOpt::OPTIONAL).as_bool(false);
    arch->concat_wire = get_attribute(layout_tag, "concat_wire", loc_data, ReqOpt::OPTIONAL).as_bool(false);
    arch->concat_pass_wire = get_attribute(layout_tag, "concat_pass_wire", loc_data, ReqOpt::OPTIONAL).as_bool(false);

    //Count the number of <auto_layout> or <fixed_layout> tags
    size_t auto_layout_cnt = 0;
    size_t fixed_layout_cnt = 0;
    for (auto layout_type_tag : layout_tag.children()) {
        if (layout_type_tag.name() == std::string("auto_layout")) {
            ++auto_layout_cnt;
        } else if (layout_type_tag.name() == std::string("fixed_layout")) {
            ++fixed_layout_cnt;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(layout_type_tag),
                           vtr::string_fmt("Unexpected tag type '<%s>', expected '<auto_layout>' or '<fixed_layout>'", layout_type_tag.name()).c_str());
        }
    }

    if (auto_layout_cnt == 0 && fixed_layout_cnt == 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(layout_tag),
                       vtr::string_fmt("Expected either an <auto_layout> or <fixed_layout> tag").c_str());
    }
    if (auto_layout_cnt > 1) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(layout_tag),
                       vtr::string_fmt("Expected at most one <auto_layout> tag").c_str());
    }
    VTR_ASSERT_MSG(auto_layout_cnt == 0 || auto_layout_cnt == 1, "<auto_layout> may appear at most once");

    for (auto layout_type_tag : layout_tag.children()) {
        t_grid_def grid_def = process_grid_layout(arch->strings, layout_type_tag, loc_data, arch, num_of_avail_layer);

        arch->grid_layouts.emplace_back(std::move(grid_def));
    }
}

static t_grid_def process_grid_layout(vtr::string_internment& strings,
                                      pugi::xml_node layout_type_tag,
                                      const pugiutil::loc_data& loc_data,
                                      t_arch* arch,
                                      int& num_of_avail_layer) {
    t_grid_def grid_def;
    num_of_avail_layer = get_number_of_layers(layout_type_tag, loc_data);
    bool has_layer = layout_type_tag.child("layer");

    // Determine the grid specification type
    if (layout_type_tag.name() == std::string("auto_layout")) {
        expect_only_attributes(layout_type_tag, {"aspect_ratio"}, loc_data);

        grid_def.grid_type = e_grid_def_type::AUTO;

        grid_def.aspect_ratio = get_attribute(layout_type_tag, "aspect_ratio", loc_data, ReqOpt::OPTIONAL).as_float(1.);
        grid_def.name = "auto";

    } else if (layout_type_tag.name() == std::string("fixed_layout")) {
        expect_only_attributes(layout_type_tag, {"width", "height", "name"}, loc_data);

        grid_def.grid_type = e_grid_def_type::FIXED;
        grid_def.width = get_attribute(layout_type_tag, "width", loc_data).as_int();
        grid_def.height = get_attribute(layout_type_tag, "height", loc_data).as_int();
        std::string name = get_attribute(layout_type_tag, "name", loc_data).value();

        if (name == "auto") {
            // We name <auto_layout> as 'auto', so don't allow a user to specify it
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(layout_type_tag),
                           vtr::string_fmt("The name '%s' is reserved for auto-sized layouts; please choose another name", name.c_str()).c_str());
        }
        grid_def.name = name;

    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(layout_type_tag),
                       vtr::string_fmt("Unexpected tag '<%s>'. Expected '<auto_layout>' or '<fixed_layout>'.",
                                       layout_type_tag.name())
                           .c_str());
    }

    grid_def.layers.resize(num_of_avail_layer);
    arch->layer_global_routing.resize(num_of_avail_layer);
    // No layer tag is specified (only one die is specified in the arch file)
    // Need to process layout_type_tag children to get block types locations in the grid
    if (has_layer) {
        std::unordered_set<int> seen_die_numbers; //Check that die numbers in the specific layout tag are unique
        for (pugi::xml_node layer_child : layout_type_tag.children("layer")) {

            // More than one layer tag is specified, meaning that multi-die FPGA is specified in the arch file
            // Need to process each <layer> tag children to get block types locations for each grid
            int die_number = get_attribute(layer_child, "die", loc_data).as_int(0);
            bool has_global_routing = get_attribute(layer_child, "has_prog_routing", loc_data, ReqOpt::OPTIONAL).as_bool(true);
            arch->layer_global_routing.at(die_number) = has_global_routing;
            VTR_ASSERT(die_number >= 0 && die_number < num_of_avail_layer);

            // If the die number is not actually inserted in the seen_die_numbers set, it means that it's a duplicate
            auto [_, did_insert_in_set] = seen_die_numbers.insert(die_number);
            VTR_ASSERT_MSG(did_insert_in_set, "Two different layers with a same die number may have been specified in the Architecture file");
            process_block_type_locs(grid_def, die_number, strings, layer_child, loc_data);
        }
    } else {
        // If only one die is available, then global routing resources must exist in that die
        int die_number = 0;
        arch->layer_global_routing.at(die_number) = true;
        process_block_type_locs(grid_def, die_number, strings, layout_type_tag, loc_data);
    }
    return grid_def;
}

static void check_fixed_layout_direct_cut(const t_direct_cut_inf& direct_cut,
                                          const t_grid_def& grid_def,
                                          const pugiutil::loc_data& loc_data) {
    VTR_ASSERT(grid_def.grid_type == e_grid_def_type::FIXED);

    vtr::FormulaParser p;
    vtr::t_formula_data vars;
    vars.set_var_value("W", grid_def.width);
    vars.set_var_value("H", grid_def.height);

    // A cut at c lies between rows (columns) c and c + 1, so both must be on the device
    const bool is_vert_cut = (direct_cut.dim == e_interposer_cut_type::VERT);
    const int perpendicular_size = is_vert_cut ? grid_def.width : grid_def.height;
    const int cut_loc = p.parse_formula(direct_cut.loc, vars);
    if (cut_loc < 0 || cut_loc > perpendicular_size - 2) {
        archfpga_throw(loc_data.filename_c_str(), direct_cut.line,
                       "<direct_cut> %s=%d is outside the device: a cut lies between %s c and c + 1, so it must be in [0, %d].",
                       is_vert_cut ? "x" : "y", cut_loc, is_vert_cut ? "columns" : "rows", perpendicular_size - 2);
    }

    if (!direct_cut.repeat.empty() && p.parse_formula(direct_cut.repeat, vars) <= 0) {
        archfpga_throw(loc_data.filename_c_str(), direct_cut.line,
                       "The `repeat` attribute of a <direct_cut> must be positive.");
    }
    if (!direct_cut.along_repeat.empty() && p.parse_formula(direct_cut.along_repeat, vars) <= 0) {
        archfpga_throw(loc_data.filename_c_str(), direct_cut.line,
                       "The `along_repeat` attribute of a <direct_cut> must be positive.");
    }
}

static void process_block_type_locs(t_grid_def& grid_def,
                                    int die_number,
                                    vtr::string_internment& strings,
                                    pugi::xml_node layout_block_type_tag,
                                    const pugiutil::loc_data& loc_data) {
    //Process all the block location specifications
    for (pugi::xml_node loc_spec_tag : layout_block_type_tag.children()) {
        std::string_view loc_type = loc_spec_tag.name();

        // There are multiple attributes that are shared by every other tag that interposer
        // tags do not have. For this reason we check if loc_spec_tag is an interposer tag
        // and switch code paths if it is.
        if (loc_type == "interposer_cut") {
            t_interposer_cut_inf interposer_cut = parse_interposer_cut_tag(loc_spec_tag, loc_data);

            // Bounds check only for fixed-size devices; for auto-sized devices W and H are unknown here.
            if (grid_def.grid_type == e_grid_def_type::FIXED) {
                vtr::FormulaParser p;
                vtr::t_formula_data vars;
                vars.set_var_value("W", grid_def.width);
                vars.set_var_value("H", grid_def.height);
                const int cut_loc = p.parse_formula(interposer_cut.loc, vars);
                if ((interposer_cut.dim == e_interposer_cut_type::VERT && cut_loc >= grid_def.width)
                    || (interposer_cut.dim == e_interposer_cut_type::HORZ && cut_loc >= grid_def.height)) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(loc_spec_tag), "Interposer cut dimensions are outside of device bounds");
                }
            }

            grid_def.layers.at(die_number).interposer_cuts.push_back(interposer_cut);
            continue;
        }

        // <direct_cut> removes the links of selected <direct>s across a grid line. Like
        // <interposer_cut>, it does not have the attributes shared by block location tags.
        if (loc_type == "direct_cut") {
            t_direct_cut_inf direct_cut = parse_direct_cut_tag(loc_spec_tag, loc_data);

            // W and H are only known here for fixed-size devices; auto-sized devices are
            // checked when the device grid is built.
            if (grid_def.grid_type == e_grid_def_type::FIXED) {
                check_fixed_layout_direct_cut(direct_cut, grid_def, loc_data);
            }

            grid_def.layers.at(die_number).direct_cuts.push_back(std::move(direct_cut));
            continue;
        }

        // Continue parsing for non-interposer tags
        const char* type_name = get_attribute(loc_spec_tag, "type", loc_data).value();
        int priority = get_attribute(loc_spec_tag, "priority", loc_data).as_int();
        t_metadata_dict meta = process_meta_data(strings, loc_spec_tag, loc_data);

        if (loc_type == "perimeter") {
            expect_only_attributes(loc_spec_tag, {"type", "priority"}, loc_data);

            //The edges
            t_grid_loc_def left_edge(type_name, priority); //Including corners
            left_edge.x.start_expr = "0";
            left_edge.x.end_expr = "0";
            left_edge.y.start_expr = "0";
            left_edge.y.end_expr = "H - 1";

            t_grid_loc_def right_edge(type_name, priority); //Including corners
            right_edge.x.start_expr = "W - 1";
            right_edge.x.end_expr = "W - 1";
            right_edge.y.start_expr = "0";
            right_edge.y.end_expr = "H - 1";

            t_grid_loc_def bottom_edge(type_name, priority); //Excluding corners
            bottom_edge.x.start_expr = "1";
            bottom_edge.x.end_expr = "W - 2";
            bottom_edge.y.start_expr = "0";
            bottom_edge.y.end_expr = "0";

            t_grid_loc_def top_edge(type_name, priority); //Excluding corners
            top_edge.x.start_expr = "1";
            top_edge.x.end_expr = "W - 2";
            top_edge.y.start_expr = "H - 1";
            top_edge.y.end_expr = "H - 1";

            left_edge.owned_meta = std::make_unique<t_metadata_dict>(meta);
            left_edge.meta = left_edge.owned_meta.get();
            right_edge.meta = left_edge.owned_meta.get();
            top_edge.meta = left_edge.owned_meta.get();
            bottom_edge.meta = left_edge.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(left_edge));
            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(right_edge));
            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(top_edge));
            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(bottom_edge));

        } else if (loc_type == "corners") {
            expect_only_attributes(loc_spec_tag, {"type", "priority"}, loc_data);

            //The corners
            t_grid_loc_def bottom_left(type_name, priority);
            bottom_left.x.start_expr = "0";
            bottom_left.x.end_expr = "0";
            bottom_left.y.start_expr = "0";
            bottom_left.y.end_expr = "0";

            t_grid_loc_def top_left(type_name, priority);
            top_left.x.start_expr = "0";
            top_left.x.end_expr = "0";
            top_left.y.start_expr = "H-1";
            top_left.y.end_expr = "H-1";

            t_grid_loc_def bottom_right(type_name, priority);
            bottom_right.x.start_expr = "W-1";
            bottom_right.x.end_expr = "W-1";
            bottom_right.y.start_expr = "0";
            bottom_right.y.end_expr = "0";

            t_grid_loc_def top_right(type_name, priority);
            top_right.x.start_expr = "W-1";
            top_right.x.end_expr = "W-1";
            top_right.y.start_expr = "H-1";
            top_right.y.end_expr = "H-1";

            bottom_left.owned_meta = std::make_unique<t_metadata_dict>(meta);
            bottom_left.meta = bottom_left.owned_meta.get();
            top_left.meta = bottom_left.owned_meta.get();
            bottom_right.meta = bottom_left.owned_meta.get();
            top_right.meta = bottom_left.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(bottom_left));
            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(top_left));
            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(bottom_right));
            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(top_right));

        } else if (loc_type == "fill") {
            expect_only_attributes(loc_spec_tag, {"type", "priority"}, loc_data);

            t_grid_loc_def fill(type_name, priority);
            fill.x.start_expr = "0";
            fill.x.end_expr = "W - 1";
            fill.y.start_expr = "0";
            fill.y.end_expr = "H - 1";

            fill.owned_meta = std::make_unique<t_metadata_dict>(meta);
            fill.meta = fill.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(fill));

        } else if (loc_type == "single") {
            expect_only_attributes(loc_spec_tag, {"type", "priority", "x", "y"}, loc_data);

            t_grid_loc_def single(type_name, priority);
            single.x.start_expr = get_attribute(loc_spec_tag, "x", loc_data).value();
            single.y.start_expr = get_attribute(loc_spec_tag, "y", loc_data).value();
            single.x.end_expr = single.x.start_expr + " + w - 1";
            single.y.end_expr = single.y.start_expr + " + h - 1";

            single.owned_meta = std::make_unique<t_metadata_dict>(meta);
            single.meta = single.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(single));

        } else if (loc_type == "col") {
            expect_only_attributes(loc_spec_tag, {"type", "priority", "startx", "repeatx", "starty", "incry"}, loc_data);

            t_grid_loc_def col(type_name, priority);

            auto startx_attr = get_attribute(loc_spec_tag, "startx", loc_data);

            col.x.start_expr = startx_attr.value();
            col.x.end_expr = startx_attr.value() + std::string(" + w - 1"); //end is inclusive so need to include block width

            auto repeat_attr = get_attribute(loc_spec_tag, "repeatx", loc_data, ReqOpt::OPTIONAL);
            if (repeat_attr) {
                col.x.repeat_expr = repeat_attr.value();
            }

            auto starty_attr = get_attribute(loc_spec_tag, "starty", loc_data, ReqOpt::OPTIONAL);
            if (starty_attr) {
                col.y.start_expr = starty_attr.value();
            }

            auto incry_attr = get_attribute(loc_spec_tag, "incry", loc_data, ReqOpt::OPTIONAL);
            if (incry_attr) {
                col.y.incr_expr = incry_attr.value();
            }

            col.owned_meta = std::make_unique<t_metadata_dict>(meta);
            col.meta = col.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(col));

        } else if (loc_type == "row") {
            expect_only_attributes(loc_spec_tag, {"type", "priority", "starty", "repeaty", "startx", "incrx"}, loc_data);

            t_grid_loc_def row(type_name, priority);

            auto starty_attr = get_attribute(loc_spec_tag, "starty", loc_data);

            row.y.start_expr = starty_attr.value();
            row.y.end_expr = starty_attr.value() + std::string(" + h - 1"); //end is inclusive so need to include block height

            auto repeat_attr = get_attribute(loc_spec_tag, "repeaty", loc_data, ReqOpt::OPTIONAL);
            if (repeat_attr) {
                row.y.repeat_expr = repeat_attr.value();
            }

            auto startx_attr = get_attribute(loc_spec_tag, "startx", loc_data, ReqOpt::OPTIONAL);
            if (startx_attr) {
                row.x.start_expr = startx_attr.value();
            }

            auto incrx_attr = get_attribute(loc_spec_tag, "incrx", loc_data, ReqOpt::OPTIONAL);
            if (incrx_attr) {
                row.x.incr_expr = incrx_attr.value();
            }

            row.owned_meta = std::make_unique<t_metadata_dict>(meta);
            row.meta = row.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(row));
        } else if (loc_type == "region") {
            expect_only_attributes(loc_spec_tag,
                                   {"type", "priority",
                                    "startx", "endx", "repeatx", "incrx",
                                    "starty", "endy", "repeaty", "incry"},
                                   loc_data);
            t_grid_loc_def region(type_name, priority);

            auto startx_attr = get_attribute(loc_spec_tag, "startx", loc_data, ReqOpt::OPTIONAL);
            if (startx_attr) {
                region.x.start_expr = startx_attr.value();
            }

            auto endx_attr = get_attribute(loc_spec_tag, "endx", loc_data, ReqOpt::OPTIONAL);
            if (endx_attr) {
                region.x.end_expr = endx_attr.value();
            }

            auto starty_attr = get_attribute(loc_spec_tag, "starty", loc_data, ReqOpt::OPTIONAL);
            if (starty_attr) {
                region.y.start_expr = starty_attr.value();
            }

            auto endy_attr = get_attribute(loc_spec_tag, "endy", loc_data, ReqOpt::OPTIONAL);
            if (endy_attr) {
                region.y.end_expr = endy_attr.value();
            }

            auto repeatx_attr = get_attribute(loc_spec_tag, "repeatx", loc_data, ReqOpt::OPTIONAL);
            if (repeatx_attr) {
                region.x.repeat_expr = repeatx_attr.value();
            }

            auto repeaty_attr = get_attribute(loc_spec_tag, "repeaty", loc_data, ReqOpt::OPTIONAL);
            if (repeaty_attr) {
                region.y.repeat_expr = repeaty_attr.value();
            }

            auto incrx_attr = get_attribute(loc_spec_tag, "incrx", loc_data, ReqOpt::OPTIONAL);
            if (incrx_attr) {
                region.x.incr_expr = incrx_attr.value();
            }

            auto incry_attr = get_attribute(loc_spec_tag, "incry", loc_data, ReqOpt::OPTIONAL);
            if (incry_attr) {
                region.y.incr_expr = incry_attr.value();
            }

            region.owned_meta = std::make_unique<t_metadata_dict>(meta);
            region.meta = region.owned_meta.get();

            grid_def.layers.at(die_number).loc_defs.emplace_back(std::move(region));
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(loc_spec_tag),
                           vtr::string_fmt("Unrecognized grid location specification type '%s'\n", loc_type).c_str());
        }
    }
}

static void process_device(pugi::xml_node node,
                           t_arch& arch,
                           t_default_fc_spec& arch_def_fc,
                           const pugiutil::loc_data& loc_data) {

    bool custom_switch_block = false;

    // Warn that <timing> is no longer supported
    //TODO: eventually remove
    try {
        expect_child_node_count(node, "timing", 0, loc_data);
    } catch (pugiutil::XmlError& e) {
        std::string msg = e.what();
        msg += ". <timing> has been replaced with the <switch_block> tag.";
        msg += " Please upgrade your architecture file.";
        archfpga_throw(e.filename().c_str(), e.line(), msg.c_str());
    }

    expect_only_children(node, {"sizing", "area", "chan_width_distr", "switch_block", "connection_block", "default_fc", "opin_chanz_connectivity"}, loc_data);

    // <sizing> tag
    pugi::xml_node cur = get_single_child(node, "sizing", loc_data);
    expect_only_attributes(cur, {"R_minW_nmos", "R_minW_pmos"}, loc_data);
    arch.R_minW_nmos = get_attribute(cur, "R_minW_nmos", loc_data).as_float();
    arch.R_minW_pmos = get_attribute(cur, "R_minW_pmos", loc_data).as_float();

    // <area> tag
    cur = get_single_child(node, "area", loc_data);
    expect_only_attributes(cur, {"grid_logic_tile_area"}, loc_data);
    arch.grid_logic_tile_area = get_attribute(cur, "grid_logic_tile_area",
                                              loc_data, ReqOpt::OPTIONAL)
                                    .as_float(0);

    // <chan_width_distr> tag
    cur = get_single_child(node, "chan_width_distr", loc_data, ReqOpt::OPTIONAL);
    expect_only_attributes(cur, {}, loc_data);
    if (cur != nullptr) {
        process_chan_width_distr(cur, arch, loc_data);
    }

    // <connection_block> tag
    cur = get_single_child(node, "connection_block", loc_data);
    expect_only_attributes(cur, {"input_switch_name", "input_inter_die_switch_name"}, loc_data);
    arch.ipin_cblock_switch_name = get_attribute(cur, "input_switch_name", loc_data).as_string();

    // <switch_block> tag
    cur = get_single_child(node, "switch_block", loc_data);
    expect_only_attributes(cur, {"type", "fs", "sub_type", "sub_fs"}, loc_data);
    const char* prop = get_attribute(cur, "type", loc_data).value();
    // Parse attribute 'type', representing the major connectivity pattern for switch blocks
    if (strcmp(prop, "wilton") == 0) {
        arch.sb_type = e_switch_block_type::WILTON;
    } else if (strcmp(prop, "universal") == 0) {
        arch.sb_type = e_switch_block_type::UNIVERSAL;
    } else if (strcmp(prop, "subset") == 0) {
        arch.sb_type = e_switch_block_type::SUBSET;
    } else if (strcmp(prop, "custom") == 0) {
        arch.sb_type = e_switch_block_type::CUSTOM;
        custom_switch_block = true;
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                       vtr::string_fmt("Unknown property %s for switch block type x\n", prop).c_str());
    }

    ReqOpt custom_switchblock_reqd = BoolToReqOpt(!custom_switch_block);
    arch.Fs = get_attribute(cur, "fs", loc_data, custom_switchblock_reqd).as_int(3);

    // <opin_chanz_connectivity> tag
    cur = get_single_child(node, "opin_chanz_connectivity", loc_data, ReqOpt::OPTIONAL);
    expect_only_attributes(cur, {"type"}, loc_data);
    if (cur != nullptr) {
        const std::string_view opin_chanz_connectivity_type = get_attribute(cur, "type", loc_data).value();
        if (opin_chanz_connectivity_type == "per_side") {
            arch.opin_chanz_connectivity_type = e_3d_opin_connectivity_type::PER_SIDE;
        } else if (opin_chanz_connectivity_type == "per_block") {
            arch.opin_chanz_connectivity_type = e_3d_opin_connectivity_type::PER_BLOCK;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                           vtr::string_fmt("Unknown property %s for OPIN-CHANZ connectivity type. \n", prop).c_str());
        }
    }

    process_tileable_device_parameters(&arch, loc_data);

    cur = get_single_child(node, "default_fc", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        arch_def_fc.specified = true;
        expect_only_attributes(cur, {"in_type", "in_val", "out_type", "out_val"}, loc_data);
        process_fc_values(cur, arch_def_fc, loc_data);
    } else {
        arch_def_fc.specified = false;
    }
}

static void process_tileable_device_parameters(t_arch* arch, const pugiutil::loc_data& loc_data) {
    pugi::xml_node cur;

    // Parse attribute 'sub_type', representing the minor connectivity pattern for switch blocks
    // If not specified, the 'sub_type' is the same as major type
    // This option is only valid for tileable routing resource graph builder
    // Note that sub_type does not support custom switch block pattern!!!
    // If 'sub_type' is specified, the custom switch block for 'type' is not allowed!
    std::string sub_type_str = get_attribute(cur, "sub_type", loc_data, BoolToReqOpt(false)).as_string("");
    if (!sub_type_str.empty()) {
        e_switch_block_type sub_type = switch_block_type_from_str(sub_type_str);
        // "full" and "custom" are valid switch_block_type values, but not valid sub_types.
        if (sub_type == e_switch_block_type::UNKNOWN
            || sub_type == e_switch_block_type::FULL
            || sub_type == e_switch_block_type::CUSTOM) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                           "Unknown property %s for switch block subtype x\n", sub_type_str.c_str());
        }
        arch->sb_sub_type = sub_type;
    } else {
        arch->sb_sub_type = arch->sb_type;
    }

    arch->sub_fs = get_attribute(cur, "sub_fs", loc_data, BoolToReqOpt(false)).as_int(arch->Fs);
}

static void process_chan_width_distr(pugi::xml_node node,
                                     t_arch& arch,
                                     const pugiutil::loc_data& loc_data) {
    expect_only_children(node, {"x", "y"}, loc_data);

    pugi::xml_node cur = get_single_child(node, "x", loc_data);
    process_chan_width_distr_dir(cur, &arch.Chans.chan_x_dist, loc_data);

    cur = get_single_child(node, "y", loc_data);
    process_chan_width_distr_dir(cur, &arch.Chans.chan_y_dist, loc_data);
}

static void process_chan_width_distr_dir(pugi::xml_node node,
                                         t_chan* chan,
                                         const pugiutil::loc_data& loc_data) {

    ReqOpt hasXpeak, hasWidth, hasDc;
    hasXpeak = hasWidth = hasDc = ReqOpt::OPTIONAL;

    const char* prop = get_attribute(node, "distr", loc_data).value();
    if (strcmp(prop, "uniform") == 0) {
        chan->type = e_stat::UNIFORM;
    } else if (strcmp(prop, "gaussian") == 0) {
        chan->type = e_stat::GAUSSIAN;
        hasXpeak = hasWidth = hasDc = ReqOpt::REQUIRED;
    } else if (strcmp(prop, "pulse") == 0) {
        chan->type = e_stat::PULSE;
        hasXpeak = hasWidth = hasDc = ReqOpt::REQUIRED;
    } else if (strcmp(prop, "delta") == 0) {
        hasXpeak = hasDc = ReqOpt::REQUIRED;
        chan->type = e_stat::DELTA;
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Unknown property %s for chan_width_distr x\n", prop).c_str());
    }

    chan->peak = get_attribute(node, "peak", loc_data).as_float(ARCH_FPGA_UNDEFINED_VAL);
    chan->width = get_attribute(node, "width", loc_data, hasWidth).as_float(0);
    chan->xpeak = get_attribute(node, "xpeak", loc_data, hasXpeak).as_float(0);
    chan->dc = get_attribute(node, "dc", loc_data, hasDc).as_float(0);
}

static void process_tiles(pugi::xml_node node,
                          std::vector<t_physical_tile_type>& physical_tile_types,
                          std::vector<t_logical_block_type>& logical_block_types,
                          const t_default_fc_spec& arch_def_fc,
                          t_arch& arch,
                          const pugiutil::loc_data& loc_data,
                          const int num_of_avail_layer) {

    // used to find duplicate tile names
    std::set<std::string> tile_type_descriptors;

    // Alloc the type list. Need one additional t_type_descriptors:
    // 1: empty pseudo-type
    t_physical_tile_type EMPTY_PHYSICAL_TILE_TYPE = get_empty_physical_type();
    EMPTY_PHYSICAL_TILE_TYPE.index = 0;
    physical_tile_types.push_back(EMPTY_PHYSICAL_TILE_TYPE);

    // Process the types
    int index = 1; // Skip over 'empty' type

    pugi::xml_node cur_tile_type = node.first_child();
    while (cur_tile_type) {
        check_node(cur_tile_type, "tile", loc_data);

        t_physical_tile_type physical_tile_type;

        physical_tile_type.index = index;

        // Parses the properties fields of the type
        process_tile_props(cur_tile_type, &physical_tile_type, loc_data);

        auto [_, success] = tile_type_descriptors.insert(physical_tile_type.name);
        if (!success) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur_tile_type),
                           vtr::string_fmt("Duplicate tile descriptor name: '%s'.\n", physical_tile_type.name.c_str()).c_str());
        }

        //Warn that gridlocations is no longer supported
        //TODO: eventually remove
        try {
            expect_child_node_count(cur_tile_type, "gridlocations", 0, loc_data);
        } catch (pugiutil::XmlError& e) {
            std::string msg = e.what();
            msg += ". <gridlocations> has been replaced by the <auto_layout> and <device_layout> tags in the <layout> section.";
            msg += " Please upgrade your architecture file.";
            archfpga_throw(e.filename().c_str(), e.line(), msg.c_str());
        }

        // Load switchblock type and location overrides
        pugi::xml_node cur = get_single_child(cur_tile_type, "switchblock_locations", loc_data, ReqOpt::OPTIONAL);
        process_switch_block_locations(cur, &physical_tile_type, arch, loc_data);

        process_sub_tiles(cur_tile_type, &physical_tile_type, logical_block_types, arch.Segments, arch_def_fc, loc_data, num_of_avail_layer);

        // Type fully read
        ++index;

        // Push newly created Types to corresponding vectors
        physical_tile_types.push_back(physical_tile_type);

        // Free this node and get its next sibling node
        cur_tile_type = cur_tile_type.next_sibling(cur_tile_type.name());
    }
}

static void mark_IO_types(std::vector<t_physical_tile_type>& physical_tile_types) {
    for (t_physical_tile_type& type : physical_tile_types) {
        type.is_input_type = false;
        type.is_output_type = false;

        std::unordered_set<t_logical_block_type_ptr> equivalent_sites = get_equivalent_sites_set(&type);

        for (const t_logical_block_type_ptr& equivalent_site : equivalent_sites) {
            if (block_type_contains_blif_model(equivalent_site, LogicalModels::MODEL_INPUT)) {
                type.is_input_type = true;
                break;
            }
        }

        for (const t_logical_block_type_ptr& equivalent_site : equivalent_sites) {
            if (block_type_contains_blif_model(equivalent_site, LogicalModels::MODEL_OUTPUT)) {
                type.is_output_type = true;
                break;
            }
        }
    }
}

static void process_tile_props(pugi::xml_node node,
                               t_physical_tile_type* physical_tile_type,
                               const pugiutil::loc_data& loc_data) {
    expect_only_attributes(node, {"name", "width", "height", "area"}, loc_data);

    // Load type name
    auto prop = get_attribute(node, "name", loc_data).value();
    physical_tile_type->name = prop;

    // Load properties
    physical_tile_type->width = get_attribute(node, "width", loc_data, ReqOpt::OPTIONAL).as_uint(1);
    physical_tile_type->height = get_attribute(node, "height", loc_data, ReqOpt::OPTIONAL).as_uint(1);
    physical_tile_type->area = get_attribute(node, "area", loc_data, ReqOpt::OPTIONAL).as_float(ARCH_FPGA_UNDEFINED_VAL);

    if (atof(prop) < 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Area for type %s must be non-negative\n", physical_tile_type->name.c_str()).c_str());
    }
}

static t_pin_counts process_sub_tile_ports(pugi::xml_node Parent,
                                           t_sub_tile* sub_tile,
                                           const pugiutil::loc_data& loc_data) {
    int num_ports = 0;
    for (auto port_type : {"input", "output", "clock"}) {
        num_ports += count_children(Parent, port_type, loc_data, ReqOpt::OPTIONAL);
    }

    int port_index = 0;
    int absolute_first_pin_index = 0;

    // used to find duplicate port names
    std::set<std::string> sub_tile_port_names;

    for (auto port_type : {"input", "output", "clock"}) {
        int port_index_by_type = 0;
        pugi::xml_node cur = get_first_child(Parent, port_type, loc_data, ReqOpt::OPTIONAL);
        while (cur) {
            t_physical_tile_port port;

            port.index = port_index;
            port.absolute_first_pin_index = absolute_first_pin_index;
            port.port_index_by_type = port_index_by_type;
            process_tile_port(cur, &port, loc_data);

            //Check port name duplicates
            auto [_, subtile_success] = sub_tile_port_names.insert(port.name);
            if (!subtile_success) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Duplicate port names in subtile '%s': port '%s'\n",
                                               sub_tile->name.c_str(), port.name)
                                   .c_str());
            }

            //Push port
            sub_tile->ports.push_back(port);

            /* get next iteration */
            port_index++;
            port_index_by_type++;
            absolute_first_pin_index += port.num_pins;

            cur = cur.next_sibling(cur.name());
        }
    }

    VTR_ASSERT(port_index == num_ports);

    t_pin_counts pin_counts;

    /* Count stats on the number of each type of pin */
    for (const auto& port : sub_tile->ports) {
        if (port.type == IN_PORT && !port.is_clock) {
            pin_counts.input += port.num_pins;
        } else if (port.type == OUT_PORT) {
            pin_counts.output += port.num_pins;
        } else {
            VTR_ASSERT(port.is_clock && port.type == IN_PORT);
            pin_counts.clock += port.num_pins;
        }
    }

    return pin_counts;
}

static void process_tile_port(pugi::xml_node node,
                              t_physical_tile_port* port,
                              const pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_attributes = {"name", "num_pins", "equivalent"};

    if (node.name() == "input"s || node.name() == "clock"s) {
        expected_attributes.emplace_back("is_non_clock_global");
    }

    expect_only_attributes(node, expected_attributes, loc_data);

    const char* prop = get_attribute(node, "name", loc_data).value();
    port->name = vtr::strdup(prop);

    prop = get_attribute(node, "equivalent", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
    if (prop) {
        if (prop == "none"s) {
            port->equivalent = PortEquivalence::NONE;
        } else if (prop == "full"s) {
            port->equivalent = PortEquivalence::FULL;
        } else if (prop == "instance"s) {
            if (node.name() == "output"s) {
                port->equivalent = PortEquivalence::INSTANCE;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Invalid pin equivalence '%s' for %s port.", prop, node.name()).c_str());
            }
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Invalid pin equivalence '%s'.", prop).c_str());
        }
    }
    port->num_pins = get_attribute(node, "num_pins", loc_data).as_int(0);
    port->is_non_clock_global = get_attribute(node,
                                              "is_non_clock_global", loc_data, ReqOpt::OPTIONAL)
                                    .as_bool(false);

    if (port->num_pins <= 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Invalid number of pins %d for %s port.", port->num_pins, node.name()).c_str());
    }

    if (0 == strcmp(node.name(), "input")) {
        port->type = IN_PORT;
        port->is_clock = false;

    } else if (0 == strcmp(node.name(), "output")) {
        port->type = OUT_PORT;
        port->is_clock = false;

    } else if (0 == strcmp(node.name(), "clock")) {
        port->type = IN_PORT;
        port->is_clock = true;

        if (port->is_non_clock_global) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Port %s cannot be both a clock and a non-clock simultaneously\n",
                                           node.name())
                               .c_str());
        }

    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Unknown port type %s", node.name()).c_str());
    }
}

static void process_tile_equivalent_sites(pugi::xml_node Parent,
                                          t_sub_tile* sub_tile,
                                          t_physical_tile_type* physical_tile_type,
                                          std::vector<t_logical_block_type>& logical_block_types,
                                          const pugiutil::loc_data& loc_data) {
    expect_only_children(Parent, {"site"}, loc_data);

    if (count_children(Parent, "site", loc_data) < 1) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                       vtr::string_fmt("There are no sites corresponding to this tile: %s.\n", sub_tile->name.c_str()).c_str());
    }

    pugi::xml_node cur_site = Parent.first_child();
    while (cur_site) {
        check_node(cur_site, "site", loc_data);

        expect_only_attributes(cur_site, {"pb_type", "pin_mapping"}, loc_data);
        // Load equivalent site name
        auto prop = std::string(get_attribute(cur_site, "pb_type", loc_data).value());

        auto logical_block_type = get_type_by_name<t_logical_block_type>(prop.c_str(), logical_block_types);

        auto pin_mapping = get_attribute(cur_site, "pin_mapping", loc_data, ReqOpt::OPTIONAL).as_string("direct");

        if (0 == strcmp(pin_mapping, "custom")) {
            // Pin mapping between Tile and Pb Type is user-defined
            process_equivalent_site_custom_connection(cur_site, sub_tile, physical_tile_type, logical_block_type, prop, loc_data);
        } else if (0 == strcmp(pin_mapping, "direct")) {
            process_equivalent_site_direct_connection(cur_site, sub_tile, physical_tile_type, logical_block_type, loc_data);
        }

        if (0 == strcmp(logical_block_type->pb_type->name, prop.c_str())) {
            sub_tile->equivalent_sites.push_back(logical_block_type);

            check_port_direct_mappings(physical_tile_type, sub_tile, logical_block_type);
        }

        cur_site = cur_site.next_sibling(cur_site.name());
    }
}

static void process_equivalent_site_direct_connection(pugi::xml_node Parent,
                                                      t_sub_tile* sub_tile,
                                                      t_physical_tile_type* physical_tile_type,
                                                      const t_logical_block_type* logical_block_type,
                                                      const pugiutil::loc_data& loc_data) {
    int num_pins = (int)sub_tile->sub_tile_to_tile_pin_indices.size() / sub_tile->capacity.total();

    if (num_pins != logical_block_type->pb_type->num_pins) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                       vtr::string_fmt("Pin definition differ between site %s and tile %s. User-defined pin mapping is required.\n",
                                       logical_block_type->pb_type->name,
                                       sub_tile->name.c_str())
                           .c_str());
    }

    vtr::bimap<t_logical_pin, t_physical_pin> directs_map;

    for (int npin = 0; npin < num_pins; npin++) {
        t_physical_pin physical_pin(npin);
        t_logical_pin logical_pin(npin);

        directs_map.insert(logical_pin, physical_pin);
    }

    physical_tile_type->tile_block_pin_directs_map[logical_block_type->index][sub_tile->index] = directs_map;
}

static void process_equivalent_site_custom_connection(pugi::xml_node Parent,
                                                      t_sub_tile* sub_tile,
                                                      t_physical_tile_type* physical_tile_type,
                                                      const t_logical_block_type* logical_block_type,
                                                      const std::string& site_name,
                                                      const pugiutil::loc_data& loc_data) {
    expect_only_children(Parent, {"direct"}, loc_data);

    if (count_children(Parent, "direct", loc_data) < 1) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                       vtr::string_fmt("There are no direct pin mappings between site %s and tile %s.\n",
                                       site_name.c_str(), sub_tile->name.c_str())
                           .c_str());
    }

    vtr::bimap<t_logical_pin, t_physical_pin> directs_map;

    pugi::xml_node cur_direct = Parent.first_child();

    while (cur_direct) {
        check_node(cur_direct, "direct", loc_data);

        expect_only_attributes(cur_direct, {"from", "to"}, loc_data);

        // `from` attribute is relative to the physical tile pins
        const std::string from = get_attribute(cur_direct, "from", loc_data).value();

        // `to` attribute is relative to the logical block pins
        const std::string to = get_attribute(cur_direct, "to", loc_data).value();

        auto from_pins = process_pin_string<t_sub_tile*>(cur_direct, sub_tile, from.c_str(), loc_data);
        auto to_pins = process_pin_string<t_logical_block_type_ptr>(cur_direct, logical_block_type, to.c_str(), loc_data);

        // Checking that the number of pins is exactly the same
        if (from_pins.second - from_pins.first != to_pins.second - to_pins.first) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                           vtr::string_fmt("The number of pins specified in the direct pin mapping is "
                                           "not equivalent for Physical Tile %s and Logical Block %s.\n",
                                           sub_tile->name.c_str(), logical_block_type->name.c_str())
                               .c_str());
        }

        int num_pins = from_pins.second - from_pins.first;
        for (int i = 0; i < num_pins; i++) {
            t_physical_pin physical_pin(from_pins.first + i);
            t_logical_pin logical_pin(to_pins.first + i);

            auto result = directs_map.insert(logical_pin, physical_pin);
            if (!result.second) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Parent),
                               vtr::string_fmt("Duplicate logical pin (%d) to physical pin (%d) mappings found for "
                                               "Physical Tile %s and Logical Block %s.\n",
                                               logical_pin.pin, physical_pin.pin, sub_tile->name.c_str(), logical_block_type->name.c_str())
                                   .c_str());
            }
        }

        cur_direct = cur_direct.next_sibling(cur_direct.name());
    }

    physical_tile_type->tile_block_pin_directs_map[logical_block_type->index][sub_tile->index] = directs_map;
}

static void process_pin_locations(pugi::xml_node Locations,
                                  t_physical_tile_type* physical_tile_type,
                                  t_sub_tile* sub_tile,
                                  t_pin_locs* pin_locs,
                                  const pugiutil::loc_data& loc_data,
                                  const int num_of_avail_layer) {
    const char* prop;
    e_pin_location_distr distribution;

    if (Locations) {
        expect_only_attributes(Locations, {"pattern"}, loc_data);

        prop = get_attribute(Locations, "pattern", loc_data).value();
        if (strcmp(prop, "spread") == 0) {
            distribution = e_pin_location_distr::SPREAD;
        } else if (strcmp(prop, "perimeter") == 0) {
            distribution = e_pin_location_distr::PERIMETER;
        } else if (strcmp(prop, "spread_inputs_perimeter_outputs") == 0) {
            distribution = e_pin_location_distr::SPREAD_INPUTS_PERIMETER_OUTPUTS;
        } else if (strcmp(prop, "custom") == 0) {
            distribution = e_pin_location_distr::CUSTOM;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                           vtr::string_fmt("%s is an invalid pin location pattern.\n", prop).c_str());
        }
    } else {
        distribution = e_pin_location_distr::SPREAD;
        prop = "spread";
    }

    if (pin_locs->is_distribution_set()) {
        if (pin_locs->distribution != distribution) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                           vtr::string_fmt("Sub Tile %s has a different pin location pattern (%s) with respect "
                                           "to the sibling sub tiles",
                                           sub_tile->name.c_str(), prop)
                               .c_str());
        }
    } else {
        pin_locs->distribution = distribution;
        pin_locs->set_distribution();
    }

    const int sub_tile_index = sub_tile->index;

    // Load the pin locations
    if (distribution == e_pin_location_distr::CUSTOM) {
        expect_only_children(Locations, {"loc"}, loc_data);

        pugi::xml_node cur = Locations.first_child();
        // check for duplications ([0..3][0..type->width-1][0..type->height-1])
        std::set<std::tuple<e_side, int, int>> seen_sides;
        while (cur) {
            check_node(cur, "loc", loc_data);

            expect_only_attributes(cur, {"side", "xoffset", "yoffset"}, loc_data);

            // Get offset (height, width, layer)
            int x_offset = get_attribute(cur, "xoffset", loc_data, ReqOpt::OPTIONAL).as_int(0);
            int y_offset = get_attribute(cur, "yoffset", loc_data, ReqOpt::OPTIONAL).as_int(0);

            // Get side
            e_side side = TOP;
            prop = get_attribute(cur, "side", loc_data).value();
            if (0 == strcmp(prop, "left")) {
                side = LEFT;
            } else if (0 == strcmp(prop, "top")) {
                side = TOP;
            } else if (0 == strcmp(prop, "right")) {
                side = RIGHT;
            } else if (0 == strcmp(prop, "bottom")) {
                side = BOTTOM;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("'%s' is not a valid side.\n", prop).c_str());
            }

            if ((x_offset < 0) || (x_offset >= physical_tile_type->width)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("'%d' is an invalid horizontal offset for type '%s' (must be within [0, %d]).\n",
                                               x_offset, physical_tile_type->name.c_str(), physical_tile_type->width - 1)
                                   .c_str());
            }
            if ((y_offset < 0) || (y_offset >= physical_tile_type->height)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("'%d' is an invalid vertical offset for type '%s' (must be within [0, %d]).\n",
                                               y_offset, physical_tile_type->name.c_str(), physical_tile_type->height - 1)
                                   .c_str());
            }

            // Check for duplicate side specifications, since the code below silently overwrites if there are duplicates
            auto side_offset = std::make_tuple(side, x_offset, y_offset);
            if (seen_sides.contains(side_offset)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                               vtr::string_fmt("Duplicate pin location side/offset specification."
                                               " Only a single <loc> per side/xoffset/yoffset/layer_offset is permitted.\n")
                                   .c_str());
            }
            seen_sides.insert(side_offset);

            // Go through lists of pins
            const std::vector<std::string> tokens = vtr::StringToken(cur.child_value()).split(" \t\n");
            int count = (int)tokens.size();
            if (count > 0) {
                for (int pin = 0; pin < count; ++pin) {
                    // Store location assignment
                    pin_locs->assignments[sub_tile_index][x_offset][y_offset][side].emplace_back(tokens[pin].c_str());
                    /* Advance through list of pins in this location */
                }
            }
            cur = cur.next_sibling(cur.name());
        }

        // Verify that all top-level pins have had their locations specified

        // Record all the specified pins, (capacity, port_name, index)
        std::map<int, std::map<std::string, std::set<int>>> port_pins_with_specified_locations;
        for (int l = 0; l < num_of_avail_layer; ++l) {
            for (int w = 0; w < physical_tile_type->width; ++w) {
                for (int h = 0; h < physical_tile_type->height; ++h) {
                    for (e_side side : TOTAL_2D_SIDES) {
                        for (const std::string& token : pin_locs->assignments[sub_tile_index][w][h][side]) {
                            InstPort inst_port(token);

                            //A pin specification should contain only the block name, and not any instance count information
                            //A pin specification may contain instance count, but should be in the range of capacity
                            int inst_lsb = 0;
                            int inst_msb = sub_tile->capacity.total() - 1;
                            if (inst_port.instance_low_index() != InstPort::UNSPECIFIED || inst_port.instance_high_index() != InstPort::UNSPECIFIED) {
                                /* Extract range numbers */
                                inst_lsb = inst_port.instance_low_index();
                                inst_msb = inst_port.instance_high_index();
                                if (inst_lsb > inst_msb) {
                                    std::swap(inst_lsb, inst_msb);
                                }
                                /* Check if we have a valid range */
                                if (inst_lsb < 0 || inst_msb > sub_tile->capacity.total() - 1) {
                                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                                                   vtr::string_fmt("Pin location specification '%s' contain an out-of-range instance. Expect [%d:%d]",
                                                                   token.c_str(), 0, sub_tile->capacity.total() - 1)
                                                       .c_str());
                                }
                            }

                            //Check that the block name matches
                            if (inst_port.instance_name() != sub_tile->name) {
                                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                                               vtr::string_fmt("Mismatched sub tile name in pin location specification (expected '%s' was '%s')",
                                                               sub_tile->name.c_str(), inst_port.instance_name().c_str())
                                                   .c_str());
                            }

                            int pin_low_idx = inst_port.port_low_index();
                            int pin_high_idx = inst_port.port_high_index();

                            if (pin_low_idx == InstPort::UNSPECIFIED && pin_high_idx == InstPort::UNSPECIFIED) {
                                //Empty range, so full port

                                //Find the matching pb type to get the total number of pins
                                const t_physical_tile_port* port = nullptr;
                                for (const auto& tmp_port : sub_tile->ports) {
                                    if (tmp_port.name == inst_port.port_name()) {
                                        port = &tmp_port;
                                        break;
                                    }
                                }

                                if (port) {
                                    pin_low_idx = 0;
                                    pin_high_idx = port->num_pins - 1;
                                } else {
                                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                                                   vtr::string_fmt("Failed to find port named '%s' on block '%s'",
                                                                   inst_port.port_name().c_str(), sub_tile->name.c_str())
                                                       .c_str());
                                }
                            }
                            VTR_ASSERT(pin_low_idx >= 0);
                            VTR_ASSERT(pin_high_idx >= 0);

                            for (int iinst = inst_lsb + sub_tile->capacity.low; iinst <= inst_msb + sub_tile->capacity.low; ++iinst) {
                                for (int ipin = pin_low_idx; ipin <= pin_high_idx; ++ipin) {
                                    //Record that the pin has it's location specified
                                    port_pins_with_specified_locations[iinst][inst_port.port_name()].insert(ipin);
                                }
                            }
                        }
                    }
                }
            }
        }

        //Check for any pins missing location specs
        for (int iinst = sub_tile->capacity.low; iinst < sub_tile->capacity.high; ++iinst) {
            for (const t_physical_tile_port& port : sub_tile->ports) {
                for (int ipin = 0; ipin < port.num_pins; ++ipin) {
                    if (!port_pins_with_specified_locations[iinst][port.name].contains(ipin)) {
                        //Missing
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(Locations),
                                       vtr::string_fmt("Pin '%s[%d].%s[%d]' has no pin location specified (a location is required for pattern=\"custom\")",
                                                       sub_tile->name.c_str(), iinst, port.name, ipin)
                                           .c_str());
                    }
                }
            }
        }
    } else if (Locations) {
        //Non-custom pin locations. There should be no child tags
        expect_child_node_count(Locations, 0, loc_data);
    }
}

static void process_sub_tiles(pugi::xml_node node,
                              t_physical_tile_type* physical_tile_type,
                              std::vector<t_logical_block_type>& logical_block_types,
                              const std::vector<t_segment_inf>& segments,
                              const t_default_fc_spec& arch_def_fc,
                              const pugiutil::loc_data& loc_data,
                              const int num_of_avail_layer) {
    pugi::xml_node cur;

    const size_t num_sub_tiles = count_children(node, "sub_tile", loc_data);
    const size_t width = physical_tile_type->width;
    const size_t height = physical_tile_type->height;
    const size_t num_sides = 4;

    t_pin_locs pin_locs;
    pin_locs.assignments.resize({num_sub_tiles, width, height, num_sides});

    if (num_sub_tiles == 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("No sub tile found for the Physical Tile %s.\n"
                                       "At least one sub tile is needed to correctly describe the Physical Tile.\n",
                                       physical_tile_type->name.c_str())
                           .c_str());
    }

    // used to find duplicate subtile names
    std::set<std::string> sub_tile_names;

    // used to assign indices to subtiles
    int subtile_index = 0;

    pugi::xml_node cur_sub_tile = get_first_child(node, "sub_tile", loc_data);
    while (cur_sub_tile) {
        t_sub_tile sub_tile;

        sub_tile.index = subtile_index;

        expect_only_attributes(cur_sub_tile, {"name", "capacity"}, loc_data);

        /* Load type name */
        const char* name = get_attribute(cur_sub_tile, "name", loc_data).value();

        //Check Sub Tile name duplicates
        auto [_, success] = sub_tile_names.insert(name);
        if (!success) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur),
                           vtr::string_fmt("Duplicate Sub Tile names in tile '%s': Sub Tile'%s'\n",
                                           physical_tile_type->name.c_str(), name)
                               .c_str());
        }

        sub_tile.name = name;

        // Load properties
        int capacity = get_attribute(cur_sub_tile, "capacity", loc_data, ReqOpt::OPTIONAL).as_int(1);
        sub_tile.capacity.set(physical_tile_type->capacity, physical_tile_type->capacity + capacity - 1);
        physical_tile_type->capacity += capacity;

        // Process sub tile port definitions
        const auto pin_counts = process_sub_tile_ports(cur_sub_tile, &sub_tile, loc_data);

        // Map Sub Tile physical pins with the Physical Tile Type physical pins.
        // This takes into account the capacity of each sub tiles to add the correct offset.
        for (int ipin = 0; ipin < capacity * pin_counts.total(); ipin++) {
            sub_tile.sub_tile_to_tile_pin_indices.push_back(physical_tile_type->num_pins + ipin);
        }

        sub_tile.num_phy_pins = pin_counts.total() * capacity;

        // Assign pin counts to the Physical Tile Type
        physical_tile_type->num_input_pins += capacity * pin_counts.input;
        physical_tile_type->num_output_pins += capacity * pin_counts.output;
        physical_tile_type->num_clock_pins += capacity * pin_counts.clock;
        physical_tile_type->num_pins += capacity * pin_counts.total();
        physical_tile_type->num_inst_pins += pin_counts.total();

        // Assign drivers and receivers count to Physical Tile Type
        physical_tile_type->num_receivers += capacity * pin_counts.input;
        physical_tile_type->num_drivers += capacity * pin_counts.output;

        cur = get_single_child(cur_sub_tile, "pinlocations", loc_data, ReqOpt::OPTIONAL);
        process_pin_locations(cur, physical_tile_type, &sub_tile, &pin_locs, loc_data, num_of_avail_layer);

        // Load Fc
        cur = get_single_child(cur_sub_tile, "fc", loc_data, ReqOpt::OPTIONAL);
        process_fc(cur, physical_tile_type, sub_tile, pin_counts, segments, arch_def_fc, loc_data);

        // Load equivalent sites information
        cur = get_single_child(cur_sub_tile, "equivalent_sites", loc_data, ReqOpt::REQUIRED);
        process_tile_equivalent_sites(cur, &sub_tile, physical_tile_type, logical_block_types, loc_data);

        physical_tile_type->sub_tiles.push_back(sub_tile);

        subtile_index++;

        cur_sub_tile = cur_sub_tile.next_sibling(cur_sub_tile.name());
    }

    // Initialize pinloc data structure.
    int num_pins = physical_tile_type->num_pins;
    physical_tile_type->pinloc.resize({width, height, num_sides}, std::vector<bool>(num_pins, false));

    setup_pin_classes(physical_tile_type);
    load_pin_loc(cur, physical_tile_type, &pin_locs, loc_data, num_of_avail_layer);
}

/* Takes in node pointing to <typelist> and loads all the
 * child type objects. */
static void process_complex_blocks(pugi::xml_node node,
                                   std::vector<t_logical_block_type>& logical_block_types,
                                   const t_arch& arch,
                                   const bool timing_enabled,
                                   const pugiutil::loc_data& loc_data,
                                   bool device_model_warnings) {
    // used to find duplicate pb_types names
    std::set<std::string> pb_type_descriptors;

    // Alloc the type list. Need one additional t_type_descriptors:
    // 1: empty pseudo-type
    t_logical_block_type EMPTY_LOGICAL_BLOCK_TYPE = get_empty_logical_type();
    EMPTY_LOGICAL_BLOCK_TYPE.index = 0;
    logical_block_types.push_back(std::move(EMPTY_LOGICAL_BLOCK_TYPE));

    // Process the types
    int index = 1; // Skip over 'empty' type

    pugi::xml_node cur_block_type = node.first_child();
    while (cur_block_type) {
        int pb_type_idx = 0;

        check_node(cur_block_type, "pb_type", loc_data);

        t_logical_block_type logical_block_type;

        expect_only_attributes(cur_block_type, {"name"}, loc_data);

        // Load type name
        auto prop = get_attribute(cur_block_type, "name", loc_data).value();
        logical_block_type.name = prop;

        auto [_, success] = pb_type_descriptors.insert(logical_block_type.name);
        if (!success) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(cur_block_type),
                           vtr::string_fmt("Duplicate pb_type descriptor name: '%s'.\n", logical_block_type.name.c_str()).c_str());
        }

        // Load pb_type info to assign to the Logical Block Type
        logical_block_type.pb_type = new t_pb_type;
        logical_block_type.pb_type->name = vtr::strdup(logical_block_type.name.c_str());
        process_pb_type(cur_block_type, logical_block_type.pb_type, nullptr, timing_enabled, arch, loc_data, pb_type_idx, device_model_warnings);

        logical_block_type.index = index;

        // Type fully read
        ++index;

        // Push newly created Types to corresponding vectors
        logical_block_types.push_back(std::move(logical_block_type));

        // Free this node and get its next sibling node
        cur_block_type = cur_block_type.next_sibling(cur_block_type.name());
    }
}

static std::vector<t_segment_inf> process_segments(pugi::xml_node parent,
                                                   const std::vector<t_arch_switch_inf>& switches,
                                                   int num_layers,
                                                   const bool timing_enabled,
                                                   const bool switchblocklist_required,
                                                   const pugiutil::loc_data& loc_data) {
    const char* tmp;

    std::vector<t_segment_inf> segs;

    pugi::xml_node sub_elem;
    pugi::xml_node node;

    // Count the number of segs specified in the architecture file.
    int num_segs = count_children(parent, "segment", loc_data);

    // Alloc segment list
    if (num_segs > 0) {
        segs.resize(num_segs);
    }

    // Load the segments.
    node = get_first_child(parent, "segment", loc_data);

    bool x_axis_seg_found = false; // Flags to see if we have any x-directed segment type specified
    bool y_axis_seg_found = false; // Flags to see if we have any y-directed segment type specified
    bool z_axis_seg_found = false; // Flags to see if we have any z-directed segment type specified

    for (int i = 0; i < num_segs; ++i) {
        /* Get segment name */
        tmp = get_attribute(node, "name", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (tmp) {
            segs[i].name = tmp;
        } else {
            /* if switch block is "custom", then you have to provide a name for segment */
            if (switchblocklist_required) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("No name specified for the segment #%d.\n", i).c_str());
            }
            /* set name to default: "unnamed_segment_<segment_index>" */
            std::stringstream ss;
            ss << "unnamed_segment_" << i;
            std::string dummy = ss.str();
            tmp = dummy.c_str();
            segs[i].name = tmp;
        }

        /* Get segment length */
        int length = 1; /* DEFAULT */
        tmp = get_attribute(node, "length", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (tmp) {
            if (strcmp(tmp, "longline") == 0) {
                segs[i].longline = true;
            } else {
                length = vtr::atoi(tmp);
            }
        }
        segs[i].length = length;

        // Get the frequency
        segs[i].frequency = 1; /* DEFAULT */
        tmp = get_attribute(node, "freq", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (tmp) {
            segs[i].frequency = (int)(atof(tmp) * MAX_CHANNEL_WIDTH);
        }

        // Get timing info
        ReqOpt TIMING_ENABLE_REQD = BoolToReqOpt(timing_enabled);
        segs[i].Rmetal = get_attribute(node, "Rmetal", loc_data, TIMING_ENABLE_REQD).as_float(0);
        segs[i].Cmetal = get_attribute(node, "Cmetal", loc_data, TIMING_ENABLE_REQD).as_float(0);

        /*Get parallel axis*/

        segs[i].parallel_axis = e_parallel_axis::BOTH_AXIS; // DEFAULT value if no axis is specified
        tmp = get_attribute(node, "axis", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);

        if (tmp) {
            if (strcmp(tmp, "x") == 0) {
                segs[i].parallel_axis = e_parallel_axis::X_AXIS;
                x_axis_seg_found = true;
            } else if (strcmp(tmp, "y") == 0) {
                segs[i].parallel_axis = e_parallel_axis::Y_AXIS;
                y_axis_seg_found = true;
            } else if (strcmp(tmp, "z") == 0) {
                segs[i].parallel_axis = e_parallel_axis::Z_AXIS;
                z_axis_seg_found = true;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Unsupported parallel axis type: %s\n", tmp).c_str());
            }
        } else {
            x_axis_seg_found = true;
            y_axis_seg_found = true;
        }

        // Get segment resource type
        tmp = get_attribute(node, "res_type", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);

        if (tmp) {
            auto it = std::ranges::find(RES_TYPE_STRING, std::string_view(tmp));
            if (it != RES_TYPE_STRING.end()) {
                segs[i].res_type = static_cast<SegResType>(std::distance(RES_TYPE_STRING.begin(), it));
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Unsupported segment res_type: %s\n", tmp).c_str());
            }
        }

        /* Get Power info */
        /*
         * (*segs)[i].Cmetal_per_m = get_attribute(node, "Cmetal_per_m", false,
         * 0.);*/

        // Set of expected subtags (exact subtags are dependent on parameters)
        std::vector<std::string> expected_subtags;

        if (!segs[i].longline) {
            // Long line doesn't accept <sb> or <cb> since it assumes full population
            expected_subtags.emplace_back("sb");
            expected_subtags.emplace_back("cb");
        }

        // Get the type
        tmp = get_attribute(node, "type", loc_data).value();
        if (0 == strcmp(tmp, "bidir")) {
            segs[i].directionality = BI_DIRECTIONAL;

            //Bidir requires the following tags
            expected_subtags.emplace_back("wire_switch");
            expected_subtags.emplace_back("opin_switch");
        }

        else if (0 == strcmp(tmp, "unidir")) {
            segs[i].directionality = UNI_DIRECTIONAL;

            //Unidir requires the following tags
            expected_subtags.emplace_back("mux");
            expected_subtags.emplace_back("bend");
            expected_subtags.emplace_back("mux_inter_die");

            //with the following two tags, we can allow the architecture file to define
            //different muxes with different delays for wires with different directions
            expected_subtags.emplace_back("mux_inc");
            expected_subtags.emplace_back("mux_dec");
        }

        else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Invalid switch type '%s'.\n", tmp).c_str());
        }

        // Verify only expected sub-tags are found
        expect_only_children(node, expected_subtags, loc_data);

        // Get the wire and opin switches, or mux switch if unidir
        if (UNI_DIRECTIONAL == segs[i].directionality) {
            //Get the switch name for same die wire and track connections
            sub_elem = get_single_child(node, "mux", loc_data, ReqOpt::OPTIONAL);
            tmp = get_attribute(sub_elem, "name", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);

            //check if <mux> tag is defined in the architecture, otherwise we should look for <mux_inc> and <mux_dec>
            if (tmp) {
                /* Match names */
                int switch_idx = find_switch_by_name(switches, tmp);
                if (switch_idx < 0) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                                   vtr::string_fmt("'%s' is not a valid mux name.\n", tmp).c_str());
                }

                /* Unidir muxes must have the same switch
                 * for wire and opin fanin since there is
                 * really only the mux in unidir. */
                segs[i].arch_wire_switch = switch_idx;
                segs[i].arch_opin_switch = switch_idx;
            } else { //if a general mux is not defined, we should look for specific mux for each direction in the architecture file
                sub_elem = get_single_child(node, "mux_inc", loc_data, ReqOpt::OPTIONAL);
                tmp = get_attribute(sub_elem, "name", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
                if (!tmp) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                                   vtr::string_fmt("if mux is not specified in a wire segment, both mux_inc and mux_dec should be specified").c_str());
                } else {
                    /* Match names */
                    int switch_idx = find_switch_by_name(switches, tmp);
                    if (switch_idx < 0) {
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                                       vtr::string_fmt("'%s' is not a valid mux name.\n", tmp).c_str());
                    }

                    /* Unidir muxes must have the same switch
                     * for wire and opin fanin since there is
                     * really only the mux in unidir. */
                    segs[i].arch_wire_switch = switch_idx;
                    segs[i].arch_opin_switch = switch_idx;
                }

                sub_elem = get_single_child(node, "mux_dec", loc_data, ReqOpt::OPTIONAL);
                tmp = get_attribute(sub_elem, "name", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
                if (!tmp) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                                   vtr::string_fmt("if mux is not specified in a wire segment, both mux_inc and mux_dec should be specified").c_str());
                } else {
                    /* Match names */
                    int switch_idx = find_switch_by_name(switches, tmp);
                    if (switch_idx < 0) {
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                                       vtr::string_fmt("'%s' is not a valid mux name.\n", tmp).c_str());
                    }

                    /* Unidir muxes must have the same switch
                     * for wire and opin fanin since there is
                     * really only the mux in unidir. */
                    segs[i].arch_wire_switch_dec = switch_idx;
                    segs[i].arch_opin_switch_dec = switch_idx;
                }
            }
        } else {
            VTR_ASSERT(BI_DIRECTIONAL == segs[i].directionality);
            sub_elem = get_single_child(node, "wire_switch", loc_data);
            tmp = get_attribute(sub_elem, "name", loc_data).value();

            /* Match names */
            int switch_idx = find_switch_by_name(switches, tmp);
            if (switch_idx < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                               vtr::string_fmt("'%s' is not a valid wire_switch name.\n", tmp).c_str());
            }
            segs[i].arch_wire_switch = switch_idx;
            sub_elem = get_single_child(node, "opin_switch", loc_data);
            tmp = get_attribute(sub_elem, "name", loc_data).value();

            /* Match names */
            switch_idx = find_switch_by_name(switches, tmp);
            if (switch_idx < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                               vtr::string_fmt("'%s' is not a valid opin_switch name.\n", tmp).c_str());
            }
            segs[i].arch_opin_switch = switch_idx;
        }

        /* Setup the CB list if they give one, otherwise use full */
        segs[i].cb.resize(length);
        for (int j = 0; j < length; ++j) {
            segs[i].cb[j] = true;
        }
        sub_elem = get_single_child(node, "cb", loc_data, ReqOpt::OPTIONAL);
        if (sub_elem) {
            process_cb_sb(sub_elem, segs[i].cb, loc_data);
        }

        /* Setup the SB list if they give one, otherwise use full */
        segs[i].sb.resize(length + 1);
        for (int j = 0; j < (length + 1); ++j) {
            segs[i].sb[j] = true;
        }
        sub_elem = get_single_child(node, "sb", loc_data, ReqOpt::OPTIONAL);
        if (sub_elem) {
            process_cb_sb(sub_elem, segs[i].sb, loc_data);
        }

        // Setup the bend list if they give one, otherwise use default
        if (length > 1) {
            segs[i].is_bend = false;
            sub_elem = get_single_child(node, "bend", loc_data, ReqOpt::OPTIONAL);
            if (sub_elem) {
                process_bend(sub_elem, segs[i], (length - 1), loc_data);
            }
        }

        // Store the index of this segment in segs vector
        segs[i].seg_index = i;
        // Get next node
        node = node.next_sibling(node.name());
    }
    // We need at least one type of segment that applies to each of x- and y-directed wiring.

    if (!x_axis_seg_found || !y_axis_seg_found) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("At least one segment per-axis needs to get specified if no segments with non-specified (default) axis attribute exist.").c_str());
    }

    if (num_layers > 1 && !z_axis_seg_found) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("At least one segment along Z axis needs to get specified if for 3D architectures.").c_str());
    }

    return segs;
}

static void process_bend(pugi::xml_node node, t_segment_inf& segment, const int len, const pugiutil::loc_data& loc_data) {
    std::vector<int>& list = segment.bend;
    std::vector<int>& part_len = segment.part_len;
    bool& is_bend = segment.is_bend;

    std::string tmp = get_attribute(node, "type", loc_data).value();
    if (tmp == "pattern") {
        int i = 0;

        // Get the content string
        std::string content = node.child_value();
        for (char c : content) {
            switch (c) {
                case ' ':
                case '\t':
                case '\n':
                    break;
                case '-':
                    list.push_back(0);
                    break;
                case 'U':
                    list.push_back(1);
                    is_bend = true;
                    break;
                case 'D':
                    list.push_back(2);
                    is_bend = true;
                    break;
                case 'B':
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                                   "B pattern is not supported in current version\n");
                    break;
                default:
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                                   "Invalid character %c in CB or SB depopulation list.\n",
                                   c);
            }
        }

        if (list.size() != size_t(len)) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           "Wrong length of bend list (%d). Expect %d symbols.\n",
                           i, len);
        }
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       "'%s' is not a valid type for specifying bend list.\n",
                       tmp.c_str());
    }

    // TODO: Add a comment to explain this and this function overall
    int tmp_len = 1;
    int sum_len = 0;
    for (size_t i_len = 0; i_len < list.size(); i_len++) {
        if (list[i_len] == 0) {
            tmp_len++;
        } else if (list[i_len] != 0) {
            VTR_ASSERT(tmp_len < (int)list.size() + 1);
            part_len.push_back(tmp_len);
            sum_len += tmp_len;
            tmp_len = 1;
        }
    }

    // add the last clip of segment
    if (sum_len < (int)list.size() + 1)
        part_len.push_back(list.size() + 1 - sum_len);
}

static void calculate_custom_sb_locations(const pugiutil::loc_data& loc_data,
                                          const pugi::xml_node& sub_elem,
                                          const int grid_width,
                                          const int grid_height,
                                          t_switchblock_inf& sb) {
    auto startx_attr = get_attribute(sub_elem, "startx", loc_data, ReqOpt::OPTIONAL);
    auto endx_attr = get_attribute(sub_elem, "endx", loc_data, ReqOpt::OPTIONAL);

    auto starty_attr = get_attribute(sub_elem, "starty", loc_data, ReqOpt::OPTIONAL);
    auto endy_attr = get_attribute(sub_elem, "endy", loc_data, ReqOpt::OPTIONAL);

    auto repeatx_attr = get_attribute(sub_elem, "repeatx", loc_data, ReqOpt::OPTIONAL);
    auto repeaty_attr = get_attribute(sub_elem, "repeaty", loc_data, ReqOpt::OPTIONAL);

    auto incrx_attr = get_attribute(sub_elem, "incrx", loc_data, ReqOpt::OPTIONAL);
    auto incry_attr = get_attribute(sub_elem, "incry", loc_data, ReqOpt::OPTIONAL);

    // parse the values from the architecture file and fill out SB region information
    vtr::FormulaParser p;

    vtr::t_formula_data vars;
    vars.set_var_value("W", grid_width);
    vars.set_var_value("H", grid_height);

    sb.specified_loc.reg_x.start = startx_attr.empty() ? 0 : p.parse_formula(startx_attr.value(), vars);
    sb.specified_loc.reg_y.start = starty_attr.empty() ? 0 : p.parse_formula(starty_attr.value(), vars);

    sb.specified_loc.reg_x.end = endx_attr.empty() ? (grid_width - 1) : p.parse_formula(endx_attr.value(), vars);
    sb.specified_loc.reg_y.end = endy_attr.empty() ? (grid_height - 1) : p.parse_formula(endy_attr.value(), vars);

    sb.specified_loc.reg_x.repeat = repeatx_attr.empty() ? 0 : p.parse_formula(repeatx_attr.value(), vars);
    sb.specified_loc.reg_y.repeat = repeaty_attr.empty() ? 0 : p.parse_formula(repeaty_attr.value(), vars);

    sb.specified_loc.reg_x.incr = incrx_attr.empty() ? 1 : p.parse_formula(incrx_attr.value(), vars);
    sb.specified_loc.reg_y.incr = incry_attr.empty() ? 1 : p.parse_formula(incry_attr.value(), vars);
}

/* Processes the switchblocklist section from the xml architecture file.
 * See vpr/SRC/route/build_switchblocks.c for a detailed description of this
 * switch block format */
static void process_switch_blocks(pugi::xml_node Parent, t_arch* arch, const pugiutil::loc_data& loc_data) {

    /* get the number of switchblocks */
    const int num_switchblocks = count_children(Parent, "switchblock", loc_data);
    arch->switchblocks.reserve(num_switchblocks);

    int layout_index = -1;
    for (layout_index = 0; layout_index < (int)arch->grid_layouts.size(); layout_index++) {
        if (arch->grid_layouts.at(layout_index).name == arch->device_layout) {
            //found the used layout
            break;
        }
    }

    // read-in all switchblock data
    pugi::xml_node node = get_first_child(Parent, "switchblock", loc_data);
    for (int i_sb = 0; i_sb < num_switchblocks; i_sb++) {
        /* use a temp variable which will be assigned to switchblocks later */
        t_switchblock_inf sb;

        // get name
        const char* tmp = get_attribute(node, "name", loc_data).as_string(nullptr);
        if (tmp) {
            sb.name = tmp;
        }

        /* get type */
        tmp = get_attribute(node, "type", loc_data).as_string(nullptr);
        if (tmp) {
            if (0 == strcmp(tmp, "bidir")) {
                sb.directionality = BI_DIRECTIONAL;
            } else if (0 == strcmp(tmp, "unidir")) {
                sb.directionality = UNI_DIRECTIONAL;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Unsopported switchblock type: %s\n", tmp).c_str());
            }
        }

        // get the switchblock location
        pugi::xml_node sub_elem = get_single_child(node, "switchblock_location", loc_data);
        tmp = get_attribute(sub_elem, "type", loc_data).as_string(nullptr);
        if (tmp) {
            auto sb_location_iter = SB_LOCATION_STRING_MAP.find(tmp);
            if (sb_location_iter == SB_LOCATION_STRING_MAP.end()) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                               vtr::string_fmt("unrecognized switchblock location: %s\n", tmp).c_str());
            } else {
                sb.location = sb_location_iter->second;
            }
        }

        // Get the switchblock coordinate only if sb.location is set to E_XY_SPECIFIED
        if (sb.location == e_sb_location::E_XY_SPECIFIED) {
            if (arch->device_layout == "auto") {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                               vtr::string_fmt("Specifying SB locations for auto layout devices are not supported yet!\n").c_str());
            }
            expect_only_attributes(sub_elem,
                                   {"x", "y", "type",
                                    "startx", "endx", "repeatx", "incrx",
                                    "starty", "endy", "repeaty", "incry"},
                                   loc_data);

            // Callers which do not select a device layout (e.g. Parmys) have no grid to check against
            bool has_grid = layout_index < (int)arch->grid_layouts.size();
            int grid_width = has_grid ? arch->grid_layouts[layout_index].width : 0;
            int grid_height = has_grid ? arch->grid_layouts[layout_index].height : 0;

            // Absolute location that this SB must be applied to, -1 if not specified
            sb.specified_loc.x = get_attribute(sub_elem, "x", loc_data, ReqOpt::OPTIONAL).as_int(ARCH_FPGA_UNDEFINED_VAL);
            sb.specified_loc.y = get_attribute(sub_elem, "y", loc_data, ReqOpt::OPTIONAL).as_int(ARCH_FPGA_UNDEFINED_VAL);

            // Check if the absolute value is within the device grid width and height
            if (has_grid && (sb.specified_loc.x >= grid_width || sb.specified_loc.y >= grid_height)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sub_elem),
                               vtr::string_fmt("Location (%d,%d) is not valid within the grid! grid dimensions are: (%d,%d)\n",
                                               sb.specified_loc.x, sb.specified_loc.y, grid_width, grid_height)
                                   .c_str());
            }

            // if the switchblock exact location is not specified and a region is specified within the architecture file,
            // we have to parse the region specification and apply the SB pattern to all the locations fall into the specified
            // region based on device width and height.
            if (has_grid && sb.specified_loc.x == ARCH_FPGA_UNDEFINED_VAL && sb.specified_loc.y == ARCH_FPGA_UNDEFINED_VAL) {
                calculate_custom_sb_locations(loc_data, sub_elem, grid_width, grid_height, sb);
            }
        }

        // get switchblock permutation functions
        sub_elem = get_first_child(node, "switchfuncs", loc_data);
        read_sb_switchfuncs(sub_elem, sb, loc_data);

        read_sb_wireconns(arch->switches, node, sb, loc_data);

        // run error checks on switch blocks
        check_switchblock(sb, arch);

        // assign the sb to the switchblocks vector
        arch->switchblocks.push_back(sb);

        node = node.next_sibling(node.name());
    }
}

static void process_cb_sb(pugi::xml_node node, std::vector<bool>& list, const pugiutil::loc_data& loc_data) {
    const char* tmp = nullptr;
    int len = list.size();

    // Check the type. We only support 'pattern' for now.
    // Should add frac back eventually.
    tmp = get_attribute(node, "type", loc_data).value();
    if (0 == strcmp(tmp, "pattern")) {
        int i = 0;

        // Get the content string
        tmp = node.child_value();
        while (*tmp) {
            switch (*tmp) {
                case ' ':
                case '\t':
                case '\n':
                    break;
                case 'T':
                case '1':
                    if (i >= len) {
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                                       vtr::string_fmt("CB or SB depopulation is too long (%d). It should be %d symbols for CBs and %d symbols for SBs.\n",
                                                       i, len - 1, len)
                                           .c_str());
                    }
                    list[i] = true;
                    ++i;
                    break;
                case 'F':
                case '0':
                    if (i >= len) {
                        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                                       vtr::string_fmt("CB or SB depopulation is too long (%d). It should be %d symbols for CBs and %d symbols for SBs.\n",
                                                       i, len - 1, len)
                                           .c_str());
                    }
                    list[i] = false;
                    ++i;
                    break;
                default:
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                                   vtr::string_fmt("Invalid character %c in CB or SB depopulation list.\n",
                                                   *tmp)
                                       .c_str());
            }
            ++tmp;
        }
        if (i < len) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("CB or SB depopulation is too short (%d). It should be %d symbols for CBs and %d symbols for SBs.\n",
                                           i, len - 1, len)
                               .c_str());
        }
    }

    else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("'%s' is not a valid type for specifying cb and sb depopulation.\n", tmp).c_str());
    }
}

static std::vector<t_arch_switch_inf> process_switches(pugi::xml_node Parent,
                                                       const bool timing_enabled,
                                                       const pugiutil::loc_data& loc_data) {
    ReqOpt TIMING_ENABLE_REQD = BoolToReqOpt(timing_enabled);

    /* Count the children and check they are switches */
    int n_switches = count_children(Parent, "switch", loc_data);
    std::vector<t_arch_switch_inf> switches;

    /* Alloc switch list */
    if (n_switches > 0) {
        switches.resize(n_switches);
    }

    // Load the switches.
    pugi::xml_node node = get_first_child(Parent, "switch", loc_data);
    for (int i = 0; i < n_switches; ++i) {
        t_arch_switch_inf& arch_switch = switches[i];

        const char* switch_name = get_attribute(node, "name", loc_data).value();

        /* Check if the switch has conflicts with any reserved names */
        if (0 == strcmp(switch_name, VPR_DELAYLESS_SWITCH_NAME)) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Switch name '%s' is a reserved name for VPR internal usage! Please use another  name.\n",
                                           switch_name)
                               .c_str());
        }

        const char* type_name = get_attribute(node, "type", loc_data).value();

        // Check for switch name collisions
        for (int j = 0; j < i; ++j) {
            if (switches[j].name == switch_name) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Two switches with the same name '%s' were found.\n",
                                               switch_name)
                                   .c_str());
            }
        }
        arch_switch.name = switch_name;

        /* Figure out the type of switch */
        /* As noted above, due to their configuration of pass transistors feeding into a buffer,
         * only multiplexers and tristate buffers have an internal capacitance element.         */

        e_switch_type type = e_switch_type::MUX;
        if (0 == strcmp(type_name, "mux")) {
            type = e_switch_type::MUX;
            expect_only_attributes(node, {"type", "name", "R", "Cin", "Cout", "Cinternal", "Tdel", "buf_size", "power_buf_size", "mux_trans_size"}, " with type '"s + type_name + "'"s, loc_data);

        } else if (0 == strcmp(type_name, "tristate")) {
            type = e_switch_type::TRISTATE;
            expect_only_attributes(node, {"type", "name", "R", "Cin", "Cout", "Cinternal", "Tdel", "buf_size", "power_buf_size"}, " with type '"s + type_name + "'"s, loc_data);

        } else if (0 == strcmp(type_name, "buffer")) {
            type = e_switch_type::BUFFER;
            expect_only_attributes(node, {"type", "name", "R", "Cin", "Cout", "Tdel", "buf_size", "power_buf_size"}, " with type '"s + type_name + "'"s, loc_data);

        } else if (0 == strcmp(type_name, "pass_gate")) {
            type = e_switch_type::PASS_GATE;
            expect_only_attributes(node, {"type", "name", "R", "Cin", "Cout", "Tdel"}, " with type '"s + type_name + "'"s, loc_data);

        } else if (0 == strcmp(type_name, "short")) {
            type = e_switch_type::SHORT;
            expect_only_attributes(node, {"type", "name", "R", "Cin", "Cout", "Tdel"}, " with type "s + type_name + "'"s, loc_data);
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Invalid switch type '%s'.\n", type_name).c_str());
        }
        arch_switch.set_type(type);

        arch_switch.R = get_attribute(node, "R", loc_data, TIMING_ENABLE_REQD).as_float(0);

        ReqOpt COUT_REQD = TIMING_ENABLE_REQD;
        ReqOpt CIN_REQD = TIMING_ENABLE_REQD;
        // We have defined the Cinternal parameter as optional, so that the user may specify an
        // architecture without Cinternal without breaking the program flow.
        ReqOpt CINTERNAL_REQD = ReqOpt::OPTIONAL;

        if (arch_switch.type() == e_switch_type::SHORT) {
            //Cin/Cout are optional on shorts, since they really only have one capacitance
            CIN_REQD = ReqOpt::OPTIONAL;
            COUT_REQD = ReqOpt::OPTIONAL;
        }
        arch_switch.Cin = get_attribute(node, "Cin", loc_data, CIN_REQD).as_float(0);
        arch_switch.Cout = get_attribute(node, "Cout", loc_data, COUT_REQD).as_float(0);
        arch_switch.Cinternal = get_attribute(node, "Cinternal", loc_data, CINTERNAL_REQD).as_float(0);

        if (arch_switch.type() == e_switch_type::MUX) {
            //Only muxes have mux transistors
            arch_switch.mux_trans_size = get_attribute(node, "mux_trans_size", loc_data, ReqOpt::OPTIONAL).as_float(1);
        } else {
            arch_switch.mux_trans_size = 0.;
        }

        if (arch_switch.type() == e_switch_type::SHORT
            || arch_switch.type() == e_switch_type::PASS_GATE) {
            //No buffers
            arch_switch.buf_size_type = e_buffer_size::ABSOLUTE;
            arch_switch.buf_size = 0.;
            arch_switch.power_buffer_type = POWER_BUFFER_TYPE_ABSOLUTE_SIZE;
            arch_switch.power_buffer_size = 0.;
        } else {
            auto buf_size_attrib = get_attribute(node, "buf_size", loc_data, ReqOpt::OPTIONAL);
            if (!buf_size_attrib || buf_size_attrib.as_string() == std::string("auto")) {
                arch_switch.buf_size_type = e_buffer_size::AUTO;
                arch_switch.buf_size = 0.;
            } else {
                arch_switch.buf_size_type = e_buffer_size::ABSOLUTE;
                arch_switch.buf_size = buf_size_attrib.as_float();
            }

            auto power_buf_size = get_attribute(node, "power_buf_size", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
            if (power_buf_size == nullptr) {
                arch_switch.power_buffer_type = POWER_BUFFER_TYPE_AUTO;
            } else if (strcmp(power_buf_size, "auto") == 0) {
                arch_switch.power_buffer_type = POWER_BUFFER_TYPE_AUTO;
            } else {
                arch_switch.power_buffer_type = POWER_BUFFER_TYPE_ABSOLUTE_SIZE;
                arch_switch.power_buffer_size = (float)vtr::atof(power_buf_size);
            }

            arch_switch.intra_tile = false;
        }

        //Load the Tdel (which may be specified with sub-tags)
        process_switch_tdel(node, timing_enabled, arch_switch, loc_data);

        /* Get next switch element */
        node = node.next_sibling(node.name());
    }

    return switches;
}

static void process_switch_tdel(pugi::xml_node node, const bool timing_enabled, t_arch_switch_inf& arch_switch, const pugiutil::loc_data& loc_data) {
    pugi::xml_attribute Tdel_attr = get_attribute(node, "Tdel", loc_data, ReqOpt::OPTIONAL);
    int num_Tdel_children = count_children(node, "Tdel", loc_data, ReqOpt::OPTIONAL);

    // Delay should not be specified as a Tdel property AND a Tdel child
    if (Tdel_attr && num_Tdel_children != 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Switch delay should be specified as EITHER a Tdel property OR as a child of the switch node, not both").c_str());
    }

    if (Tdel_attr) {
        // Delay specified as a constant, used as both the min and max delay
        float Tdel_value = Tdel_attr.as_float();
        arch_switch.set_Tdel(t_arch_switch_inf::UNDEFINED_FANIN, Tdel_value, Tdel_value);
    } else if (num_Tdel_children != 0) {
        // Delay specified by Tdel children. Either a single child without
        // num_inputs (fixed delay), or one child per switch fan-in.
        std::set<int> seen_fanins;
        for (pugi::xml_node Tdel_child = get_first_child(node, "Tdel", loc_data); Tdel_child; Tdel_child = Tdel_child.next_sibling(Tdel_child.name())) {
            expect_only_attributes(Tdel_child, {"num_inputs", "delay", "min", "max"}, loc_data);

            int num_inputs = t_arch_switch_inf::UNDEFINED_FANIN;
            pugi::xml_attribute num_inputs_attr = get_attribute(Tdel_child, "num_inputs", loc_data, ReqOpt::OPTIONAL);
            if (num_inputs_attr) {
                num_inputs = num_inputs_attr.as_int(0);
            } else if (num_Tdel_children != 1) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Tdel_child),
                               vtr::string_fmt("A Tdel node without num_inputs gives a fixed delay and must be the only Tdel node of the switch").c_str());
            }

            if (seen_fanins.contains(num_inputs)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(Tdel_child),
                               vtr::string_fmt("Tdel node specified num_inputs (%d) that has already been specified by another Tdel node", num_inputs).c_str());
            }
            seen_fanins.insert(num_inputs);

            const auto [Tdel_min, Tdel_max] = process_switch_tdel_child_delays(Tdel_child, loc_data);
            arch_switch.set_Tdel(num_inputs, Tdel_min, Tdel_max);
        }
    } else {
        // No delay info specified for switch
        if (timing_enabled) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("Switch should contain intrinsic delay information if timing is enabled").c_str());
        } else {
            // Set a default value
            arch_switch.set_Tdel(t_arch_switch_inf::UNDEFINED_FANIN, 0., 0.);
        }
    }
}

static std::pair<float, float> process_switch_tdel_child_delays(pugi::xml_node tdel_node, const pugiutil::loc_data& loc_data) {
    pugi::xml_attribute delay_attr = get_attribute(tdel_node, "delay", loc_data, ReqOpt::OPTIONAL);
    pugi::xml_attribute min_attr = get_attribute(tdel_node, "min", loc_data, ReqOpt::OPTIONAL);
    pugi::xml_attribute max_attr = get_attribute(tdel_node, "max", loc_data, ReqOpt::OPTIONAL);

    if (delay_attr) {
        if (min_attr || max_attr) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(tdel_node),
                           vtr::string_fmt("Tdel node should specify EITHER delay OR min/max, not both").c_str());
        }
        float delay = delay_attr.as_float();
        return {delay, delay};
    }

    if (!min_attr && !max_attr) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(tdel_node),
                       vtr::string_fmt("Tdel node should specify delay, or both min and max").c_str());
    }
    // A single delay is given with delay, so min and max must be given together
    if (!max_attr) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(tdel_node),
                       vtr::string_fmt("Tdel node specifies min without max").c_str());
    }
    if (!min_attr) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(tdel_node),
                       vtr::string_fmt("Tdel node specifies max without min").c_str());
    }

    float max_delay = max_attr.as_float();
    float min_delay = min_attr.as_float();
    if (min_delay < 0.) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(tdel_node),
                       vtr::string_fmt("Tdel node min (%g) should not be negative", min_delay).c_str());
    }
    if (min_delay > max_delay) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(tdel_node),
                       vtr::string_fmt("Tdel node min (%g) should not be larger than max (%g)", min_delay, max_delay).c_str());
    }
    return {min_delay, max_delay};
}

static std::vector<t_direct_inf> process_directs(pugi::xml_node Parent,
                                                 const std::vector<t_arch_switch_inf>& switches,
                                                 const pugiutil::loc_data& loc_data) {
    /* Count the children and check they are direct connections */
    expect_only_children(Parent, {"direct"}, loc_data);
    int num_directs = count_children(Parent, "direct", loc_data);
    std::vector<t_direct_inf> directs(num_directs);

    /* Load the directs. */
    pugi::xml_node node = get_first_child(Parent, "direct", loc_data);
    for (int i = 0; i < num_directs; ++i) {
        expect_only_attributes(node, {"name", "from_pin", "to_pin", "x_offset", "y_offset", "z_offset", "switch_name", "from_side", "to_side"}, loc_data);

        const char* direct_name = get_attribute(node, "name", loc_data).value();
        /* Check for direct name collisions */
        for (int j = 0; j < i; ++j) {
            if (directs[j].name == direct_name) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Two directs with the same name '%s' were found.\n",
                                               direct_name)
                                   .c_str());
            }
        }
        directs[i].name = direct_name;

        /* Figure out the source pin and sink pin name */
        const char* from_pin_name = get_attribute(node, "from_pin", loc_data).value();
        const char* to_pin_name = get_attribute(node, "to_pin", loc_data).value();

        /* Check that to_pin and the from_pin are not the same */
        if (0 == strcmp(to_pin_name, from_pin_name)) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("The source pin and sink pin are the same: %s.\n",
                                           to_pin_name)
                               .c_str());
        }
        directs[i].from_pin = from_pin_name;
        directs[i].to_pin = to_pin_name;

        directs[i].x_offset = get_attribute(node, "x_offset", loc_data).as_int(0);
        directs[i].y_offset = get_attribute(node, "y_offset", loc_data).as_int(0);
        directs[i].sub_tile_offset = get_attribute(node, "z_offset", loc_data).as_int(0);

        std::string from_side_str = get_attribute(node, "from_side", loc_data, ReqOpt::OPTIONAL).value();
        directs[i].from_side = string_to_side(from_side_str);
        std::string to_side_str = get_attribute(node, "to_side", loc_data, ReqOpt::OPTIONAL).value();
        directs[i].to_side = string_to_side(to_side_str);

        //Set the optional switch type
        const char* switch_name = get_attribute(node, "switch_name", loc_data, ReqOpt::OPTIONAL).as_string(nullptr);
        if (switch_name != nullptr) {
            //Look-up the user defined switch
            int switch_idx = find_switch_by_name(switches, switch_name);
            if (switch_idx < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("Could not find switch named '%s' in switch list.\n",
                                               switch_name)
                                   .c_str());
            }
            directs[i].switch_type = switch_idx; //Save the correct switch index
        } else {
            //If not defined, use the delayless switch by default
            //TODO: find a better way of indicating this.  Ideally, we would
            //specify the delayless switch index here, but it does not appear
            //to be defined at this point.
            directs[i].switch_type = -1;
        }

        directs[i].line = loc_data.line(node);
        /* Should I check that the direct chain offset is not greater than the chip? How? */

        /* Get next direct element */
        node = node.next_sibling(node.name());
    }

    return directs;
}

/// @brief Parses the <clocknetworks>'s <metal_layers> section into a name -> t_metal_layer map.
static void process_clock_metal_layers(pugi::xml_node parent,
                                       std::unordered_map<std::string, t_metal_layer>& metal_layers,
                                       const pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_attributes = {"name", "Rmetal", "Cmetal"};
    std::vector<std::string> expected_children = {"metal_layer"};

    pugi::xml_node metal_layers_parent = get_single_child(parent, "metal_layers", loc_data);
    int num_metal_layers = count_children(metal_layers_parent, "metal_layer", loc_data);

    pugi::xml_node curr_layer = get_first_child(metal_layers_parent, "metal_layer", loc_data);
    for (int i = 0; i < num_metal_layers; i++) {
        expect_only_children(metal_layers_parent, expected_children, loc_data);
        expect_only_attributes(curr_layer, expected_attributes, loc_data);

        // Get metal layer values: name, r_metal, and c_metal
        std::string name(get_attribute(curr_layer, "name", loc_data).value());
        t_metal_layer metal_layer;
        metal_layer.r_metal = get_attribute(curr_layer, "Rmetal", loc_data).as_float(0.);
        metal_layer.c_metal = get_attribute(curr_layer, "Cmetal", loc_data).as_float(0.);

        // Insert metal layer into map
        auto itter = metal_layers.find(name);
        if (itter != metal_layers.end()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_layer),
                           vtr::string_fmt("Two metal layers with the same name '%s' were found.\n",
                                           name.c_str())
                               .c_str());
        }
        metal_layers.insert({name, metal_layer});

        curr_layer = curr_layer.next_sibling(curr_layer.name());
    }
}

/// @brief Parses every <clock_network> child (rib, spine, or clock_switch_grid) into
/// clock_networks.
static void process_clock_networks(pugi::xml_node parent,
                                   std::vector<t_clock_network_arch>& clock_networks,
                                   const std::vector<t_arch_switch_inf>& switches,
                                   t_arch* arch,
                                   pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_spine_attributes = {"name", "num_inst", "metal_layer", "starty", "endy", "x", "repeatx", "repeaty", "endx"};
    std::vector<std::string> expected_rib_attributes = {"name", "num_inst", "metal_layer", "startx", "endx", "y", "repeatx", "repeaty", "endy"};
    std::vector<std::string> expected_switch_grid_attributes = {"metal_layer", "startx", "starty", "repeatx", "repeaty", "chan_w", "switch_name", "switch_block_type", "length", "directionality"};
    std::vector<std::string> expected_children = {"rib", "spine", "clock_switch_grid"};

    int num_clock_networks = count_children(parent, "clock_network", loc_data);
    pugi::xml_node curr_network = get_first_child(parent, "clock_network", loc_data);
    for (int i = 0; i < num_clock_networks; i++) {
        expect_only_children(curr_network, expected_children, loc_data);

        t_clock_network_arch clock_network;

        std::string name(get_attribute(curr_network, "name", loc_data).value());
        clock_network.name = name;
        clock_network.num_inst = get_attribute(curr_network, "num_inst", loc_data).as_int(0);
        bool is_supported_clock_type = false;
        pugi::xml_node curr_type;

        // Parse spine
        curr_type = get_single_child(curr_network, "spine", loc_data, ReqOpt::OPTIONAL);
        if (curr_type) {
            expect_only_attributes(curr_network, expected_spine_attributes, loc_data);

            is_supported_clock_type = true;
            clock_network.type = e_clock_type::SPINE;

            std::string metal_layer(get_attribute(curr_type, "metal_layer", loc_data).value());
            std::string starty(get_attribute(curr_type, "starty", loc_data).value());
            std::string endy(get_attribute(curr_type, "endy", loc_data).value());
            std::string x(get_attribute(curr_type, "x", loc_data).value());

            std::string repeatx = get_attribute(curr_type, "repeatx", loc_data, ReqOpt::OPTIONAL).as_string("W");
            std::string repeaty = get_attribute(curr_type, "repeaty", loc_data, ReqOpt::OPTIONAL).as_string("H");

            // Upper bound on how far this spine repeats/tiles across x (its own
            // tiling direction, via repeatx). Defaults to the full device width,
            // i.e. tile all the way to the device edge as before; a smaller bound
            // lets a spine repeat within only part of the device (e.g. one clock
            // quadrant).
            std::string end_x = get_attribute(curr_type, "endx", loc_data, ReqOpt::OPTIONAL).as_string("W");

            clock_network.metal_layer = metal_layer;
            clock_network.wire.start = starty;
            clock_network.wire.end = endy;
            clock_network.wire.position = x;
            clock_network.repeat.x = repeatx;
            clock_network.repeat.y = repeaty;
            clock_network.repeat.end_x = end_x;

            process_clock_switch_points(curr_type, clock_network, switches, loc_data);
        }

        // Parse rib
        curr_type = get_single_child(curr_network, "rib", loc_data, ReqOpt::OPTIONAL);
        if (curr_type) {
            expect_only_attributes(curr_network, expected_spine_attributes, loc_data);

            is_supported_clock_type = true;
            clock_network.type = e_clock_type::RIB;

            std::string metal_layer(get_attribute(curr_type, "metal_layer", loc_data).value());
            std::string startx(get_attribute(curr_type, "startx", loc_data).value());
            std::string endx(get_attribute(curr_type, "endx", loc_data).value());
            std::string y(get_attribute(curr_type, "y", loc_data).value());

            std::string repeatx = get_attribute(curr_type, "repeatx", loc_data, ReqOpt::OPTIONAL).as_string("W");
            std::string repeaty = get_attribute(curr_type, "repeaty", loc_data, ReqOpt::OPTIONAL).as_string("H");

            // Upper bound on how far this rib repeats/tiles across y (its own
            // tiling direction, via repeaty). Defaults to the full device height,
            // i.e. tile all the way to the device edge as before; a smaller bound
            // lets a rib repeat within only part of the device (e.g. one clock
            // quadrant).
            std::string end_y = get_attribute(curr_type, "endy", loc_data, ReqOpt::OPTIONAL).as_string("H");

            clock_network.metal_layer = metal_layer;
            clock_network.wire.start = startx;
            clock_network.wire.end = endx;
            clock_network.wire.position = y;
            clock_network.repeat.x = repeatx;
            clock_network.repeat.y = repeaty;
            clock_network.repeat.end_y = end_y;

            process_clock_switch_points(curr_type, clock_network, switches, loc_data);
        }

        // Parse clock_switch_grid
        curr_type = get_single_child(curr_network, "clock_switch_grid", loc_data, ReqOpt::OPTIONAL);
        if (curr_type) {
            expect_only_attributes(curr_type, expected_switch_grid_attributes, loc_data);

            is_supported_clock_type = true;
            clock_network.type = e_clock_type::SWITCH_GRID;

            std::string metal_layer(get_attribute(curr_type, "metal_layer", loc_data).value());
            std::string startx(get_attribute(curr_type, "startx", loc_data).value());
            std::string starty(get_attribute(curr_type, "starty", loc_data).value());
            std::string chan_w(get_attribute(curr_type, "chan_w", loc_data).value());

            const char* switch_name = get_attribute(curr_type, "switch_name", loc_data).value();
            int grid_switch_idx = find_switch_by_name(switches, switch_name);
            if (grid_switch_idx < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_type),
                               vtr::string_fmt("'%s' is not a valid switch name.\n", switch_name).c_str());
            }

            std::string repeatx = get_attribute(curr_type, "repeatx", loc_data, ReqOpt::OPTIONAL).as_string("W");
            std::string repeaty = get_attribute(curr_type, "repeaty", loc_data, ReqOpt::OPTIONAL).as_string("H");

            clock_network.switch_grid.metal_layer = metal_layer;
            clock_network.switch_grid.startx = startx;
            clock_network.switch_grid.starty = starty;
            clock_network.switch_grid.repeatx = repeatx;
            clock_network.switch_grid.repeaty = repeaty;
            clock_network.switch_grid.chan_w = chan_w;
            clock_network.switch_grid.switch_name = switch_name;
            clock_network.switch_grid.arch_switch_idx = grid_switch_idx;

            std::string directionality_str = get_attribute(curr_type, "directionality", loc_data).as_string();
            e_directionality directionality;
            if (directionality_str == "bidir") {
                directionality = BI_DIRECTIONAL;
            } else if (directionality_str == "unidir") {
                directionality = UNI_DIRECTIONAL;
            } else {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_type),
                               vtr::string_fmt("Unknown directionality '%s' for clock_switch_grid. "
                                               "Expected one of: bidir, unidir.\n",
                                               directionality_str.c_str())
                                   .c_str());
            }
            clock_network.switch_grid.directionality = directionality;

            std::string switch_block_type_str = get_attribute(curr_type, "switch_block_type", loc_data, ReqOpt::OPTIONAL).as_string("full");
            e_switch_block_type switch_block_type = switch_block_type_from_str(switch_block_type_str);
            if (switch_block_type == e_switch_block_type::UNKNOWN) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_type),
                               vtr::string_fmt("Unknown switch_block_type '%s' for clock_switch_grid. "
                                               "Expected one of: full, subset, wilton, universal, custom.\n",
                                               switch_block_type_str.c_str())
                                   .c_str());
            }
            clock_network.switch_grid.switch_block_type = switch_block_type;
            if (switch_block_type == e_switch_block_type::CUSTOM) {
                process_clock_switch_grid_patterns(curr_type, clock_network, directionality, arch, loc_data);
            }

            clock_network.switch_grid.length = get_attribute(curr_type, "length", loc_data, ReqOpt::OPTIONAL).as_string("1");

            process_clock_switch_grid_points(curr_type, clock_network, switches, loc_data);
        }

        // Currently their is only support for ribs, spines, and switch grids
        if (!is_supported_clock_type) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_type),
                           vtr::string_fmt("Found no supported clock network type for '%s' clock network.\n"
                                           "Currently there is only support for rib, spine, and clock_switch_grid networks.\n",
                                           name.c_str())
                               .c_str());
        }

        clock_networks.push_back(clock_network);
        curr_network = curr_network.next_sibling(curr_network.name());
    }
}

/// @brief Parses the <switch_point> children of a rib/spine <clock_network> (its drive
/// and tap points) into clock_network.drive/clock_network.tap.
static void process_clock_switch_points(pugi::xml_node parent,
                                        t_clock_network_arch& clock_network,
                                        const std::vector<t_arch_switch_inf>& switches,
                                        pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_spine_drive_attributes = {"name", "type", "yoffset", "switch_name"};
    std::vector<std::string> expected_rib_drive_attributes = {"name", "type", "xoffset", "switch_name"};
    std::vector<std::string> expected_spine_tap_attributes = {"name", "type", "yoffset", "yincr"};
    std::vector<std::string> expected_rib_tap_attributes = {"name", "type", "xoffset", "xincr"};
    std::vector<std::string> expected_children = {"switch_point"};

    int num_clock_switches = count_children(parent, "switch_point", loc_data);
    pugi::xml_node curr_switch = get_first_child(parent, "switch_point", loc_data);

    // TODO: currently only supporting one drive and one tap per rib/spine. Should change
    // to support multiple taps.

    // TODO: ensure switch name is unique for every switch of this clock network
    for (int i = 0; i < num_clock_switches; i++) {
        expect_only_children(curr_switch, expected_children, loc_data);

        std::string switch_type(get_attribute(curr_switch, "type", loc_data).value());
        if (switch_type == "drive") {
            t_clock_drive drive;

            std::string name(get_attribute(curr_switch, "name", loc_data).value());
            const char* offset;
            if (clock_network.type == e_clock_type::SPINE) {
                expect_only_attributes(curr_switch, expected_spine_drive_attributes, loc_data);
                offset = get_attribute(curr_switch, "yoffset", loc_data).value();
            } else {
                VTR_ASSERT(clock_network.type == e_clock_type::RIB);
                expect_only_attributes(curr_switch, expected_rib_drive_attributes, loc_data);
                offset = get_attribute(curr_switch, "xoffset", loc_data).value();
            }

            // get switch index
            const char* switch_name = get_attribute(curr_switch, "switch_name", loc_data).value();
            int switch_idx = find_switch_by_name(switches, switch_name);
            if (switch_idx < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_switch),
                               vtr::string_fmt("'%s' is not a valid switch name.\n", switch_name).c_str());
            }

            drive.name = name;
            drive.offset = offset;
            drive.arch_switch_idx = switch_idx;
            clock_network.drive = drive;

        } else if (switch_type == "tap") {
            t_clock_taps tap;

            std::string name(get_attribute(curr_switch, "name", loc_data).value());
            const char* offset;
            const char* increment;
            if (clock_network.type == e_clock_type::SPINE) {
                expect_only_attributes(curr_switch, expected_spine_tap_attributes, loc_data);
                offset = get_attribute(curr_switch, "yoffset", loc_data).value();
                increment = get_attribute(curr_switch, "yincr", loc_data, ReqOpt::OPTIONAL).as_string("0");
            } else {
                VTR_ASSERT(clock_network.type == e_clock_type::RIB);
                expect_only_attributes(curr_switch, expected_rib_tap_attributes, loc_data);
                offset = get_attribute(curr_switch, "xoffset", loc_data).value();
                increment = get_attribute(curr_switch, "xincr", loc_data, ReqOpt::OPTIONAL).as_string("0");
            }

            tap.name = name;
            tap.offset = offset;
            tap.increment = increment;
            clock_network.tap = tap;

        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_switch),
                           vtr::string_fmt("Found unsupported switch type for '%s' clock network.\n"
                                           "Currently there is only support for drive and tap switch types.\n",
                                           clock_network.name.c_str())
                               .c_str());
        }

        curr_switch = curr_switch.next_sibling(curr_switch.name());
    }
}

/// @brief Parses the <switch_point> children of a <clock_switch_grid> (its drive and tap
/// points) into clock_network.switch_grid.switch_points.
static void process_clock_switch_grid_points(pugi::xml_node parent,
                                             t_clock_network_arch& clock_network,
                                             const std::vector<t_arch_switch_inf>& switches,
                                             pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_drive_attributes = {"name", "type", "xoffset", "yoffset", "switch_name"};
    std::vector<std::string> expected_tap_attributes = {"name", "type", "xoffset", "yoffset", "xincr", "yincr"};
    std::vector<std::string> expected_children = {"switch_point"};

    int num_switch_points = count_children(parent, "switch_point", loc_data);
    pugi::xml_node curr_switch = get_first_child(parent, "switch_point", loc_data);

    for (int i = 0; i < num_switch_points; i++) {
        expect_only_children(curr_switch, expected_children, loc_data);

        std::string switch_type(get_attribute(curr_switch, "type", loc_data).value());

        t_clock_switch_grid_point point;
        point.name = get_attribute(curr_switch, "name", loc_data).value();

        if (switch_type == "drive") {
            expect_only_attributes(curr_switch, expected_drive_attributes, loc_data);

            point.type = e_clock_switch_grid_point_type::DRIVE;
            point.xoffset = get_attribute(curr_switch, "xoffset", loc_data).value();
            point.yoffset = get_attribute(curr_switch, "yoffset", loc_data).value();

            const char* switch_name = get_attribute(curr_switch, "switch_name", loc_data).value();
            int switch_idx = find_switch_by_name(switches, switch_name);
            if (switch_idx < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_switch),
                               vtr::string_fmt("'%s' is not a valid switch name.\n", switch_name).c_str());
            }
            point.arch_switch_idx = switch_idx;

        } else if (switch_type == "tap") {
            expect_only_attributes(curr_switch, expected_tap_attributes, loc_data);

            point.type = e_clock_switch_grid_point_type::TAP;
            point.xoffset = get_attribute(curr_switch, "xoffset", loc_data).value();
            point.yoffset = get_attribute(curr_switch, "yoffset", loc_data).value();
            point.xincr = get_attribute(curr_switch, "xincr", loc_data, ReqOpt::OPTIONAL).as_string("0");
            point.yincr = get_attribute(curr_switch, "yincr", loc_data, ReqOpt::OPTIONAL).as_string("0");

        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_switch),
                           vtr::string_fmt("Found unsupported switch type for '%s' clock network.\n"
                                           "Currently there is only support for drive and tap switch types.\n",
                                           clock_network.name.c_str())
                               .c_str());
        }

        clock_network.switch_grid.switch_points.push_back(point);

        curr_switch = curr_switch.next_sibling(curr_switch.name());
    }
}

// Parses the <switch_pattern> children of a clock_switch_grid whose
// switch_block_type is "custom". Independent of general routing's
// <switchblocklist>/<switch_block type="custom">; a separate XML location,
// struct (t_clock_switch_pattern), and name namespace.
static void process_clock_switch_grid_patterns(pugi::xml_node parent,
                                               t_clock_network_arch& clock_network,
                                               e_directionality directionality,
                                               t_arch* arch,
                                               pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_attributes = {"name", "type", "location",
                                                    "x", "y",
                                                    "startx", "endx", "repeatx", "incrx",
                                                    "starty", "endy", "repeaty", "incry"};

    int num_patterns = count_children(parent, "switch_pattern", loc_data);
    if (num_patterns == 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(parent),
                       vtr::string_fmt("clock_switch_grid '%s' has switch_block_type=\"custom\" but no "
                                       "<switch_pattern> children were found.\n",
                                       clock_network.name.c_str())
                           .c_str());
    }

    pugi::xml_node curr_pattern = get_first_child(parent, "switch_pattern", loc_data);
    for (int i = 0; i < num_patterns; i++) {
        expect_only_attributes(curr_pattern, expected_attributes, loc_data);

        t_clock_switch_pattern pattern;
        pattern.name = get_attribute(curr_pattern, "name", loc_data, ReqOpt::OPTIONAL).as_string("");

        std::string type_str(get_attribute(curr_pattern, "type", loc_data).value());
        pattern.switch_block_type = switch_block_type_from_str(type_str);
        if (pattern.switch_block_type == e_switch_block_type::UNKNOWN) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_pattern),
                           vtr::string_fmt("Unknown switch_pattern type '%s' for clock_switch_grid '%s'. "
                                           "Expected one of: full, subset, wilton, universal, custom.\n",
                                           type_str.c_str(), clock_network.name.c_str())
                               .c_str());
        }

        if (pattern.switch_block_type != e_switch_block_type::CUSTOM) {
            expect_only_children(curr_pattern, {}, loc_data);
        } else {
            expect_only_children(curr_pattern, {"switchfuncs"}, loc_data);

            pugi::xml_node switchfuncs_node = get_single_child(curr_pattern, "switchfuncs", loc_data, ReqOpt::OPTIONAL);
            if (!switchfuncs_node) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_pattern),
                               vtr::string_fmt("switch_pattern '%s' for clock_switch_grid '%s' has "
                                               "type=\"custom\" but no <switchfuncs> child was found.\n",
                                               pattern.name.c_str(), clock_network.name.c_str())
                                   .c_str());
            }

            // Reuse general routing's own <switchblock> permutation-formula
            // machinery verbatim (parse_switchblocks.h): read_sb_switchfuncs
            // parses every <func type="lr" formula="..."/> into a
            // t_permutation_map, and check_switchblock validates it for
            // BI_DIRECTIONAL, rejecting a pattern that specifies both
            // side1->side2 and side2->side1 (the reverse is implicit, derived
            // by mirroring the computed edge at RR-graph build time, not by
            // evaluating a second formula).
            t_switchblock_inf scratch_sb;
            scratch_sb.directionality = directionality;
            read_sb_switchfuncs(switchfuncs_node, scratch_sb, loc_data);
            check_switchblock(scratch_sb, arch);
            pattern.permutation_map = std::move(scratch_sb.permutation_map);
        }

        std::string location_str = get_attribute(curr_pattern, "location", loc_data, ReqOpt::OPTIONAL).as_string("everywhere");
        if (location_str == "everywhere") {
            pattern.location = e_sb_location::E_EVERYWHERE;
        } else if (location_str == "xy_specified") {
            pattern.location = e_sb_location::E_XY_SPECIFIED;

            pattern.x = get_attribute(curr_pattern, "x", loc_data, ReqOpt::OPTIONAL).as_string("");
            pattern.y = get_attribute(curr_pattern, "y", loc_data, ReqOpt::OPTIONAL).as_string("");

            pattern.startx = get_attribute(curr_pattern, "startx", loc_data, ReqOpt::OPTIONAL).as_string("0");
            pattern.endx = get_attribute(curr_pattern, "endx", loc_data, ReqOpt::OPTIONAL).as_string("W-1");
            pattern.repeatx = get_attribute(curr_pattern, "repeatx", loc_data, ReqOpt::OPTIONAL).as_string("0");
            pattern.incrx = get_attribute(curr_pattern, "incrx", loc_data, ReqOpt::OPTIONAL).as_string("1");

            pattern.starty = get_attribute(curr_pattern, "starty", loc_data, ReqOpt::OPTIONAL).as_string("0");
            pattern.endy = get_attribute(curr_pattern, "endy", loc_data, ReqOpt::OPTIONAL).as_string("H-1");
            pattern.repeaty = get_attribute(curr_pattern, "repeaty", loc_data, ReqOpt::OPTIONAL).as_string("0");
            pattern.incry = get_attribute(curr_pattern, "incry", loc_data, ReqOpt::OPTIONAL).as_string("1");
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_pattern),
                           vtr::string_fmt("Unknown switch_pattern location '%s' for clock_switch_grid '%s'. "
                                           "Expected one of: everywhere, xy_specified.\n",
                                           location_str.c_str(), clock_network.name.c_str())
                               .c_str());
        }

        clock_network.switch_grid.switch_patterns.push_back(pattern);

        curr_pattern = curr_pattern.next_sibling(curr_pattern.name());
    }
}

/// @brief Parses the <clock_routing>'s <tap> children into clock_connections.
static void process_clock_routing(pugi::xml_node parent,
                                  std::vector<t_clock_connection_arch>& clock_connections,
                                  const std::vector<t_arch_switch_inf>& switches,
                                  const pugiutil::loc_data& loc_data) {
    std::vector<std::string> expected_attributes = {"from", "to", "switch", "fc_val", "locationx", "locationy"};

    pugi::xml_node clock_routing_parent = get_single_child(parent, "clock_routing", loc_data);
    int num_routing_connections = count_children(clock_routing_parent, "tap", loc_data);

    pugi::xml_node curr_connection = get_first_child(clock_routing_parent, "tap", loc_data);
    for (int i = 0; i < num_routing_connections; i++) {
        expect_only_attributes(curr_connection, expected_attributes, loc_data);

        t_clock_connection_arch clock_connection;

        const char* from = get_attribute(curr_connection, "from", loc_data).value();
        const char* to = get_attribute(curr_connection, "to", loc_data).value();
        const char* switch_name = get_attribute(curr_connection, "switch", loc_data).value();
        const char* locationx = get_attribute(curr_connection, "locationx", loc_data, ReqOpt::OPTIONAL).value();
        const char* locationy = get_attribute(curr_connection, "locationy", loc_data, ReqOpt::OPTIONAL).value();
        float fc = get_attribute(curr_connection, "fc_val", loc_data).as_float(0.);

        int switch_idx = find_switch_by_name(switches, switch_name);
        if (switch_idx < 0) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(curr_connection),
                           vtr::string_fmt("'%s' is not a valid switch name.\n", switch_name).c_str());
        }

        clock_connection.from = from;
        clock_connection.to = to;
        clock_connection.arch_switch_idx = switch_idx;
        clock_connection.locationx = locationx;
        clock_connection.locationy = locationy;
        clock_connection.fc = fc;

        clock_connections.push_back(clock_connection);

        curr_connection = curr_connection.next_sibling(curr_connection.name());
    }
}

static void process_power(pugi::xml_node parent,
                          t_power_arch* power_arch,
                          const pugiutil::loc_data& loc_data) {
    // Get the local interconnect capacitances
    power_arch->local_interc_factor = 0.5;
    pugi::xml_node cur = get_single_child(parent, "local_interconnect", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        power_arch->C_wire_local = get_attribute(cur, "C_wire", loc_data, ReqOpt::OPTIONAL).as_float(0.);
        power_arch->local_interc_factor = get_attribute(cur, "factor", loc_data, ReqOpt::OPTIONAL).as_float(0.5);
    }

    /* Get logical effort factor */
    power_arch->logical_effort_factor = 4.0;
    cur = get_single_child(parent, "buffers", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        power_arch->logical_effort_factor = get_attribute(cur,
                                                          "logical_effort_factor", loc_data)
                                                .as_float(0);
        ;
    }

    /* Get SRAM Size */
    power_arch->transistors_per_SRAM_bit = 6.0;
    cur = get_single_child(parent, "sram", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        power_arch->transistors_per_SRAM_bit = get_attribute(cur,
                                                             "transistors_per_bit", loc_data)
                                                   .as_float(0);
    }

    /* Get Mux transistor size */
    power_arch->mux_transistor_size = 1.0;
    cur = get_single_child(parent, "mux_transistor_size", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        power_arch->mux_transistor_size = get_attribute(cur,
                                                        "mux_transistor_size", loc_data)
                                              .as_float(0);
    }

    /* Get FF size */
    power_arch->FF_size = 1.0;
    cur = get_single_child(parent, "FF_size", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        power_arch->FF_size = get_attribute(cur, "FF_size", loc_data).as_float(0);
    }

    /* Get LUT transistor size */
    power_arch->LUT_transistor_size = 1.0;
    cur = get_single_child(parent, "LUT_transistor_size", loc_data, ReqOpt::OPTIONAL);
    if (cur) {
        power_arch->LUT_transistor_size = get_attribute(cur,
                                                        "LUT_transistor_size", loc_data)
                                              .as_float(0);
    }
}

/* Get the clock architecture */
static void process_clocks(pugi::xml_node Parent, std::vector<t_clock_network>& clocks, const pugiutil::loc_data& loc_data) {
    int num_global_clocks = count_children(Parent, "clock", loc_data, ReqOpt::OPTIONAL);

    clocks.resize(num_global_clocks, t_clock_network());

    /* Load the clock info. */
    pugi::xml_node node = get_first_child(Parent, "clock", loc_data);
    for (int i = 0; i < num_global_clocks; ++i) {
        const char* tmp = get_attribute(node, "buffer_size", loc_data).value();
        if (strcmp(tmp, "auto") == 0) {
            clocks[i].autosize_buffer = true;
        } else {
            clocks[i].autosize_buffer = false;
            clocks[i].buffer_size = (float)atof(tmp);
        }

        clocks[i].C_wire = get_attribute(node, "C_wire", loc_data).as_float(0);

        /* get the next clock item */
        node = node.next_sibling(node.name());
    }
}

std::string inst_port_to_port_name(std::string inst_port) {
    auto pos = inst_port.find('.');
    if (pos != std::string::npos) {
        return inst_port.substr(pos + 1);
    }
    return inst_port;
}

static bool attribute_to_bool(const pugi::xml_node node,
                              const pugi::xml_attribute attr,
                              const pugiutil::loc_data& loc_data) {
    if (attr.value() == std::string("1")) {
        return true;
    } else if (attr.value() == std::string("0")) {
        return false;
    } else {
        bad_attribute_value(attr, node, loc_data, {"0", "1"});
    }

    return false;
}

static e_side string_to_side(const std::string& side_str) {
    e_side side = NUM_2D_SIDES;
    if (side_str.empty()) {
        side = NUM_2D_SIDES;
    } else if (side_str == "left") {
        side = LEFT;
    } else if (side_str == "right") {
        side = RIGHT;
    } else if (side_str == "top") {
        side = TOP;
    } else if (side_str == "bottom") {
        side = BOTTOM;
    } else {
        archfpga_throw(__FILE__, __LINE__,
                       vtr::string_fmt("Invalid side specification").c_str());
    }
    return side;
}

template<typename T>
static T* get_type_by_name(std::string_view type_name, std::vector<T>& types) {
    for (auto& type : types) {
        if (type.name == type_name) {
            return &type;
        }
    }

    archfpga_throw(__FILE__, __LINE__,
                   vtr::string_fmt("Could not find type: %s\n", type_name).c_str());
    return nullptr;
}

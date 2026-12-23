#include "read_xml_arch_file_sg.h"
#include <algorithm>
#include <limits>
#include <string_view>
#include "arch_util.h"
#include "read_xml_util.h"
#include "parse_switchblocks.h"
#include "pugixml_util.hpp"
#include "arch_error.h"
#include "arch_types.h"
#include "switchblock_types.h"
#include "vtr_error.h"
#include "vtr_expr_eval.h"
#include "vtr_util.h"

/**
 * @brief Parses all <sg_link> tags under a <sg_link_list> tag. Their names must be unique.
 * 
 * @param sg_link_list_tag XML node pointing to the <sg_link_list> tag.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 * @return std::vector<t_sg_link> the information for the sg_links in the sg_link_list.
 */
static std::vector<t_sg_link> parse_sg_link_tags(pugi::xml_node sg_link_list_tag,
                                                 const std::vector<t_arch_switch_inf>& switches,
                                                 const pugiutil::loc_data& loc_data) {
    std::vector<t_sg_link> sg_link_list;
    pugiutil::expect_only_children(sg_link_list_tag, {"sg_link"}, loc_data);
    for (pugi::xml_node node : sg_link_list_tag.children()) {
        const std::vector<std::string> expected_attributes = {"name", "x_offset", "y_offset", "z_offset", "mux", "seg_type"};
        pugiutil::expect_only_attributes(node, expected_attributes, loc_data);

        t_sg_link sg_link;
        sg_link.name = pugiutil::get_attribute(node, "name", loc_data).as_string();

        // <sg_location> tags refer to the links by name
        bool is_duplicate = std::ranges::any_of(sg_link_list, [&sg_link](const t_sg_link& other) noexcept {
            return other.name == sg_link.name;
        });
        if (is_duplicate) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           "Duplicate <sg_link> name '%s': each <sg_link> of a <sg_pattern> must have a unique name.",
                           sg_link.name.c_str());
        }

        std::string_view mux_name = pugiutil::get_attribute(node, "mux", loc_data, pugiutil::OPTIONAL).as_string();
        if (!mux_name.empty()) {
            int mux_index = find_switch_by_name(switches, mux_name);
            if (mux_index < 0) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                               vtr::string_fmt("'%s' is not a valid mux name.\n", mux_name.data()).c_str());
            } else {
                sg_link.mux_index = mux_index;
            }
        }

        sg_link.seg_type = pugiutil::get_attribute(node, "seg_type", loc_data, pugiutil::OPTIONAL).as_string();

        // Since the offset attributes are optional and might not exist, the as_int method will return a value of zero if the attribute is empty
        sg_link.x_offset = pugiutil::get_attribute(node, "x_offset", loc_data, pugiutil::OPTIONAL).as_int(0);
        sg_link.y_offset = pugiutil::get_attribute(node, "y_offset", loc_data, pugiutil::OPTIONAL).as_int(0);
        sg_link.z_offset = pugiutil::get_attribute(node, "z_offset", loc_data, pugiutil::OPTIONAL).as_int(0);

        if (sg_link.is_local()) {
            // A local link creates a mux inside a tile instead of a wire: it needs the mux switch and has no segment.
            if (!sg_link.mux_index.has_value()) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node), "A <sg_link> with all offsets equal to zero must set the 'mux' attribute.");
            }
            if (!sg_link.seg_type.empty()) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node), "A <sg_link> with all offsets equal to zero must not set the 'seg_type' attribute.");
            }
        } else {
            if (!vtr::exactly_k_conditions(1, sg_link.x_offset != 0, sg_link.y_offset != 0, sg_link.z_offset != 0)) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node), "One and only one of the offset fields in the <sg_link> should be non-zero.");
            }
            if (sg_link.seg_type.empty()) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(node), "A <sg_link> with a non-zero offset must set the 'seg_type' attribute.");
            }
        }

        sg_link_list.push_back(sg_link);
    }

    return sg_link_list;
}

/// Attributes of the <sg_location> tag that only local patterns may use.
static const std::vector<std::string> LOCAL_SG_LOCATION_ATTRIBUTES = {"tile", "distribution", "width_offset", "height_offset"};

/**
 * @brief Returns the index (t_physical_tile_type::index) of the physical tile type with the given name.
 *        Throws an architecture error if there is no such tile type.
 *
 * @param physical_tile_types All physical tile types of the architecture.
 * @param tile_name Name of the tile type to look for.
 * @param node XML node that names the tile type. Used for printing error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static int find_sg_tile_type_index(const std::vector<t_physical_tile_type>& physical_tile_types,
                                   std::string_view tile_name,
                                   pugi::xml_node node,
                                   const pugiutil::loc_data& loc_data) {
    for (const t_physical_tile_type& tile_type : physical_tile_types) {
        if (tile_type.name == tile_name) {
            return tile_type.index;
        }
    }

    archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                   vtr::string_fmt("'%.*s' is not a valid tile name.\n", static_cast<int>(tile_name.length()), tile_name.data()).c_str());
}

/**
 * @brief Parses the optional 'width_offset' or 'height_offset' attribute of an <sg_location> tag of a local pattern.
 *
 * @param node XML node pointing to the <sg_location> tag.
 * @param attribute_name Either "width_offset" or "height_offset".
 * @param tile_size Width (for "width_offset") or height (for "height_offset") of the tile type of the <sg_location>.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 * @return The offset, or std::nullopt if the attribute is not set.
 */
static std::optional<int> parse_local_sg_location_offset(pugi::xml_node node,
                                                         const char* attribute_name,
                                                         int tile_size,
                                                         const pugiutil::loc_data& loc_data) {
    pugi::xml_attribute attribute = pugiutil::get_attribute(node, attribute_name, loc_data, pugiutil::OPTIONAL);
    if (!attribute) {
        return std::nullopt;
    }

    int offset = attribute.as_int(ARCH_FPGA_UNDEFINED_VAL);
    if (offset < 0 || offset >= tile_size) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("'%s' must be between 0 and %d for this tile.\n", attribute_name, tile_size - 1).c_str());
    }

    return offset;
}

/**
 * @brief Parses the attributes of an <sg_location> tag that only local patterns may use:
 *        'tile' (required), 'distribution', 'width_offset' and 'height_offset'.
 *
 * @param node XML node pointing to the <sg_location> tag.
 * @param physical_tile_types All physical tile types of the architecture.
 * @param sg_location The parsed location; its local-only members are set by this function.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void parse_local_sg_location_attributes(pugi::xml_node node,
                                               const std::vector<t_physical_tile_type>& physical_tile_types,
                                               t_sg_location& sg_location,
                                               const pugiutil::loc_data& loc_data) {
    std::string tile_name = pugiutil::get_attribute(node, "tile", loc_data).as_string();
    sg_location.tile_type_index = find_sg_tile_type_index(physical_tile_types, tile_name, node, loc_data);
    const t_physical_tile_type& tile_type = physical_tile_types[sg_location.tile_type_index];

    std::string distribution = pugiutil::get_attribute(node, "distribution", loc_data, pugiutil::OPTIONAL).as_string("rotate");
    if (distribution == "rotate") {
        sg_location.distribution = e_sg_distribution::ROTATE;
    } else if (distribution == "shuffle") {
        sg_location.distribution = e_sg_distribution::SHUFFLE;
    } else if (distribution == "replicate") {
        sg_location.distribution = e_sg_distribution::REPLICATE;
    } else {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Unrecognized distribution '%s': expected 'rotate', 'shuffle' or 'replicate'.\n", distribution.c_str()).c_str());
    }

    sg_location.width_offset = parse_local_sg_location_offset(node, "width_offset", tile_type.width, loc_data);
    sg_location.height_offset = parse_local_sg_location_offset(node, "height_offset", tile_type.height, loc_data);
}

/**
 * @brief Checks a formula of a local pattern: the num of an <sg_location>, or the num_conns of a connection specification.
 *
 * Local patterns evaluate these formulas with the variable W (the maximum channel width) only: the 'from' and 'to'
 * variables of the num_conns of non-local patterns are not defined for them. The formula is evaluated once with a
 * sample W, so that an unknown variable or a malformed formula is reported at its line here, rather than when the
 * RR graph is built. Its value is not checked, since it depends on the actual W.
 *
 * @param formula The formula.
 * @param attribute_name The name of the attribute holding the formula. Used for error messages.
 * @param tag XML node pointing to the tag holding the formula. Used for error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void check_local_sg_formula(const std::string& formula,
                                   const char* attribute_name,
                                   pugi::xml_node tag,
                                   const pugiutil::loc_data& loc_data) {
    vtr::FormulaParser formula_parser;
    vtr::t_formula_data formula_data;
    // Only the variables and the syntax of the formula are checked, so any channel width works
    formula_data.set_var_value("W", 100);

    try {
        formula_parser.parse_formula(formula, formula_data);
    } catch (const vtr::VtrError& error) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(tag),
                       "Invalid %s '%s' of <%s> in a local scatter-gather pattern: %s"
                       "In a local pattern, %s is an integer or a formula in W "
                       "('from' and 'to' are only defined for the num_conns of non-local patterns).",
                       attribute_name, formula.c_str(), tag.name(), error.what(), attribute_name);
    }
}

/**
 * @brief Parses all <sg_location> tags under a <sg_pattern> tag.
 * 
 * @param sg_pattern_tag XML node pointing to the <sg_pattern> tag.
 * @param sg_links The parsed <sg_link> tags of the pattern. Each 'sg_link_name' must name one of them.
 * @param is_local True if the pattern is local (all of its links have zero offsets). Only local patterns may
 *        use the attributes in LOCAL_SG_LOCATION_ATTRIBUTES.
 * @param physical_tile_types All physical tile types of the architecture. Used to resolve the 'tile' attribute.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 * @return std::vector<t_sg_location> contains information of scatter gather locations.
 */
static std::vector<t_sg_location> parse_sg_location_tags(pugi::xml_node sg_pattern_tag,
                                                         const std::vector<t_sg_link>& sg_links,
                                                         bool is_local,
                                                         const std::vector<t_physical_tile_type>& physical_tile_types,
                                                         const pugiutil::loc_data& loc_data) {
    std::vector<t_sg_location> sg_location_list;
    for (pugi::xml_node node : sg_pattern_tag.children()) {
        if (strcmp(node.name(), "sg_location") != 0) continue;

        if (!is_local) {
            for (const std::string& attribute_name : LOCAL_SG_LOCATION_ATTRIBUTES) {
                if (node.attribute(attribute_name.c_str())) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                                   vtr::string_fmt("The '%s' attribute of <sg_location> is only allowed when all offsets of the pattern's <sg_link> tags are zero.\n",
                                                   attribute_name.c_str())
                                       .c_str());
                }
            }
        }

        t_sg_location sg_location;

        sg_location.num = pugiutil::get_attribute(node, "num", loc_data).as_string();
        sg_location.sg_link_name = pugiutil::get_attribute(node, "sg_link_name", loc_data).as_string();

        bool has_sg_link = std::ranges::any_of(sg_links, [&sg_location](const t_sg_link& sg_link) noexcept {
            return sg_link.name == sg_location.sg_link_name;
        });
        if (!has_sg_link) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           "The sg_link_name '%s' of <sg_location> is not the name of an <sg_link> of its <sg_pattern>.",
                           sg_location.sg_link_name.c_str());
        }

        if (is_local) {
            check_local_sg_formula(sg_location.num, "num", node, loc_data);
        }

        auto sg_location_type_iter = SB_LOCATION_STRING_MAP.find(pugiutil::get_attribute(node, "type", loc_data).as_string());
        if (sg_location_type_iter == SB_LOCATION_STRING_MAP.end()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                           vtr::string_fmt("unrecognized switchblock location: %s\n", pugiutil::get_attribute(node, "type", loc_data).as_string()).c_str());
        } else {
            sg_location.type = sg_location_type_iter->second;
        }

        // Checked for every type, so that a misspelled attribute, or a coordinate attribute without
        // type="XY_SPECIFIED", is reported rather than ignored
        std::vector<std::string> expected_attributes = {"num", "sg_link_name", "type"};
        if (sg_location.type == e_sb_location::E_XY_SPECIFIED) {
            expected_attributes.insert(expected_attributes.end(), {"x", "y",
                                                                   "startx", "endx", "repeatx", "incrx",
                                                                   "starty", "endy", "repeaty", "incry"});
        }
        if (is_local) {
            expected_attributes.insert(expected_attributes.end(), LOCAL_SG_LOCATION_ATTRIBUTES.begin(), LOCAL_SG_LOCATION_ATTRIBUTES.end());
        }
        pugiutil::expect_only_attributes(node, expected_attributes, loc_data);

        if (sg_location.type == e_sb_location::E_XY_SPECIFIED) {
            sg_location.region.x = pugiutil::get_attribute(node, "x", loc_data, pugiutil::OPTIONAL).as_int(ARCH_FPGA_UNDEFINED_VAL);
            sg_location.region.y = pugiutil::get_attribute(node, "y", loc_data, pugiutil::OPTIONAL).as_int(ARCH_FPGA_UNDEFINED_VAL);

            sg_location.region.reg_x.start = pugiutil::get_attribute(node, "startx", loc_data, pugiutil::OPTIONAL).as_int(0);
            // No explicit endx: use INT_MAX so the region extends to the device edge.
            sg_location.region.reg_x.end = pugiutil::get_attribute(node, "endx", loc_data, pugiutil::OPTIONAL).as_int(std::numeric_limits<int>::max());

            sg_location.region.reg_y.start = pugiutil::get_attribute(node, "starty", loc_data, pugiutil::OPTIONAL).as_int(0);
            // Same as endx: default means extend to the device edge.
            sg_location.region.reg_y.end = pugiutil::get_attribute(node, "endy", loc_data, pugiutil::OPTIONAL).as_int(std::numeric_limits<int>::max());

            sg_location.region.reg_x.repeat = pugiutil::get_attribute(node, "repeatx", loc_data, pugiutil::OPTIONAL).as_int(std::numeric_limits<int>::max());
            sg_location.region.reg_y.repeat = pugiutil::get_attribute(node, "repeaty", loc_data, pugiutil::OPTIONAL).as_int(std::numeric_limits<int>::max());

            sg_location.region.reg_x.incr = pugiutil::get_attribute(node, "incrx", loc_data, pugiutil::OPTIONAL).as_int(1);
            sg_location.region.reg_y.incr = pugiutil::get_attribute(node, "incry", loc_data, pugiutil::OPTIONAL).as_int(1);
        }

        if (is_local) {
            parse_local_sg_location_attributes(node, physical_tile_types, sg_location, loc_data);
        }

        sg_location_list.push_back(sg_location);
    }
    return sg_location_list;
}

/**
 * @brief Checks the switchpoints of a <wireconn> tag inside a <gather> or <scatter> tag: a gather
 *        wireconn only sets 'from' switchpoints and a scatter wireconn only sets 'to' switchpoints.
 *
 * @param wireconn The parsed <wireconn> tag.
 * @param is_gather True if the <wireconn> tag is inside a <gather> tag, false if inside a <scatter> tag.
 * @param error_node XML node used for the line number of error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void check_sg_wireconn(const t_wireconn_inf& wireconn,
                              bool is_gather,
                              pugi::xml_node error_node,
                              const pugiutil::loc_data& loc_data) {
    if (is_gather) {
        if (!wireconn.to_switchpoint_set.empty()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(error_node), "Gather wireconn specification should not set any 'to' switchpoints.");
        }
        if (wireconn.from_switchpoint_set.empty()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(error_node), "Gather wireconn specification does not include any switchpoints.");
        }
    } else {
        if (!wireconn.from_switchpoint_set.empty()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(error_node), "Scatter wireconn specification should not set any 'from' switchpoints");
        }
        if (wireconn.to_switchpoint_set.empty()) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(error_node), "Scatter wireconn specification does not include any switchpoints.");
        }
    }
}

/**
 * @brief Parses the 'switch_override' attribute of a <pinconn> or <sgconn> tag into wireconn.switch_override_indx.
 *
 * @param node XML node pointing to the <pinconn> or <sgconn> tag.
 * @param required True if the attribute must be set.
 * @param switches Contains all the architecture switches.
 * @param wireconn Receives the switch index, or DEFAULT_SWITCH if the attribute is not set.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void parse_sg_conn_switch_override(pugi::xml_node node,
                                          bool required,
                                          const std::vector<t_arch_switch_inf>& switches,
                                          t_wireconn_inf& wireconn,
                                          const pugiutil::loc_data& loc_data) {
    pugi::xml_attribute switch_attribute = pugiutil::get_attribute(node, "switch_override", loc_data, BoolToReqOpt(required));
    if (!switch_attribute) {
        wireconn.switch_override_indx = DEFAULT_SWITCH;
        return;
    }

    std::string_view switch_name = switch_attribute.as_string();
    if (switch_name.empty()) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       "The 'switch_override' attribute must name a switch.");
    }

    wireconn.switch_override_indx = find_switch_by_name(switches, switch_name);
    if (wireconn.switch_override_indx < 0) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("'%.*s' is not a valid switch name.\n", static_cast<int>(switch_name.length()), switch_name.data()).c_str());
    }
}

/**
 * @brief Resolves the tile port named by a <pinconn> tag (tile.port or tile.port[msb:lsb]) to physical pin
 *        indices of the tile. Gathered pins must belong to an output port and scattered pins to an input port.
 *
 *        If the tile has several sub tiles or a sub tile with a capacity larger than one, the pins of the first
 *        sub tile instance that has the port are used (as in t_physical_tile_type::find_pin()).
 *
 * @param inst_port The parsed pin specification.
 * @param is_gather True if the <pinconn> tag is inside a <gather> tag, false if inside a <scatter> tag.
 * @param physical_tile_types All physical tile types of the architecture.
 * @param sg_conn Receives the tile type index and the pin indices.
 * @param node XML node pointing to the <pinconn> tag. Used for printing error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void resolve_sg_pinconn_pins(const InstPort& inst_port,
                                    bool is_gather,
                                    const std::vector<t_physical_tile_type>& physical_tile_types,
                                    t_sg_conn& sg_conn,
                                    pugi::xml_node node,
                                    const pugiutil::loc_data& loc_data) {
    if (inst_port.instance_low_index() != InstPort::UNSPECIFIED) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node), "The tile of a <pinconn> pin specification must not have an index.");
    }

    sg_conn.tile_type_index = find_sg_tile_type_index(physical_tile_types, inst_port.instance_name(), node, loc_data);
    const t_physical_tile_type& tile_type = physical_tile_types[sg_conn.tile_type_index];

    // Find the port in the first sub tile that has it
    const t_physical_tile_port* port = nullptr;
    for (const t_sub_tile& sub_tile : tile_type.sub_tiles) {
        for (const t_physical_tile_port& sub_tile_port : sub_tile.ports) {
            if (inst_port.port_name() == sub_tile_port.name) {
                port = &sub_tile_port;
                break;
            }
        }
        if (port != nullptr) {
            break;
        }
    }

    if (port == nullptr) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Tile '%s' has no port named '%s'.\n", tile_type.name.c_str(), inst_port.port_name().c_str()).c_str());
    }

    const enum PORTS expected_port_type = is_gather ? OUT_PORT : IN_PORT;
    if (port->type != expected_port_type) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Port '%s' of tile '%s' must be an %s port in a <%s>.\n",
                                       port->name, tile_type.name.c_str(),
                                       is_gather ? "output" : "input", is_gather ? "gather" : "scatter")
                           .c_str());
    }

    // No index range means the whole port
    int low_index = 0;
    int high_index = port->num_pins - 1;
    if (inst_port.port_low_index() != InstPort::UNSPECIFIED) {
        low_index = inst_port.port_low_index();
        high_index = inst_port.port_high_index();
    }

    if (low_index < 0 || high_index >= port->num_pins) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(node),
                       vtr::string_fmt("Pin range [%d:%d] is outside port '%s' of tile '%s', which has %d pins.\n",
                                       high_index, low_index, port->name, tile_type.name.c_str(), port->num_pins)
                           .c_str());
    }

    for (int pin_index_in_port = low_index; pin_index_in_port <= high_index; pin_index_in_port++) {
        sg_conn.tile_pins.push_back(tile_type.find_pin(inst_port.port_name(), pin_index_in_port));
    }
}

/**
 * @brief Parses a <pinconn> tag of a local pattern.
 *
 * @param pinconn_tag XML node pointing to the <pinconn> tag.
 * @param is_gather True if the tag is inside a <gather> tag ('from_pin', optional 'switch_override'),
 *        false if inside a <scatter> tag ('to_pin', required 'switch_override').
 * @param switches Contains all the architecture switches.
 * @param physical_tile_types All physical tile types of the architecture.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static t_sg_conn parse_sg_pinconn_tag(pugi::xml_node pinconn_tag,
                                      bool is_gather,
                                      const std::vector<t_arch_switch_inf>& switches,
                                      const std::vector<t_physical_tile_type>& physical_tile_types,
                                      const pugiutil::loc_data& loc_data) {
    const char* pin_attribute_name = is_gather ? "from_pin" : "to_pin";
    pugiutil::expect_only_attributes(pinconn_tag, {"num_conns", pin_attribute_name, "switch_override"}, loc_data);

    t_sg_conn sg_conn;
    sg_conn.kind = e_sg_conn_kind::PIN;
    sg_conn.wireconn.num_conns_formula = pugiutil::get_attribute(pinconn_tag, "num_conns", loc_data).as_string();
    parse_sg_conn_switch_override(pinconn_tag, /*required=*/!is_gather, switches, sg_conn.wireconn, loc_data);

    pugi::xml_attribute pin_attribute = pugiutil::get_attribute(pinconn_tag, pin_attribute_name, loc_data);
    InstPort inst_port = make_inst_port(pin_attribute, pinconn_tag, loc_data);
    resolve_sg_pinconn_pins(inst_port, is_gather, physical_tile_types, sg_conn, pinconn_tag, loc_data);

    return sg_conn;
}

/**
 * @brief Parses a <sgconn> tag of a local pattern. The named pattern is checked once all patterns are parsed.
 *
 * @param sgconn_tag XML node pointing to the <sgconn> tag.
 * @param switches Contains all the architecture switches.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static t_sg_conn parse_sg_sgconn_tag(pugi::xml_node sgconn_tag,
                                     const std::vector<t_arch_switch_inf>& switches,
                                     const pugiutil::loc_data& loc_data) {
    pugiutil::expect_only_attributes(sgconn_tag, {"num_conns", "from_sg", "switch_override"}, loc_data);

    t_sg_conn sg_conn;
    sg_conn.kind = e_sg_conn_kind::SG;
    sg_conn.wireconn.num_conns_formula = pugiutil::get_attribute(sgconn_tag, "num_conns", loc_data).as_string();
    sg_conn.sg_name = pugiutil::get_attribute(sgconn_tag, "from_sg", loc_data).as_string();
    parse_sg_conn_switch_override(sgconn_tag, /*required=*/false, switches, sg_conn.wireconn, loc_data);

    return sg_conn;
}

/**
 * @brief Parses the connection specifications of a <gather> or <scatter> tag.
 *
 * A non-local pattern must have exactly one <wireconn> tag. A local pattern may have any number of <wireconn>
 * and <pinconn> tags, and in a <gather> also <sgconn> tags, but at least one tag in total.
 *
 * @param conn_list_tag XML node pointing to the <gather> or <scatter> tag.
 * @param is_gather True for a <gather> tag, false for a <scatter> tag.
 * @param is_local True if the pattern is local (all of its links have zero offsets).
 * @param switches Contains all the architecture switches.
 * @param physical_tile_types All physical tile types of the architecture.
 * @param sg_tag XML node pointing to the <sg_pattern> tag. Used for the line number of error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 * @return The connection specifications, in file order.
 */
static std::vector<t_sg_conn> parse_sg_conn_tags(pugi::xml_node conn_list_tag,
                                                 bool is_gather,
                                                 bool is_local,
                                                 const std::vector<t_arch_switch_inf>& switches,
                                                 const std::vector<t_physical_tile_type>& physical_tile_types,
                                                 pugi::xml_node sg_tag,
                                                 const pugiutil::loc_data& loc_data) {
    std::vector<t_sg_conn> sg_conns;

    if (!is_local) {
        if (conn_list_tag.child("pinconn") || conn_list_tag.child("sgconn")) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(conn_list_tag),
                           "<pinconn> and <sgconn> are only allowed when all offsets of the pattern's <sg_link> tags are zero.");
        }

        t_sg_conn sg_conn;
        sg_conn.wireconn = parse_wireconn(pugiutil::get_single_child(conn_list_tag, "wireconn", loc_data), loc_data, switches, true);
        check_sg_wireconn(sg_conn.wireconn, is_gather, sg_tag, loc_data);
        sg_conns.push_back(sg_conn);
        return sg_conns;
    }

    if (is_gather) {
        pugiutil::expect_only_children(conn_list_tag, {"wireconn", "pinconn", "sgconn"}, loc_data);
    } else {
        pugiutil::expect_only_children(conn_list_tag, {"wireconn", "pinconn"}, loc_data);
    }

    for (pugi::xml_node conn_tag : conn_list_tag.children()) {
        std::string_view conn_tag_name = conn_tag.name();
        if (conn_tag_name == "wireconn") {
            t_sg_conn sg_conn;
            sg_conn.wireconn = parse_wireconn(conn_tag, loc_data, switches, true);
            check_sg_wireconn(sg_conn.wireconn, is_gather, conn_tag, loc_data);
            sg_conns.push_back(sg_conn);
        } else if (conn_tag_name == "pinconn") {
            sg_conns.push_back(parse_sg_pinconn_tag(conn_tag, is_gather, switches, physical_tile_types, loc_data));
        } else {
            VTR_ASSERT(conn_tag_name == "sgconn");
            sg_conns.push_back(parse_sg_sgconn_tag(conn_tag, switches, loc_data));
        }
        check_local_sg_formula(sg_conns.back().wireconn.num_conns_formula, "num_conns", conn_tag, loc_data);
    }

    if (sg_conns.empty()) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(conn_list_tag),
                       vtr::string_fmt("<%s> must contain at least one connection specification.\n", conn_list_tag.name()).c_str());
    }

    return sg_conns;
}

/**
 * @brief Checks the parts of a local pattern that depend on other tags of the pattern:
 *        it must be unidirectional, the tile of each <pinconn> must be the tile of one of its
 *        <sg_location> tags.
 *
 * @param sg The parsed pattern.
 * @param physical_tile_types All physical tile types of the architecture.
 * @param sg_tag XML node pointing to the <sg_pattern> tag. Used for printing error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void check_local_sg_pattern(const t_scatter_gather_pattern& sg,
                                   const std::vector<t_physical_tile_type>& physical_tile_types,
                                   pugi::xml_node sg_tag,
                                   const pugiutil::loc_data& loc_data) {
    if (sg.type != e_scatter_gather_type::UNIDIR) {
        archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_tag),
                       "A <sg_pattern> whose <sg_link> offsets are all zero must have type 'unidir'.");
    }

    for (const std::vector<t_sg_conn>* sg_conns : {&sg.gather_conns, &sg.scatter_conns}) {
        for (const t_sg_conn& sg_conn : *sg_conns) {
            if (sg_conn.kind != e_sg_conn_kind::PIN) {
                continue;
            }

            bool tile_has_location = std::ranges::any_of(sg.sg_locations, [&sg_conn](const t_sg_location& sg_location) noexcept {
                return sg_location.tile_type_index == sg_conn.tile_type_index;
            });
            if (!tile_has_location) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_tag),
                               vtr::string_fmt("Pattern '%s' has a <pinconn> on tile '%s', but none of its <sg_location> tags uses that tile.\n",
                                               sg.name.c_str(), physical_tile_types[sg_conn.tile_type_index].name.c_str())
                                   .c_str());
            }
        }
    }
}

/**
 * @brief Checks the <sgconn> tags of all patterns once every pattern is parsed: each must name a local pattern,
 *        and a pattern that names itself must not use the 'replicate' distribution (every instance would get
 *        the same inputs, which is never useful).
 *
 * @param sg_patterns All parsed patterns.
 * @param sg_list_tag XML node pointing to the <scatter_gather_list> tag. Used for printing error messages.
 * @param loc_data Points to the location in the architecture file where the parser is reading. Used for printing error messages.
 */
static void check_sgconn_names(const std::vector<t_scatter_gather_pattern>& sg_patterns,
                               pugi::xml_node sg_list_tag,
                               const pugiutil::loc_data& loc_data) {
    for (const t_scatter_gather_pattern& sg : sg_patterns) {
        for (const t_sg_conn& sg_conn : sg.gather_conns) {
            if (sg_conn.kind != e_sg_conn_kind::SG) {
                continue;
            }

            auto source_it = std::ranges::find_if(sg_patterns, [&sg_conn](const t_scatter_gather_pattern& other) noexcept {
                return other.name == sg_conn.sg_name;
            });
            if (source_it == sg_patterns.end() || !source_it->is_local()) {
                archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_list_tag),
                               vtr::string_fmt("<sgconn> of pattern '%s' names '%s', which is not a pattern whose <sg_link> offsets are all zero.\n",
                                               sg.name.c_str(), sg_conn.sg_name.c_str())
                                   .c_str());
            }

            if (sg_conn.sg_name != sg.name) {
                continue;
            }
            for (const t_sg_location& sg_location : sg.sg_locations) {
                if (sg_location.distribution == e_sg_distribution::REPLICATE) {
                    archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_list_tag),
                                   vtr::string_fmt("Pattern '%s' gathers from itself, so its <sg_location> tags cannot use distribution 'replicate'.\n",
                                                   sg.name.c_str())
                                       .c_str());
                }
            }
        }
    }
}

void process_sg_tag(pugi::xml_node sg_list_tag,
                    t_arch* arch,
                    const pugiutil::loc_data& loc_data,
                    const std::vector<t_arch_switch_inf>& switches,
                    const std::vector<t_physical_tile_type>& physical_tile_types) {
    std::vector<t_scatter_gather_pattern> sg_patterns;
    pugiutil::expect_only_children(sg_list_tag, {"sg_pattern"}, loc_data);

    for (pugi::xml_node sg_tag : sg_list_tag.children()) {
        t_scatter_gather_pattern sg;

        sg.name = pugiutil::get_attribute(sg_tag, "name", loc_data).as_string();

        // Patterns are referred to by name (<sgconn>, <interdie_wire>), and local patterns seed their random
        // choices with their name
        bool is_duplicate = std::ranges::any_of(sg_patterns, [&sg](const t_scatter_gather_pattern& other) noexcept {
            return other.name == sg.name;
        });
        if (is_duplicate) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_tag),
                           "Duplicate scatter-gather pattern name '%s': each <sg_pattern> must have a unique name.",
                           sg.name.c_str());
        }

        std::string sg_tag_type = pugiutil::get_attribute(sg_tag, "type", loc_data).as_string();
        if (sg_tag_type == "unidir") {
            sg.type = e_scatter_gather_type::UNIDIR;
        } else if (sg_tag_type == "bidir") {
            sg.type = e_scatter_gather_type::BIDIR;
        } else {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_tag), "Unrecognized type for the <sg_pattern> tag.");
        }

        // The links are parsed first because whether the pattern is local decides how the other tags are parsed
        pugi::xml_node sg_link_list_tag = pugiutil::get_single_child(sg_tag, "sg_link_list", loc_data);
        sg.sg_links = parse_sg_link_tags(sg_link_list_tag, switches, loc_data);

        const bool is_local = sg.is_local();
        bool has_local_link = std::ranges::any_of(sg.sg_links, [](const t_sg_link& link) noexcept { return link.is_local(); });
        if (has_local_link && !is_local) {
            archfpga_throw(loc_data.filename_c_str(), loc_data.line(sg_tag),
                           "A <sg_pattern> cannot mix <sg_link> tags whose offsets are all zero with <sg_link> tags that have a non-zero offset.");
        }

        pugi::xml_node gather_node = pugiutil::get_single_child(sg_tag, "gather", loc_data);
        sg.gather_conns = parse_sg_conn_tags(gather_node, /*is_gather=*/true, is_local, switches, physical_tile_types, sg_tag, loc_data);

        pugi::xml_node scatter_node = pugiutil::get_single_child(sg_tag, "scatter", loc_data);
        sg.scatter_conns = parse_sg_conn_tags(scatter_node, /*is_gather=*/false, is_local, switches, physical_tile_types, sg_tag, loc_data);

        sg.sg_locations = parse_sg_location_tags(sg_tag, sg.sg_links, is_local, physical_tile_types, loc_data);

        if (is_local) {
            check_local_sg_pattern(sg, physical_tile_types, sg_tag, loc_data);
        }

        sg_patterns.push_back(sg);
    }

    check_sgconn_names(sg_patterns, sg_list_tag, loc_data);

    arch->scatter_gather_patterns = sg_patterns;
}

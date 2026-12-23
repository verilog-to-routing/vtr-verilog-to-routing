#include "read_xml_arch_file_direct_cut.h"

#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "arch_error.h"
#include "pugixml_util.hpp"
#include "vtr_assert.h"

t_direct_cut_inf parse_direct_cut_tag(pugi::xml_node direct_cut_tag, const pugiutil::loc_data& loc_data) {
    t_direct_cut_inf direct_cut;
    direct_cut.line = loc_data.line(direct_cut_tag);

    pugiutil::expect_only_attributes(direct_cut_tag,
                                     {"directs", "x", "y", "repeat", "along_start", "along_end", "along_repeat"},
                                     loc_data);
    // A direct cut is fully described by its attributes
    pugiutil::expect_only_children(direct_cut_tag, {}, loc_data);

    // The space-separated list of <direct> names whose links are removed
    const std::string directs_str = pugiutil::get_attribute(direct_cut_tag, "directs", loc_data).value();
    std::istringstream directs_stream(directs_str);
    std::string direct_name;
    while (directs_stream >> direct_name) {
        direct_cut.direct_names.push_back(direct_name);
    }
    if (direct_cut.direct_names.empty()) {
        archfpga_throw(loc_data.filename_c_str(), direct_cut.line,
                       "The `directs` attribute of a <direct_cut> must list at least one <direct> name.");
    }

    // Exactly one of x (vertical cut line) or y (horizontal cut line) gives the position of the cut
    pugi::xml_attribute x_attr = pugiutil::get_attribute(direct_cut_tag, "x", loc_data, pugiutil::ReqOpt::OPTIONAL);
    pugi::xml_attribute y_attr = pugiutil::get_attribute(direct_cut_tag, "y", loc_data, pugiutil::ReqOpt::OPTIONAL);
    const bool has_x = !x_attr.empty();
    const bool has_y = !y_attr.empty();
    if (has_x == has_y) {
        archfpga_throw(loc_data.filename_c_str(), direct_cut.line,
                       "A <direct_cut> must give the position of the cut line with exactly one of the `x` or `y` attributes.");
    }
    direct_cut.dim = has_x ? e_interposer_cut_type::VERT : e_interposer_cut_type::HORZ;
    direct_cut.loc = has_x ? x_attr.value() : y_attr.value();

    // Optional repetition of the cut line; empty means a single line
    direct_cut.repeat = pugiutil::get_attribute(direct_cut_tag, "repeat", loc_data, pugiutil::ReqOpt::OPTIONAL).as_string("");

    // Range along the cut line where the cut applies. By default the cut spans the whole
    // line: the y range of the device for an x cut, the x range for a y cut.
    const bool is_vert_cut = (direct_cut.dim == e_interposer_cut_type::VERT);
    direct_cut.along_start = pugiutil::get_attribute(direct_cut_tag, "along_start", loc_data, pugiutil::ReqOpt::OPTIONAL).as_string("0");
    direct_cut.along_end = pugiutil::get_attribute(direct_cut_tag, "along_end", loc_data, pugiutil::ReqOpt::OPTIONAL).as_string(is_vert_cut ? "H-1" : "W-1");
    direct_cut.along_repeat = pugiutil::get_attribute(direct_cut_tag, "along_repeat", loc_data, pugiutil::ReqOpt::OPTIONAL).as_string("");

    return direct_cut;
}

void resolve_direct_cut_names(std::vector<t_grid_def>& grid_layouts,
                              const std::vector<t_direct_inf>& directs,
                              const char* arch_file_name) {
    // Direct names are unique (checked when the <directlist> is read)
    std::unordered_map<std::string, int> direct_idx_by_name;
    for (size_t idirect = 0; idirect < directs.size(); idirect++) {
        direct_idx_by_name.emplace(directs[idirect].name, static_cast<int>(idirect));
    }

    for (t_grid_def& grid_def : grid_layouts) {
        for (t_layer_def& layer_def : grid_def.layers) {
            for (t_direct_cut_inf& direct_cut : layer_def.direct_cuts) {
                direct_cut.direct_indices.clear();
                for (const std::string& direct_name : direct_cut.direct_names) {
                    auto it = direct_idx_by_name.find(direct_name);
                    if (it == direct_idx_by_name.end()) {
                        archfpga_throw(arch_file_name, direct_cut.line,
                                       "<direct_cut> in layout '%s' refers to direct '%s', which is not defined in the <directlist>.",
                                       grid_def.name.c_str(), direct_name.c_str());
                    }
                    direct_cut.direct_indices.push_back(it->second);
                }
                VTR_ASSERT(direct_cut.direct_indices.size() == direct_cut.direct_names.size());
            }
        }
    }
}

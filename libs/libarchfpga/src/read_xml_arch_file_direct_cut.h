#pragma once

/**
 * @file read_xml_arch_file_direct_cut.h
 * @brief Parsing and checking of the <direct_cut> layout tag, which removes the links of
 *        selected <direct> connections across grid lines (e.g. carry chains that stop at
 *        clock-sector boundaries).
 */

#include <vector>

#include "physical_types.h"
#include "read_xml_util.h"

/**
 * @brief Parses a <direct_cut> tag.
 *
 * Checks that only known attributes are used, that exactly one of `x`/`y` is given,
 * that the `directs` list is not empty and that the tag has no children. Position
 * formulas are only stored; they are evaluated when the device grid is built.
 *
 * @param direct_cut_tag xml_node pointing to the <direct_cut> tag.
 * @param loc_data Location in the architecture file, used for error messages.
 * @return The parsed <direct_cut> information. direct_indices is left empty: it is
 *         filled by resolve_direct_cut_names() once the <directlist> is read.
 */
t_direct_cut_inf parse_direct_cut_tag(pugi::xml_node direct_cut_tag, const pugiutil::loc_data& loc_data);

/**
 * @brief Resolves the direct names of every <direct_cut> in every layout to indices into directs.
 *
 * Must be called after both the <layout> and the <directlist> are read. Reports an
 * architecture error if a name does not match any <direct>, since a silently ignored
 * typo would leave the chain uncut.
 *
 * @param grid_layouts All the layouts of the architecture; their direct cuts are updated in place.
 * @param directs The <direct> entries of the architecture.
 * @param arch_file_name Name of the architecture file, used for error messages.
 */
void resolve_direct_cut_names(std::vector<t_grid_def>& grid_layouts,
                              const std::vector<t_direct_inf>& directs,
                              const char* arch_file_name);

#include "catch2/catch_test_macros.hpp"

#include "atom_netlist.h"
#include "globals.h"
#include "prepack.h"
#include "vpr_api.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {

// Unit tests run from vpr/test, so fixture paths are relative to that directory.
constexpr const char kArchFile[] = "../../vtr_flow/arch/reg_test_archs/k6_N10_40nm_combine_pack_patterns.xml";
constexpr const char kCircuitFile[] = "../../vtr_flow/benchmarks/microbenchmarks/combine_pack_patterns.blif";

/**
 * @brief Checks the pack pattern and atom count of the molecule containing a
 *        net's driver.
 *
 * @param prepacker Prepacker whose molecules are checked.
 * @param atom_nlist Netlist containing the named net.
 * @param net_name Net driven by an atom in the expected molecule.
 * @param expected_pack_pattern_name Pattern that should have formed the molecule.
 * @param expected_num_atoms Number of atoms expected in the molecule.
 */
void check_molecule_of_driver(const Prepacker& prepacker,
                              const AtomNetlist& atom_nlist,
                              const std::string& net_name,
                              const std::string& expected_pack_pattern_name,
                              size_t expected_num_atoms) {
    AtomNetId net_id = atom_nlist.find_net(net_name);
    REQUIRE(net_id.is_valid());

    PackMoleculeId molecule_id = prepacker.get_atom_molecule(atom_nlist.net_driver_block(net_id));
    const t_pack_molecule& molecule = prepacker.get_molecule(molecule_id);
    REQUIRE(molecule.pack_pattern != nullptr);
    REQUIRE(molecule.pack_pattern->name == expected_pack_pattern_name);
    REQUIRE(prepacker.get_molecule_num_valid_atoms(molecule_id) == expected_num_atoms);
}

TEST_CASE("combine_pack_patterns", "[vpr_prepack]") {
    t_options options;
    t_arch arch;
    t_vpr_setup vpr_setup;

    // The test architecture enables combine_pack_patterns on mult_reg,
    // mult_reg_small, and pattern_rules. vpr_init generates their annotations
    // during pb graph setup, before the Prepacker is constructed below.
    const char* argv[] = {"test_vpr", kArchFile, kCircuitFile};
    vpr_init(sizeof(argv) / sizeof(argv[0]), argv,
             &options, &vpr_setup, &arch);

    // Pattern names are shared across block types. Both multiplier blocks opt
    // in, so the combined name must also be added to mult_reg_small's edges.
    bool found_combined_name_in_mult_reg_small = false;
    for (const t_logical_block_type& type : g_vpr_ctx.device().logical_block_types) {
        if (type.name != "mult_reg_small") {
            continue;
        }
        for (const t_pb_graph_edge& edge : type.pb_graph_edges) {
            if (std::ranges::count(edge.pack_pattern_names, "mult_a_reg+mult_b_reg+mult_out_reg") != 0) {
                found_combined_name_in_mult_reg_small = true;
            }
        }
    }
    REQUIRE(found_combined_name_in_mult_reg_small);

    {
        const AtomNetlist& atom_nlist = g_vpr_ctx.atom().netlist();
        const Prepacker prepacker(atom_nlist,
                                  arch.models,
                                  g_vpr_ctx.device().logical_block_types,
                                  g_vpr_ctx.floorplanning().relative_macros);

        // Generated names join the original names with '+'. Collect them to
        // check both the expected combinations and the rejected cases below.
        std::vector<std::string> combined_pack_pattern_names;
        for (const t_pack_patterns& pack_pattern : prepacker.get_all_pack_patterns()) {
            if (pack_pattern.name.find('+') != std::string::npos) {
                combined_pack_pattern_names.push_back(pack_pattern.name);
            }
        }
        std::ranges::sort(combined_pack_pattern_names);

        // The multiplier and "triple" each have three compatible patterns.
        // Each must produce three pairs and one three-pattern combination.
        // No other names should appear: pattern_rules also includes a carry
        // chain, a shared primitive pin, a shared intermediate pb pin, and
        // conflicting modes. Each of those prevents a combination.
        const std::vector<std::string> expected_names = {
            "mult_a_reg+mult_b_reg",
            "mult_a_reg+mult_b_reg+mult_out_reg",
            "mult_a_reg+mult_out_reg",
            "mult_b_reg+mult_out_reg",
            "tri_a_reg+tri_b_reg",
            "tri_a_reg+tri_b_reg+tri_c_reg",
            "tri_a_reg+tri_c_reg",
            "tri_b_reg+tri_c_reg"};
        REQUIRE(combined_pack_pattern_names == expected_names);

        // m1 groups one multiplier with four input registers (5 atoms).
        // m5 also has four output registers, giving a 9-atom molecule.
        check_molecule_of_driver(prepacker, atom_nlist, "m1_o0", "mult_a_reg+mult_b_reg", 5);
        check_molecule_of_driver(prepacker, atom_nlist, "m5_p0", "mult_a_reg+mult_b_reg+mult_out_reg", 9);

        // A single registered input port still matches its original pattern.
        check_molecule_of_driver(prepacker, atom_nlist, "m2_o0", "mult_a_reg", 3);
        check_molecule_of_driver(prepacker, atom_nlist, "m3_o0", "mult_b_reg", 3);

        // m4 feeds two output registers back into input a. Combining the input
        // and output patterns would use each of those register atoms twice,
        // which is forbidden. The output-only pattern must still match.
        check_molecule_of_driver(prepacker, atom_nlist, "m4_p0", "mult_out_reg", 5);

        // x is driven by a register already in m5's combined molecule. It must
        // start a separate carry-chain molecule, containing just the adder.
        check_molecule_of_driver(prepacker, atom_nlist, "x_o", "carry", 1);
    }

    vpr_free_all(arch, vpr_setup);
}

} // namespace

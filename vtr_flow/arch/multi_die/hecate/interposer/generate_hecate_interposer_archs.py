#!/usr/bin/python3

"""Generate Hecate interposer architecture variants (fixed-length and
variable-length) from the base Hecate architectures:
  - 'hecate_25d_L18_int_10um_bump_unidir_fanin_32.xml' (2 dies, 1 cut)
  - 'hecate_25d_L18_int_10um_bump_unidir_1x4_fanin_32.xml' (1x4 dies, 3 cuts)
  - 'hecate_25d_L18_int_10um_bump_unidir_2x2_fanin_32.xml' (2x2 dies, 2 cuts)

Command-line options fix individual parameters; all others are swept.
"""

import argparse
import json
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
UTILS_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", "utils"))

# pylint: disable=wrong-import-position, import-error
sys.path.insert(0, UTILS_DIR)
from interposer_arch_gen import (
    DieConfig,
    InterposerArchSpec,
    add_sweep_arguments,
    generate_fixed_interposer_archs,
    generate_varlen_interposer_archs,
    parse_sweep_args,
)

# pylint: enable=wrong-import-position, import-error

# Die-stacking bump pitch -> interdie_wire/@num per switchblock location. Each value is
# half of the total interposer connections per tile allowed by the bump pitch (one half
# for outgoing/gather wires and one half for incoming/scatter wires): 10um microbump pitch
# allows 6 total (num=3 per direction) and 5um hybrid-bonding pitch allows 24 total (num=12).
HECATE_SPEC = InterposerArchSpec(
    arch_prefix="hecate_25d",
    bump_pitch_to_num={"10um": "3", "5um": "12"},
)


def main() -> None:
    """Generate the selected fixed-length and variable-length Hecate interposer variants."""
    parser = argparse.ArgumentParser(description="Generate Hecate 2.5D interposer architectures.")
    add_sweep_arguments(parser, tuple(HECATE_SPEC.bump_pitch_to_num))
    _, sweep = parse_sweep_args(parser)

    fixedlen_json_path = os.path.join(SCRIPT_DIR, "int_fixedlen_connectivity.json")
    varlen_json_path = os.path.join(SCRIPT_DIR, "int_varlen_connectivity.json")
    with open(fixedlen_json_path, mode="r", encoding="utf-8") as f:
        fixedlen_data = json.load(f)
    with open(varlen_json_path, mode="r", encoding="utf-8") as f:
        varlen_data = json.load(f)

    gen_fixedlen = "fixedlen" in sweep.length_types() and (
        sweep.length is None or f"L{sweep.length}" in fixedlen_data["arches"]
    )
    gen_varlen = "varlen" in sweep.length_types() and (
        sweep.length is None or f"Max_L{sweep.length}" in varlen_data["arches"]
    )
    if not gen_fixedlen and not gen_varlen:
        parser.error(f"no {' or '.join(sweep.length_types())} delay data for length {sweep.length}")

    die_configs = (
        DieConfig(os.path.join(SCRIPT_DIR, "hecate_25d_L18_int_10um_bump_unidir_fanin_32.xml")),
        DieConfig(
            os.path.join(SCRIPT_DIR, "hecate_25d_L18_int_10um_bump_unidir_1x4_fanin_32.xml"),
            name_tag="1x4",
        ),
        DieConfig(
            os.path.join(SCRIPT_DIR, "hecate_25d_L18_int_10um_bump_unidir_2x2_fanin_32.xml"),
            name_tag="2x2",
            segmented_cuts=True,
        ),
    )

    for die_cfg in die_configs:
        if die_cfg.name_tag not in sweep.die_tags():
            continue
        dir_suffix = f"_{die_cfg.name_tag}" if die_cfg.name_tag else ""

        if gen_fixedlen:
            generate_fixed_interposer_archs(
                fixedlen_data,
                die_cfg,
                HECATE_SPEC,
                output_dir=os.path.join(SCRIPT_DIR, f"interposer_autogen_hecate_25D{dir_suffix}"),
                sweep=sweep,
            )
        if gen_varlen:
            generate_varlen_interposer_archs(
                varlen_data,
                die_cfg,
                HECATE_SPEC,
                output_dir=os.path.join(
                    SCRIPT_DIR, f"interposer_autogen_hecate_varlen_25D{dir_suffix}"
                ),
                sweep=sweep,
            )


if __name__ == "__main__":
    main()

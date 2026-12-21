#!/usr/bin/python3

"""Generate Hecate interposer architecture variants (fixed-length and
variable-length) from the base Hecate architectures:
  - 'hecate_25d_L18_int_10um_bump_unidir_fanin_32.xml' (2 dies, 1 cut)
  - 'hecate_25d_L18_int_10um_bump_unidir_1x4_fanin_32.xml' (1x4 dies, 3 cuts)
  - 'hecate_25d_L18_int_10um_bump_unidir_2x2_fanin_32.xml' (2x2 dies, 2 cuts)
"""

import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
UTILS_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", "utils"))

# pylint: disable=wrong-import-position, import-error
sys.path.insert(0, UTILS_DIR)
from interposer_arch_gen import (
    DieConfig,
    InterposerArchSpec,
    generate_fixed_interposer_archs,
    generate_varlen_interposer_archs,
)

# pylint: enable=wrong-import-position, import-error


def main() -> None:
    """Generate all fixed-length and variable-length Hecate interposer variants."""
    fixedlen_json_path = os.path.join(SCRIPT_DIR, "int_fixedlen_connectivity.json")
    varlen_json_path = os.path.join(SCRIPT_DIR, "int_varlen_connectivity.json")

    # Die-stacking bump pitch -> interdie_wire/@num per switchblock location. Each value is
    # half of the total interposer connections per tile allowed by the bump pitch (one half
    # for outgoing/gather wires and one half for incoming/scatter wires): 10um microbump pitch
    # allows 6 total (num=3 per direction) and 5um hybrid-bonding pitch allows 24 total (num=12).
    hecate_spec = InterposerArchSpec(
        arch_prefix="hecate_25d",
        bump_pitch_to_num={"10um": "3", "5um": "12"},
    )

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
        dir_suffix = f"_{die_cfg.name_tag}" if die_cfg.name_tag else ""

        generate_fixed_interposer_archs(
            fixedlen_json_path,
            die_cfg,
            hecate_spec,
            output_dir=os.path.join(SCRIPT_DIR, f"interposer_autogen_hecate_25D{dir_suffix}"),
        )
        generate_varlen_interposer_archs(
            varlen_json_path,
            die_cfg,
            hecate_spec,
            output_dir=os.path.join(
                SCRIPT_DIR, f"interposer_autogen_hecate_varlen_25D{dir_suffix}"
            ),
        )


if __name__ == "__main__":
    main()

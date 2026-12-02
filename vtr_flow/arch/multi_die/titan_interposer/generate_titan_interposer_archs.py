#!/usr/bin/python3

"""Generate Titan (Stratix IV and Stratix 10) 2.5D interposer architecture
variants (fixed-length and variable-length) across 2-die, 1x4, and 2x2 die
configurations on ``auto_layout``.

Evaluates physical-length quadratic delay curves from ``int_delay_curves.json``
using each fabric's tile pitch (``L_um = 150 + L_tiles * tile_length_um``:
90 um/tile for Stratix IV, 40 um/tile for Stratix 10) and emits XML variants via
``multi_die/utils/interposer_arch_gen.py``, leaving base XML files untouched.
"""

import argparse
import json
import os
import sys
from typing import Any, Mapping, NamedTuple, Sequence, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
MULTI_DIE_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
UTILS_DIR = os.path.join(MULTI_DIE_DIR, "utils")
DELAY_CURVES_JSON = os.path.join(SCRIPT_DIR, "int_delay_curves.json")

# pylint: disable=wrong-import-position, import-error
sys.path.insert(0, UTILS_DIR)
from interposer_arch_gen import (
    VALID_DIRECTIONALITIES,
    DieConfig,
    InterposerArchSpec,
    generate_fixed_interposer_archs,
    generate_varlen_interposer_archs,
    load_template_tree,
    prepare_interposer_template,
)

# pylint: enable=wrong-import-position, import-error

DIE_TOPOLOGIES = (
    ("", False),
    ("1x4", False),
    ("2x2", True),
)


class TitanFamilySpec(NamedTuple):
    """Configuration for one Titan 2.5D interposer architecture family."""

    base_xml: str
    arch_spec: InterposerArchSpec
    wire_segments: Tuple[Tuple[str, int], ...]
    dir_prefix: str
    tile_length_um: float


def _eval_delay_curve(coeffs: Mapping[str, float], length_um: float) -> float:
    """Evaluate quadratic delay model ``a * x^2 + b * x + c`` (ps) rounded to 0.1 ps."""
    delay_ps = coeffs["a"] * length_um * length_um + coeffs["b"] * length_um + coeffs["c"]
    return round(delay_ps, 1)


def build_delay_tables_from_curves(
    curves_data: Mapping[str, Any],
    tile_length_um: float,
) -> Tuple[Mapping[str, Any], Mapping[str, Any]]:
    """Build fixed-length and variable-length delay tables from quadratic delay curves.

    Evaluates ``length_um = die_gap_um + tile_length_um * L_tiles`` for each wire
    length, bump pitch, directionality, and fan-in specified in ``curves_data``.
    """
    gap_um = float(curves_data["die_gap_um"])
    fan_in_values = list(curves_data["fan_in_values"])
    curves = curves_data["curves"]

    fixed_arches = {}
    for length in curves_data["fixed_lengths"]:
        length_um = gap_um + tile_length_um * length
        fixed_arches[f"L{length}"] = {
            pitch: {
                directionality: [
                    _eval_delay_curve(dir_curves[fan_in], length_um) for fan_in in fan_in_values
                ]
                for directionality, dir_curves in pitch_curves.items()
            }
            for pitch, pitch_curves in curves.items()
        }

    varlen_arches = {
        f"Max_L{max_len}": {
            f"L{length}": fixed_arches[f"L{length}"] for length in range(2, max_len + 1, 2)
        }
        for max_len in curves_data["varlen_max_lengths"]
    }

    return (
        {"fan_in_values": fan_in_values, "arches": fixed_arches},
        {"fan_in_values": fan_in_values, "arches": varlen_arches},
    )


def generate_titan_family(
    family: TitanFamilySpec,
    curves_data: Mapping[str, Any],
) -> None:
    """Generate fixed- and variable-length 2.5D variants for one Titan fabric."""
    base_tree = load_template_tree(os.path.join(SCRIPT_DIR, family.base_xml))
    fixed_data, varlen_data = build_delay_tables_from_curves(curves_data, family.tile_length_um)

    for die_tag, is_segmented in DIE_TOPOLOGIES:
        prepared_tree = prepare_interposer_template(base_tree, die_tag, family.wire_segments)
        die_cfg = DieConfig(prepared_tree, name_tag=die_tag, segmented_cuts=is_segmented)
        dir_suffix = f"_{die_tag}" if die_tag else ""

        generate_fixed_interposer_archs(
            fixed_data,
            die_cfg,
            family.arch_spec,
            output_dir=os.path.join(
                SCRIPT_DIR, f"interposer_autogen_{family.dir_prefix}_25D{dir_suffix}"
            ),
        )
        generate_varlen_interposer_archs(
            varlen_data,
            die_cfg,
            family.arch_spec,
            output_dir=os.path.join(
                SCRIPT_DIR, f"interposer_autogen_{family.dir_prefix}_varlen_25D{dir_suffix}"
            ),
        )


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate Titan (Stratix IV and Stratix 10) 2.5D interposer architectures."
    )
    parser.add_argument(
        "-y",
        "--yes",
        action="store_true",
        help="Skip the high disk-usage confirmation prompt (for CI/non-interactive use).",
    )
    return parser.parse_args()


def _estimate_output_size(
    titan_families: Sequence[TitanFamilySpec], curves_data: Mapping[str, Any]
) -> Tuple[int, int]:
    """Return ``(total_files, total_bytes)`` estimated from curve sweeps and base XML sizes."""
    num_arches = len(curves_data["fixed_lengths"]) + len(curves_data["varlen_max_lengths"])
    variants_per_pitch = (
        num_arches
        * len(VALID_DIRECTIONALITIES)
        * len(curves_data["fan_in_values"])
        * len(DIE_TOPOLOGIES)
    )

    total_files = 0
    total_bytes = 0
    for family in titan_families:
        num_files = variants_per_pitch * len(family.arch_spec.bump_pitch_to_num)
        total_files += num_files
        total_bytes += num_files * os.path.getsize(os.path.join(SCRIPT_DIR, family.base_xml))
    return total_files, total_bytes


def _confirm_high_disk_usage(total_files: int, total_bytes: int) -> bool:
    est_gb = total_bytes / (1024**3)
    print(
        "WARNING: Generating all Titan (Stratix IV and Stratix 10) 2.5D interposer\n"
        f"architectures writes {total_files:,} XML files (~{est_gb:.1f} GiB of disk space)."
    )
    try:
        answer = input("Continue? [y/N]: ").strip().lower()
    except (EOFError, KeyboardInterrupt):
        print("\nAborted (pass --yes / -y to skip this prompt in non-interactive runs).")
        sys.exit(1)
    return answer in ("y", "yes")


def main() -> None:
    """Generate all Stratix IV and Stratix 10 2.5D interposer variants."""
    args = _parse_args()
    with open(DELAY_CURVES_JSON, mode="r", encoding="utf-8") as f:
        curves_data = json.load(f)

    titan_families = (
        TitanFamilySpec(
            base_xml="stratixiv_25d_L20_int_40um_bump_unidir_fanin_64.xml",
            arch_spec=InterposerArchSpec(
                arch_prefix="stratixiv_25d",
                bump_pitch_to_num={"40um": "2", "25um": "6"},
                delay_pitch_aliases={"40um": "10um", "25um": "10um"},
            ),
            wire_segments=(("L4", 4),),
            dir_prefix="stratixiv",
            tile_length_um=90.0,
        ),
        TitanFamilySpec(
            base_xml="stratix10_25d_L14_int_16um_bump_unidir_fanin_64.xml",
            arch_spec=InterposerArchSpec(
                arch_prefix="stratix10_25d",
                bump_pitch_to_num={"16um": "3", "10um": "8"},
                delay_pitch_aliases={"16um": "10um"},
            ),
            wire_segments=(("H4", 4), ("V4", 4)),
            dir_prefix="stratix10",
            tile_length_um=40.0,
        ),
    )

    if not args.yes:
        total_files, total_bytes = _estimate_output_size(titan_families, curves_data)
        if not _confirm_high_disk_usage(total_files, total_bytes):
            print("Aborted.")
            return

    for family in titan_families:
        generate_titan_family(family, curves_data)


if __name__ == "__main__":
    main()

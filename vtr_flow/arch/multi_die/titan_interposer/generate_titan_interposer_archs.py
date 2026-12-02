#!/usr/bin/python3

"""Generate Titan (Stratix IV and Stratix 10) 2.5D interposer architecture
variants (fixed-length and variable-length) across 2-die, 1x4, and 2x2 die
configurations on ``auto_layout``.

Reuses the shared interposer delay tables from ``hecate/interposer/`` and the
common generator library in ``multi_die/utils/interposer_arch_gen.py``, while
leaving the base XML files untouched on disk.
"""

import argparse
import json
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
MULTI_DIE_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
UTILS_DIR = os.path.join(MULTI_DIE_DIR, "utils")
HECATE_INTERPOSER_DIR = os.path.join(MULTI_DIE_DIR, "hecate", "interposer")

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


def generate_titan_family(
    base_xml_path: str,
    arch_spec: InterposerArchSpec,
    wire_segments: tuple,
    dir_prefix: str,
    json_paths: tuple,
) -> None:
    """Generate fixed- and variable-length 2.5D variants for one Titan fabric."""
    fixedlen_json_path, varlen_json_path = json_paths
    base_tree = load_template_tree(base_xml_path)

    for die_tag, is_segmented in DIE_TOPOLOGIES:
        prepared_tree = prepare_interposer_template(base_tree, die_tag, wire_segments)
        die_cfg = DieConfig(prepared_tree, name_tag=die_tag, segmented_cuts=is_segmented)
        dir_suffix = f"_{die_tag}" if die_tag else ""

        generate_fixed_interposer_archs(
            fixedlen_json_path,
            die_cfg,
            arch_spec,
            output_dir=os.path.join(
                SCRIPT_DIR, f"interposer_autogen_{dir_prefix}_25D{dir_suffix}"
            ),
        )
        generate_varlen_interposer_archs(
            varlen_json_path,
            die_cfg,
            arch_spec,
            output_dir=os.path.join(
                SCRIPT_DIR, f"interposer_autogen_{dir_prefix}_varlen_25D{dir_suffix}"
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


def _estimate_output_size(titan_families: tuple, json_paths: tuple) -> tuple:
    """Return ``(total_files, total_bytes)`` estimated from JSON sweeps and base XML sizes."""
    variants_per_pitch = 0
    for json_path in json_paths:
        with open(json_path, mode="r", encoding="utf-8") as f:
            data = json.load(f)
        variants_per_pitch += (
            len(data["arches"]) * len(VALID_DIRECTIONALITIES) * len(data["fan_in_values"])
        )
    variants_per_pitch *= len(DIE_TOPOLOGIES)

    total_files = 0
    total_bytes = 0
    for xml_name, arch_spec, _, _ in titan_families:
        num_files = variants_per_pitch * len(arch_spec.bump_pitch_to_num)
        total_files += num_files
        total_bytes += num_files * os.path.getsize(os.path.join(SCRIPT_DIR, xml_name))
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
    json_paths = (
        os.path.join(HECATE_INTERPOSER_DIR, "int_fixedlen_connectivity.json"),
        os.path.join(HECATE_INTERPOSER_DIR, "int_varlen_connectivity.json"),
    )

    titan_families = (
        (
            "stratixiv_25d_L20_int_40um_bump_unidir_fanin_64.xml",
            InterposerArchSpec(
                arch_prefix="stratixiv_25d",
                bump_pitch_to_num={"40um": "2", "25um": "6"},
                delay_pitch_aliases={"40um": "10um", "25um": "10um"},
            ),
            (("L4", 4),),
            "stratixiv",
        ),
        (
            "stratix10_25d_L14_int_16um_bump_unidir_fanin_64.xml",
            InterposerArchSpec(
                arch_prefix="stratix10_25d",
                bump_pitch_to_num={"16um": "3", "10um": "8"},
                delay_pitch_aliases={"16um": "10um"},
            ),
            (("H4", 4), ("V4", 4)),
            "stratix10",
        ),
    )

    if not args.yes:
        total_files, total_bytes = _estimate_output_size(titan_families, json_paths)
        if not _confirm_high_disk_usage(total_files, total_bytes):
            print("Aborted.")
            return

    for xml_name, arch_spec, wire_segments, dir_prefix in titan_families:
        generate_titan_family(
            os.path.join(SCRIPT_DIR, xml_name),
            arch_spec,
            wire_segments,
            dir_prefix,
            json_paths,
        )


if __name__ == "__main__":
    main()
